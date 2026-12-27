#include "live.hpp"
#include "video_packet.hpp"

#include <zmq.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/core/utils/logger.hpp>

#include <QApplication>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <charconv>
#include <locale>
#include <memory>
#include <sstream>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace std::chrono_literals;
using namespace team12::video;
using namespace team12::vision;
constexpr char kEndpoint[] = "tcp://127.0.0.1:5557";

// One writer per counter or timing buffer. Read only after both workers join.
struct InferenceTimes {
  std::array<double, 256> values{};
  std::size_t count = 0;
  void add(double value) { values[count++ % values.size()] = value; }
  double percentile(std::size_t p) const {
    auto sorted = values;
    const auto n = std::min(count, values.size());
    if (!n) return -1;
    std::sort(sorted.begin(), sorted.begin() + n);
    return sorted[(n * p + 99) / 100 - 1];
  }
};

// Sequence numbers are for display only. Keeping a result and its original
// image together avoids stale boxes, even across uint16_t rollover.
struct Sample {
  FrameStamp stamp;
  zmq::message_t packet;
};

struct Result {
  FrameStamp stamp;
  std::uint16_t sequence;
  QImage image;
  std::vector<cv::Rect> faces;
  std::optional<Feedback> feedback;
  double inferenceMs;
  int periodMs;
};

class Pipeline {
 public:
  Pipeline(Detector& detector, LiveSession* session)
      : detector_(detector), session_(session) {}
  void report() const {
    std::cout << "received=" << received_ << " malformed=" << malformed_
              << " pressure_frames=" << pressureFrames_
              << " slot_overwrites=" << overwritten_
              << " expired_rx=" << expiredRx_ << " expired_worker=" << expiredWorker_
              << " result_overwrites=" << resultOverwrites_
              << " inferred=" << times_.count << " throttled=" << throttled_
              << " dequeue_to_rx_samples=" << transfer_.count
              << " dequeue_to_rx_p95_ms=" << transfer_.percentile(95)
              << " detection_p95_ms=" << detection_.percentile(95)
              << " comparison_samples=" << verification_.count
              << " comparison_p95_ms=" << verification_.percentile(95)
              << " inference_last_256_p50_ms=" << times_.percentile(50)
              << " p95_ms=" << times_.percentile(95)
              << " p99_ms=" << times_.percentile(99) << '\n';
  }
  bool sawRejectedPackets() const { return malformed_ > 0 && expiredRx_ > 0; }
  ~Pipeline() { join(); }

  void start() {
    reader_ = std::thread(&Pipeline::receive, this);
    inference_ = std::thread(&Pipeline::infer, this);
  }

  void requestStop() {
    {
      std::lock_guard<std::mutex> guard(lock_);
      stopping_ = true;
    }
    wake_.notify_all();
  }

  void join() {
    requestStop();
    if (reader_.joinable()) reader_.join();
    if (inference_.joinable()) inference_.join();
  }

  std::optional<Result> take(bool& clear) {
    std::lock_guard<std::mutex> guard(lock_);
    if (error_) std::rethrow_exception(error_);
    clear = pressure_.resetDisplay();
    return std::exchange(result_, std::nullopt);
  }

 private:
  void fail() {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (!error_) error_ = std::current_exception();
    }
    requestStop();
  }

  void receive() try {
    zmq::context_t context(1);
    zmq::socket_t sub(context, zmq::socket_type::sub);
    sub.set(zmq::sockopt::linger, 0);
    sub.set(zmq::sockopt::rcvtimeo, 50);
    sub.set(zmq::sockopt::conflate, 1);
    sub.set(zmq::sockopt::maxmsgsize, static_cast<std::int64_t>(kLegacySize));
    sub.set(zmq::sockopt::subscribe, "");
    sub.connect(kEndpoint);
    for (;;) {
      {
        std::lock_guard<std::mutex> guard(lock_);
        if (stopping_) return;
      }
      zmq::message_t packet;
      if (!sub.recv(packet, zmq::recv_flags::none)) continue;
      const auto received = Clock::now();
      ++received_;
      FrameView frame;
      if (!decode(packet.data(), packet.size(), frame)) {
        ++malformed_;
        continue;
      }
      FrameStamp stamp{received, frame.sequence, false};
      if (frame.timed()) {
        // This process only accepts loopback. The clocks share a boot epoch.
        const auto now = monotonicNs();
        if (frame.capturedNs > now ||
            now - frame.capturedNs >= static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(kExpiry).count())) {
          ++expiredRx_;
          continue;
        }
        transfer_.add((now - frame.capturedNs) / 1e6);
        stamp = {Clock::time_point(std::chrono::duration_cast<Clock::duration>(
                     std::chrono::nanoseconds(frame.capturedNs))), frame.frameNumber, true};
      }
      {
        std::lock_guard<std::mutex> guard(lock_);
        if (frame.pressure) {
          ++pressureFrames_;
          pressure_.mark(stamp.source);
          latest_.reset();
          result_.reset();
        } else if (pressure_.accepts(stamp.source)) {
          if (latest_) ++overwritten_;
          latest_ = Sample{stamp, std::move(packet)};
        }
      }
      wake_.notify_one();
    }
  } catch (...) {
    fail();
  }

  void infer() try {
    Pace pace;
    auto next = Clock::now();
    for (;;) {
      // Clean up the claimed reference even if the camera goes silent.
      std::unique_lock<std::mutex> guard(lock_);
      if (stopping_) return;
      if (pressure_.resetWorker()) {
        guard.unlock();
        if (session_) session_->reset();
        continue;
      }
      if (!latest_) {
        guard.unlock();
        if (session_) session_->tick(Clock::now());
        guard.lock();
        wake_.wait_for(guard, 50ms, [&] { return stopping_ || latest_ || pressure_.pending(); });
        continue;
      }
      if (Clock::now() < next) {
        wake_.wait_until(guard, std::min(next, Clock::now() + 50ms),
                         [&] { return stopping_ || pressure_.pending(); });
        continue;
      }
      auto sample = std::move(*latest_);
      latest_.reset();
      guard.unlock();

      const auto now = Clock::now();
      if (now - sample.stamp.source >= kExpiry) {
        ++expiredWorker_;
        if (session_) session_->reset();
        continue;
      }
      FrameView frame;
      if (!decode(sample.packet.data(), sample.packet.size(), frame)) continue;
      QImage image(kWidth, kHeight, QImage::Format_RGB888);
      if (image.isNull() || image.bytesPerLine() != kStride)
        throw std::runtime_error("Cannot allocate RGB888 frame");
      std::memcpy(image.bits(), frame.rgb, kPixels);
      cv::Mat rgb(kHeight, kWidth, CV_8UC3, image.bits(), kStride), bgr;
      cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
      const auto detectStart = Clock::now();
      const auto detected = detector_.faces(bgr);
      detection_.add(std::chrono::duration<double, std::milli>(Clock::now() - detectStart).count());
      auto faces = boxesFrom(bgr, detected);
      std::optional<Feedback> feedback;
      if (session_ && session_->active()) {
        {
          std::lock_guard<std::mutex> check(lock_);
          if (pressure_.pending()) continue;  // Skip SFace if YuNet was in flight.
        }
        const auto compareStart = Clock::now();
        feedback = session_->inspect(bgr, detected, sample.stamp);
        if (feedback->quality == Quality::Usable && feedback->collected > 0)
          verification_.add(std::chrono::duration<double, std::milli>(
              Clock::now() - compareStart).count());
      }
      const auto end = Clock::now();
      const auto elapsed = std::chrono::duration<double, std::milli>(end - now).count();
      times_.add(elapsed);
      pace.record(end - now);
      next = now + pace.period();
      if (pace.period() > 200ms) ++throttled_;
      if (end - sample.stamp.source >= kExpiry) {
        ++expiredWorker_;
        if (session_) session_->reset();
        continue;
      }
      guard.lock();
      if (stopping_) return;
      if (pressure_.pending()) continue;  // Never publish pre-pressure work.
      if (result_) ++resultOverwrites_;
      result_ = Result{sample.stamp, frame.sequence, std::move(image),
                       std::move(faces), feedback, elapsed,
                       static_cast<int>(pace.period().count())};
    }
  } catch (...) {
    fail();
  }

  Detector& detector_;
  LiveSession* session_;
  InferenceTimes times_, transfer_, detection_, verification_;
  PressureFence pressure_;
  std::uint64_t received_ = 0, overwritten_ = 0, pressureFrames_ = 0;
  std::atomic<std::uint64_t> malformed_{0}, expiredRx_{0};
  std::uint64_t expiredWorker_ = 0, resultOverwrites_ = 0, throttled_ = 0;
  std::mutex lock_;
  std::condition_variable wake_;
  bool stopping_ = false;
  std::exception_ptr error_;
  std::optional<Sample> latest_;
  std::optional<Result> result_;
  std::thread reader_, inference_;
};

class Viewer : public QWidget {
 public:
  explicit Viewer(const LiveSession* session) {
    if (session) deadline_ = session->deadline();
    setWindowTitle("Team 12 | Local face preview");
    auto* layout = new QVBoxLayout(this);
    image_.setFixedSize(kWidth, kHeight);
    image_.setAlignment(Qt::AlignCenter);
    layout->addWidget(&image_);
    layout->addWidget(&metrics_);
    layout->addWidget(&status_);
    metrics_.setWordWrap(true);
    metrics_.setFixedWidth(kWidth);
    clearFrame();
  }

  void showResult(std::optional<Result> result, bool clear) {
    if (clear) clearFrame();
    const auto now = Clock::now();
    if (deadline_ && now >= *deadline_) status_.setText("Verification expired | Detection only");
    if (!result || now - result->stamp.source >= kExpiry) {
      if (result) ++expiredGui_;
      if (sequence_ && now - received_ >= kExpiry) clearFrame();
      return;
    }

    auto pixmap = QPixmap::fromImage(result->image);
    QPainter painter(&pixmap);
    painter.setPen(QPen(QColor("#29ffbb"), 3));
    int count = 0;
    for (const auto& face : result->faces) {
      const cv::Rect box = face & cv::Rect(0, 0, kWidth, kHeight);
      if (box.empty()) continue;
      painter.drawRect(QRect(box.x, box.y, box.width, box.height).adjusted(0, 0, -1, -1));
      ++count;
    }
    painter.end();
    const auto shown = Clock::now();
    if (shown - result->stamp.source >= kExpiry) {
      ++expiredGui_;
      clearFrame();
      return;
    }
    received_ = result->stamp.source;
    sequence_ = result->sequence;
    image_.setPixmap(pixmap);
    while (!times_.empty() && shown - times_.front() > 2s) times_.pop_front();
    times_.push_back(shown);
    const auto seconds = std::chrono::duration<double>(shown - times_.front()).count();
    const auto fps = seconds > 0 ? (times_.size() - 1) / seconds : 0.0;
    const auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(
        shown - received_).count();
    (result->stamp.timed ? dequeueToUi_ : receiveToUi_).add(
        std::chrono::duration<double, std::milli>(shown - received_).count());
    ++displayed_;
    metrics_.setText(QString("Faces %1   |   %2 %3 ms   |   %4 FPS   |   Frame %5\n"
                             "Processing %6 ms   |   Limit %7 Hz")
                         .arg(count).arg(result->stamp.timed ? "From dequeue" : "From receipt")
                         .arg(static_cast<qlonglong>(delay)).arg(fps, 0, 'f', 1)
                         .arg(*sequence_).arg(result->inferenceMs, 0, 'f', 1)
                         .arg(1000.0 / result->periodMs, 0, 'f', 1));
    if (!deadline_) return;
    const auto& feedback = result->feedback;
    if (shown >= *deadline_ || !feedback || feedback->verdict == Verdict::Expired) {
      status_.setText("Verification expired | Detection only");
      return;
    }
    QString state;
    switch (feedback->verdict) {
      case Verdict::Match: state = "Match"; break;
      case Verdict::NoMatch: state = "No match"; break;
      case Verdict::Collecting:
        state = QString("Checking %1/5").arg(feedback->collected);
        break;
      case Verdict::Rejected: state = QString("Paused: %1").arg(reason(feedback->quality)); break;
      case Verdict::Expired: break;
    }
    const auto left = std::chrono::ceil<std::chrono::seconds>(*deadline_ - shown).count();
    status_.setText(QString("Local 1:1 | %1 | %2 s left | No lock control")
                        .arg(state).arg(static_cast<qlonglong>(left)));
  }

  void report() const {
    std::cout << "displayed=" << displayed_ << " expired_gui=" << expiredGui_
              << " dequeue_to_ui_p95_ms=" << dequeueToUi_.percentile(95)
              << " receive_to_ui_p95_ms=" << receiveToUi_.percentile(95) << '\n';
  }
  bool waiting() const { return !sequence_; }

  bool displays(std::uint16_t sequence, QColor color) const {
    if (sequence_ != sequence) return false;
    const auto pixmap = image_.pixmap(Qt::ReturnByValue);
    return !pixmap.isNull() && pixmap.toImage().pixelColor(320, 240) == color;
  }

 private:
  void clearFrame() {
    sequence_.reset();
    times_.clear();
    if (!deadline_) status_.setText("Detection only");
    else if (Clock::now() >= *deadline_) status_.setText("Verification expired | Detection only");
    else status_.setText("Local 1:1 | Waiting for a fresh frame | No lock control");
    image_.setText("Waiting for a fresh local camera frame");
    metrics_.setText("Faces unavailable   |   Local latency unavailable   |   0 FPS");
  }

  QLabel image_, metrics_, status_;
  InferenceTimes dequeueToUi_, receiveToUi_;
  std::optional<Clock::time_point> deadline_;
  std::uint64_t displayed_ = 0, expiredGui_ = 0;
  std::optional<std::uint16_t> sequence_;
  Clock::time_point received_{};
  std::deque<Clock::time_point> times_;
};

// Bind first, before starting the subscriber. An occupied port must abort the
// test instead of connecting to a live camera. Inputs are synthetic solid colors.
class Loopback {
 public:
  Loopback() : rgb_(kPixels, 0), packet_(kLegacySize) {
    publisher_.set(zmq::sockopt::linger, 0);
    publisher_.set(zmq::sockopt::sndhwm, 1);
    publisher_.bind(kEndpoint);
  }

  bool step(const Viewer& window, bool cleared) {
    if (Clock::now() - started_ > 15s)
      throw std::runtime_error("Timed out waiting for loopback inference or expiry");
    if (phase_ == 0 && window.displays(65535, Qt::red)) phase_ = 1;
    if (phase_ == 1 && window.displays(0, Qt::blue)) phase_ = 2;
    if (phase_ == 2 && window.displays(1, Qt::green)) phase_ = 3;
    if (phase_ == 3 && cleared && window.waiting()) phase_ = 4;
    if (phase_ == 4 && window.displays(5, Qt::green)) {
      phase_ = 5;
      lastSend_ = Clock::now();
    }
    if (phase_ == 3 || phase_ == 4) {
      const bool pressure = phase_ == 3;
      const auto n = pressure ? kPressureSize : kTimedSize;
      if (!encodeTimed(packet_.data(), n, pressure ? 4 : 5, monotonicNs(),
                       rgb_.data(), rgb_.size(), kStride, pressure))
        throw std::runtime_error("Cannot encode pressure or recovery frame");
      publisher_.send(zmq::buffer(packet_.data(), n), zmq::send_flags::dontwait);
      return false;
    }
    if (phase_ == 5) {
      // A valid but old packet must neither replace nor refresh the last result.
      const auto old = monotonicNs() - 600000000ULL;
      if (!encodeTimed(packet_.data(), kTimedSize, 2, old, rgb_.data(), rgb_.size()))
        throw std::runtime_error("Cannot encode expired frame");
      if (sendMalformed_)
        publisher_.send(zmq::buffer("bad", 3), zmq::send_flags::dontwait);
      else
        publisher_.send(zmq::buffer(packet_.data(), kTimedSize), zmq::send_flags::dontwait);
      sendMalformed_ = !sendMalformed_;
      if (window.displays(2, Qt::green))
        throw std::runtime_error("Displayed an expired packet");
      return window.waiting() && Clock::now() - lastSend_ > kExpiry;
    }
    const auto size = phase_ == 0 ? kLegacySize : phase_ == 1 ? kCompactSize : kTimedSize;
    if (phase_ != prepared_) {
      for (std::size_t i = 0; i < kPixels; i += 3) {
        rgb_[i] = phase_ == 0 ? 255 : 0;
        rgb_[i + 1] = phase_ == 2 ? 255 : 0;
        rgb_[i + 2] = phase_ == 1 ? 255 : 0;
      }
      prepared_ = phase_;
    }
    const bool encoded = phase_ == 2
        ? encodeTimed(packet_.data(), size, 1, monotonicNs(), rgb_.data(), rgb_.size())
        : encode(packet_.data(), size, phase_ == 0 ? 65535 : 0, rgb_.data(), rgb_.size());
    if (!encoded) throw std::runtime_error("Cannot construct loopback packet");
    publisher_.send(zmq::buffer(packet_.data(), size), zmq::send_flags::dontwait);
    return false;
  }

 private:
  zmq::context_t context_{1};
  zmq::socket_t publisher_{context_, zmq::socket_type::pub};
  std::vector<std::uint8_t> rgb_, packet_;
  int phase_ = 0, prepared_ = -1;
  bool sendMalformed_ = false;
  Clock::time_point started_ = Clock::now(), lastSend_{};
};

int run(QApplication& app, Detector& detector, LiveSession* session, bool test) {
  std::optional<Loopback> mock;
  if (test) mock.emplace();
  Pipeline pipeline(detector, session);
  Viewer viewer(session);
  QTimer refresh;
  bool passed = false;
  QObject::connect(&refresh, &QTimer::timeout, &viewer, [&] {
    try {
      bool cleared = false;
      auto result = pipeline.take(cleared);
      viewer.showResult(std::move(result), cleared);
      if (mock && mock->step(viewer, cleared) && pipeline.sawRejectedPackets()) {
        passed = true;
        app.quit();
      }
    } catch (const std::exception&) {
      std::cerr << "Face view failed during capture or inference.\n";
      app.exit(1);
    } catch (...) {
      std::cerr << "Face view failed with an unknown error\n";
      app.exit(1);
    }
  });
  QObject::connect(&app, &QApplication::aboutToQuit, &viewer, [&] {
    refresh.stop();
    pipeline.requestStop();
  });
  viewer.show();
  pipeline.start();
  refresh.start(25);
  const int status = app.exec();
  const auto shutdown = Clock::now();
  pipeline.join();
  pipeline.report();
  viewer.report();
  if (!test || status != 0) return status;
  if (!passed || !pipeline.sawRejectedPackets() || Clock::now() - shutdown > 1s) {
    std::cerr << "Loopback or shutdown check failed\n";
    return 1;
  }
  std::cout << "Model inference, legacy/compact/timed loopback, frame rollover, "
               "pressure recovery, expiry and idle shutdown passed\n";
  return 0;
}
}  // namespace

namespace {
bool inputFile(const char* name) {
  const auto text = QString::fromLocal8Bit(name);
  if (text.isEmpty() || text.contains("://") || text.startsWith("//") ||
      text.startsWith("\\\\")) return false;
  const QFileInfo file(text);
  return file.isFile() && file.isReadable() && file.size() > 0;
}

bool parseThreshold(const char* value, double& threshold) {
  std::istringstream stream(value);
  stream.imbue(std::locale::classic());
  return (stream >> std::noskipws >> threshold) && stream.eof() &&
         evaluation::validCosine(threshold) && threshold > 0;
}

int usage() {
  std::cerr << "Usage: team12_face_view YUNET.onnx [--self-test]\n"
               "       team12_face_view YUNET.onnx --verify SFACE.onnx REFERENCE "
               "COSINE_THRESHOLD [--session-seconds 1..300]\n"
               "Verification requires a local, consented reference and a threshold in (0,1].\n";
  return 2;
}
}  // namespace

int main(int argc, char** argv) {
  const bool test = argc == 3 && std::string(argv[2]) == "--self-test";
  const bool verify = (argc == 6 || argc == 8) && std::string(argv[2]) == "--verify";
  if (argc != 2 && !test && !verify) return usage();
  double threshold = 0;
  int seconds = 60;
  if (verify && !parseThreshold(argv[5], threshold)) return usage();
  if (argc == 8) {
    const char* end = argv[7] + std::strlen(argv[7]);
    const auto parsed = std::from_chars(argv[7], end, seconds);
    if (std::string(argv[6]) != "--session-seconds" || parsed.ptr != end ||
        parsed.ec != std::errc{} || seconds < 1 || seconds > 300) return usage();
  }
  if (!inputFile(argv[1]) || (verify && (!inputFile(argv[3]) || !inputFile(argv[4])))) {
    std::cerr << "Readable local model and requested reference files are required.\n";
    return 2;
  }
  try {
    cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_SILENT);
    cv::setNumThreads(1);
    Detector detector(argv[1]);
    std::unique_ptr<LiveSession> session;
    if (verify) {
      const auto reference = cv::imread(argv[4], cv::IMREAD_COLOR);
      if (reference.empty()) {
        std::cerr << "Reference image could not be read.\n";
        return 2;
      }
      const auto found = detector.faces(reference);
      const auto quality = assess(reference, found);
      if (quality != Quality::Usable) {
        std::cerr << "Reference rejected: " << reason(quality) << '\n';
        return 2;
      }
      session = std::make_unique<LiveSession>(argv[3], reference, found, threshold,
                                              std::chrono::seconds(seconds));
    }
    if (test && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
      qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    return run(app, detector, session.get(), test);
  } catch (...) {
    std::cerr << "Cannot start face preview. Check model compatibility and local endpoint.\n";
    return 1;
  }
}
