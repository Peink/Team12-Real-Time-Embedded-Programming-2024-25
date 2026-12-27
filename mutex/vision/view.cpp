#include "vision.hpp"
#include "video_packet.hpp"

#include <zmq.hpp>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <QApplication>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <chrono>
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
using Clock = std::chrono::steady_clock;
using Detector = team12::vision::Detector;
constexpr char kEndpoint[] = "tcp://127.0.0.1:5557";
constexpr auto kPeriod = 200ms;
constexpr auto kExpiry = 500ms;

// Sequence numbers are for display only. Keeping a result and its original
// image together avoids stale boxes, even across uint16_t rollover.
struct Sample {
  Clock::time_point received;
  zmq::message_t packet;
};

struct Result {
  Clock::time_point received;
  std::uint16_t sequence;
  QImage image;
  std::vector<cv::Rect> faces;
};

class Pipeline {
 public:
  explicit Pipeline(Detector& detector) : detector_(detector) {}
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

  std::optional<Result> take() {
    std::lock_guard<std::mutex> guard(lock_);
    if (error_) std::rethrow_exception(error_);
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
      if (!sub.recv(packet, zmq::recv_flags::none) || !validSize(packet.size()))
        continue;
      const auto received = Clock::now();
      {
        std::lock_guard<std::mutex> guard(lock_);
        latest_ = Sample{received, std::move(packet)};
      }
      wake_.notify_one();
    }
  } catch (...) {
    fail();
  }

  void infer() try {
    auto next = Clock::now();
    for (;;) {
      std::unique_lock<std::mutex> guard(lock_);
      wake_.wait(guard, [&] { return stopping_ || latest_.has_value(); });
      if (wake_.wait_until(guard, next, [&] { return stopping_; })) return;
      auto sample = std::move(*latest_);
      latest_.reset();
      guard.unlock();

      const auto now = Clock::now();
      if (now - sample.received >= kExpiry) continue;
      FrameView frame;
      if (!decode(sample.packet.data(), sample.packet.size(), frame)) continue;
      next = now + kPeriod;
      QImage image(kWidth, kHeight, QImage::Format_RGB888);
      if (image.isNull() || image.bytesPerLine() != kStride)
        throw std::runtime_error("Cannot allocate RGB888 frame");
      std::memcpy(image.bits(), frame.rgb, kPixels);
      cv::Mat rgb(kHeight, kWidth, CV_8UC3, image.bits(), kStride), bgr;
      cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
      auto faces = detector_.boxes(bgr);
      if (Clock::now() - sample.received >= kExpiry) continue;
      guard.lock();
      if (stopping_) return;
      result_ = Result{sample.received, frame.sequence, std::move(image),
                       std::move(faces)};
    }
  } catch (...) {
    fail();
  }

  Detector& detector_;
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
  Viewer() {
    setWindowTitle("Team 12 | Local face detection");
    auto* layout = new QVBoxLayout(this);
    image_.setFixedSize(kWidth, kHeight);
    image_.setAlignment(Qt::AlignCenter);
    layout->addWidget(&image_);
    layout->addWidget(&metrics_);
    clearFrame();
  }

  void showResult(std::optional<Result> result) {
    const auto now = Clock::now();
    if (!result || now - result->received >= kExpiry) {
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
    if (shown - result->received >= kExpiry) {
      clearFrame();
      return;
    }
    received_ = result->received;
    sequence_ = result->sequence;
    image_.setPixmap(pixmap);
    while (!times_.empty() && shown - times_.front() > 2s) times_.pop_front();
    times_.push_back(shown);
    const auto seconds = std::chrono::duration<double>(shown - times_.front()).count();
    const auto fps = seconds > 0 ? (times_.size() - 1) / seconds : 0.0;
    const auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(
        shown - received_).count();
    metrics_.setText(QString("Faces %1   |   Local latency %2 ms   |   %3 FPS   |   Frame %4")
                         .arg(count).arg(static_cast<qlonglong>(delay))
                         .arg(fps, 0, 'f', 1).arg(*sequence_));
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
    image_.setText("Waiting for a fresh local camera frame");
    metrics_.setText("Faces unavailable   |   Local latency unavailable   |   0 FPS");
  }

  QLabel image_, metrics_;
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

  bool step(const Viewer& window) {
    if (Clock::now() - started_ > 15s)
      throw std::runtime_error("Timed out waiting for loopback inference or expiry");
    if (phase_ == 0 && window.displays(65535, Qt::red)) phase_ = 1;
    if (phase_ == 1 && window.displays(0, Qt::blue)) {
      phase_ = 2;
      lastSend_ = Clock::now();
    }
    if (phase_ == 2) {
      publisher_.send(zmq::buffer("bad", 3), zmq::send_flags::dontwait);
      return window.waiting() && Clock::now() - lastSend_ > kExpiry;
    }
    const auto size = phase_ == 0 ? kLegacySize : kCompactSize;
    if (phase_ != prepared_) {
      for (std::size_t i = 0; i < kPixels; i += 3) {
        rgb_[i] = phase_ == 0 ? 255 : 0;
        rgb_[i + 2] = phase_ == 0 ? 0 : 255;
      }
      if (!encode(packet_.data(), size, phase_ == 0 ? 65535 : 0,
                  rgb_.data(), rgb_.size()))
        throw std::runtime_error("Cannot construct loopback packet");
      prepared_ = phase_;
    }
    publisher_.send(zmq::buffer(packet_.data(), size), zmq::send_flags::dontwait);
    return false;
  }

 private:
  zmq::context_t context_{1};
  zmq::socket_t publisher_{context_, zmq::socket_type::pub};
  std::vector<std::uint8_t> rgb_, packet_;
  int phase_ = 0, prepared_ = -1;
  Clock::time_point started_ = Clock::now(), lastSend_{};
};

int run(QApplication& app, Detector& detector, bool test) {
  std::optional<Loopback> mock;
  if (test) mock.emplace();
  Pipeline pipeline(detector);
  Viewer viewer;
  QTimer refresh;
  bool passed = false;
  QObject::connect(&refresh, &QTimer::timeout, &viewer, [&] {
    try {
      viewer.showResult(pipeline.take());
      if (mock && mock->step(viewer)) {
        passed = true;
        app.quit();
      }
    } catch (const std::exception& problem) {
      std::cerr << "Face view failed: " << problem.what() << '\n';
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
  if (!test || status != 0) return status;
  if (!passed || Clock::now() - shutdown > 1s) {
    std::cerr << "Loopback or shutdown check failed\n";
    return 1;
  }
  std::cout << "Model inference, legacy/compact loopback, frame rollover, "
               "expiry and idle shutdown passed\n";
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  const bool test = argc == 3 && std::string(argv[2]) == "--self-test";
  if ((argc != 2 && !test) || std::string(argv[1]) == "--self-test") {
    std::cerr << "Usage: team12_face_view YUNET.onnx [--self-test]\n";
    return 2;
  }
  const QFileInfo model(QString::fromLocal8Bit(argv[1]));
  if (!model.isFile() || !model.isReadable() || model.size() <= 0) {
    std::cerr << "Missing, unreadable or empty YuNet model: " << argv[1] << '\n';
    return 2;
  }
  try {
    const std::string path(argv[1]);
    cv::setNumThreads(1);
    Detector detector(path);
    if (test && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
      qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    return run(app, detector, test);
  } catch (const std::exception& error) {
    std::cerr << "Cannot start face view: " << error.what() << '\n';
    return 1;
  }
}
