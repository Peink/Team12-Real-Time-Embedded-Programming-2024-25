#include "data_finger_impl.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using State = dataFingerImpl::State;
using Bytes = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

enum class Fault { None, Interrupt, ShortWrite, Error };
std::atomic<Fault> fault{Fault::None};
std::atomic<int> writes{0};

void check(bool ok, int line) {
  if (!ok) throw std::runtime_error("Fingerprint PTY check failed on line " + std::to_string(line));
}
#define CHECK(expr) check((expr), __LINE__)

// Independent wire fixtures. The pseudo-reader never opens a physical device.
Bytes packet(std::uint8_t type, const Bytes& body) {
  Bytes frame{0xef, 1, 0xff, 0xff, 0xff, 0xff, type, 0,
              static_cast<std::uint8_t>(body.size() + 2)};
  frame.insert(frame.end(), body.begin(), body.end());
  unsigned sum = 0;
  for (std::size_t i = 6; i < frame.size(); ++i) sum += frame[i];
  frame.push_back(static_cast<std::uint8_t>(sum >> 8));
  frame.push_back(static_cast<std::uint8_t>(sum));
  return frame;
}

const Bytes capture{1}, extract{2, 1}, search{0x1b, 1, 0, 0, 0, 100};
const Bytes match{0, 0, 5, 0, 64};

struct Pty {
  int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
  int slave = -1;
  std::string path;

  Pty() {
    CHECK(master >= 0 && !::grantpt(master) && !::unlockpt(master));
    const char* name = ::ptsname(master);
    CHECK(name);
    path = name;
    // Hold a peer open to deliver a late response even after session failure.
    slave = ::open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    CHECK(slave >= 0);
  }
  ~Pty() {
    if (master >= 0) ::close(master);
    ::close(slave);
  }

  bool readable(int timeout) const {
    pollfd p{master, POLLIN, 0};
    int rc;
    do {
      rc = ::poll(&p, 1, timeout);
    } while (rc < 0 && errno == EINTR);
    CHECK(rc >= 0 && !(p.revents & (POLLHUP | POLLERR | POLLNVAL)));
    return rc > 0;
  }

  void expect(const Bytes& body) const {
    const auto expected = packet(1, body);
    Bytes actual(expected.size());
    for (std::size_t offset = 0; offset < actual.size();) {
      CHECK(readable(1500));
      auto n = ::read(master, actual.data() + offset, actual.size() - offset);
      CHECK(n > 0);
      offset += static_cast<std::size_t>(n);
    }
    CHECK(actual == expected);
  }

  void send(const Bytes& bytes) const;
  void reply(const Bytes& body = {0}) const { send(packet(7, body)); }
};

struct Fixture {
  Pty pty;
  std::mutex mutex;
  std::vector<std::string> sounds;
  std::vector<lcy::UnlockResult> results;
  Clock::time_point completion{};
  dataFingerImpl node;

  explicit Fixture(const std::string& counter, std::chrono::milliseconds timeout = 2s)
      : node(pty.path, counter, timeout) {
    node.setAudioSink([this](const char* file) {
      std::lock_guard<std::mutex> lock(mutex);
      sounds.emplace_back(file);
      completion = Clock::now();
    });
    node.setUnlockSink([this](lcy::UnlockResult result) {
      std::lock_guard<std::mutex> lock(mutex);
      results.push_back(result);
    });
    node.onInit();
    node.onInit();
    pty.expect({0x13, 0, 0, 0, 0});
    pty.reply();
    wait(State::Ready);
  }

  void wait(State state) const {
    const auto limit = Clock::now() + 3s;
    while (node.state() != state) {
      CHECK(Clock::now() < limit);
      std::this_thread::sleep_for(100us);
    }
  }

  void dispatch(int type = KEY_PRESS_EVENT, int key = 15) {
    lcy::mutex_event_with_param event;
    event.event_type = type;
    if (type == KEY_PRESS_EVENT) event.param = &key;
    node.hasEventCallback(event);
  }

  Clock::time_point feedback(const std::vector<std::string>& expected,
                            const std::vector<lcy::UnlockResult>& events = {}) {
    std::lock_guard<std::mutex> lock(mutex);
    CHECK(sounds == expected);
    sounds.clear();
    CHECK(results == events);
    results.clear();
    return completion;
  }
};

void protocol(const std::string& path) {
  Fixture f(path);
  f.dispatch(KEY_PRESS_EVENT, 1);
  f.dispatch(VERIFICATION_FINGER_EVENT);  // Key 15 is the single entry point.
  CHECK(f.node.state() == State::Ready);
  fault = Fault::Interrupt;
  f.dispatch();
  f.pty.expect(capture);
  CHECK(fault == Fault::None && f.node.state() == State::Busy);
  f.dispatch(ADD_FINGER_EVENT);
  f.dispatch(DELETE_FINGER_EVENT);
  f.dispatch();
  f.feedback({"10.wav", "14.wav", "16.wav", "12.wav"});
  const auto response = packet(7, {0});
  f.pty.send(Bytes(response.begin(), response.begin() + 7));
  CHECK(!f.pty.readable(10));
  fault = Fault::ShortWrite;
  f.pty.send(Bytes(response.begin() + 7, response.end()));
  f.pty.expect(extract);
  CHECK(fault == Fault::None);
  f.pty.reply();
  f.pty.expect(search);
  f.pty.reply({9});  // Clean negative response keeps the session usable.
  f.wait(State::Ready);
  f.feedback({"12.wav"}, {lcy::UnlockResult::FingerRejected});
  CHECK(!f.pty.readable(10));

  std::ofstream(path, std::ios::binary).put(0);
  f.dispatch(ADD_FINGER_EVENT);
  for (const Bytes& cmd : {capture, extract, capture, Bytes{2, 2}, Bytes{3},
                           Bytes{5}, Bytes{6, 2, 0, 1}}) {
    f.pty.expect(cmd);
    f.pty.reply(cmd == Bytes{3} ? Bytes{0, 0, 64} : Bytes{0});
  }
  f.wait(State::Ready);
  f.feedback({"10.wav", "10.wav", "13.wav"});
  CHECK(std::ifstream(path, std::ios::binary).get() == 1);
  f.dispatch(DELETE_FINGER_EVENT);
  f.pty.expect({0x0d});
  f.pty.reply();
  f.wait(State::Ready);
  f.feedback({"15.wav"});
  CHECK(std::ifstream(path, std::ios::binary).get() == 0);
}

void failures(const std::string& path) {
  {
    dataFingerImpl missing(path + ".absent", path);
    missing.onInit();
    CHECK(missing.state() == State::Offline);
  }
  {
    Fixture f(path);
    f.pty.reply();  // Unsolicited data while idle invalidates the session.
    f.wait(State::Offline);
    f.feedback({});
  }
  {
    Fixture f(path);
    ::close(f.pty.master);
    f.pty.master = -1;
    f.wait(State::Offline);
    f.feedback({});
  }
  {
    Fixture f(path);
    fault = Fault::Error;
    f.dispatch();
    f.wait(State::Offline);
    CHECK(fault == Fault::None && !f.pty.readable(10));
    f.feedback({"10.wav", "12.wav"});
  }
  {
    Fixture f(path);
    f.dispatch();
    f.pty.expect(capture);
    auto bad = packet(7, {0});
    bad.back() ^= 1;
    f.pty.send(bad);
    f.wait(State::Offline);
    f.feedback({"10.wav", "12.wav"});
  }
  {
    Fixture f(path, 250ms);
    f.dispatch(DELETE_FINGER_EVENT);
    f.pty.expect({0x0d});
    f.wait(State::Offline);
    f.feedback({"9.wav"});
    f.pty.reply();  // A timeout cannot turn into a later task's success.
    f.node.onInit();
    f.dispatch();
    f.dispatch(DELETE_FINGER_EVENT);
    CHECK(f.node.state() == State::Offline && !f.pty.readable(20));
    f.feedback({"12.wav", "16.wav"});
  }
  {
    Fixture f(path);
    f.dispatch();
    f.pty.expect(capture);
    ::close(f.pty.master);
    f.pty.master = -1;
    f.wait(State::Offline);
    f.feedback({"10.wav", "12.wav"});
  }
  {
    Fixture f(path + "/counter");  // Invalid local path after a sensor success.
    f.dispatch(DELETE_FINGER_EVENT);
    f.pty.expect({0x0d});
    f.pty.reply();
    f.wait(State::Offline);
    f.feedback({"9.wav"});
    CHECK(!f.pty.readable(10));
  }
  for (bool retry : {false, true}) {
    Fixture f(path, 5s);
    f.dispatch();
    f.pty.expect(capture);
    if (retry) {
      f.pty.reply({2});
      CHECK(!f.pty.readable(10));
    }
    auto start = Clock::now();
    f.node.stop();
    f.node.stop();
    auto elapsed = Clock::now() - start;
    CHECK(elapsed < 1s && f.node.state() == State::Stopped);
    f.dispatch();
    CHECK(!f.pty.readable(10));
    f.feedback({"10.wav"});
    std::cout << "PTY stop during " << (retry ? "retry" : "reply") << " wait: "
              << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
              << " us\n";
  }
}

constexpr int rounds = 1000;

void report(const char* metric, std::vector<double>& samples) {
  std::sort(samples.begin(), samples.end());
  std::cout << "PTY " << metric << " (us), n=" << samples.size();
  for (int p : {50, 95, 99})
    std::cout << " p" << p << '=' << samples[samples.size() * p / 100 - 1];
  std::cout << '\n';
}

// Compare only the TX paths, alternating their order on one PTY. Each sends
// the same three prebuilt frames, without simulating scanner or USB latency.
int measureTransmit() {
  Pty pty;
  SerialTermios port(pty.path, 57600, "test");
  CHECK(port.serialOpen());
  const auto frames = {packet(1, capture), packet(1, extract), packet(1, search)};
  std::vector<double> legacy, current;
  int baseline = 0;
  for (int i = -20; i < rounds; ++i) {
    for (bool perByte : {i % 2 == 0, i % 2 != 0}) {
      writes = 0;
      const auto start = Clock::now();
      for (const auto& frame : frames) {
        if (perByte) {
          for (const auto byte : frame) CHECK(::write(pty.slave, &byte, 1) == 1);
        } else {
          CHECK(port.writeFrame(frame.data(), frame.size(), start + 2s));
        }
      }
      const auto end = Clock::now();
      CHECK(writes == (perByte ? 42 : 3));
      if (perByte) baseline = writes.load();
      if (i >= 0) {
        (perByte ? legacy : current).push_back(
            std::chrono::duration<double, std::micro>(end - start).count());
      }
      for (const auto& body : {capture, extract, search}) pty.expect(body);
    }
  }
  report("TX only, legacy byte-write replay", legacy);
  report("TX only, current framed write", current);
  return baseline;
}

// The full measurement uses a real worker and synthetic ACKs, without audio.
void measure(const std::string& path) {
  const int baseline = measureTransmit();
  Fixture f(path);
  std::vector<double> latency, callback;
  for (int i = -20; i < rounds; ++i) {
    if (i == 0) writes = 0;
    const auto start = Clock::now();
    f.dispatch();
    const auto returned = Clock::now();
    f.pty.expect(capture);
    f.pty.reply();
    f.pty.expect(extract);
    f.pty.reply();
    f.pty.expect(search);
    f.pty.reply(match);
    f.wait(State::Ready);
    const auto done = f.feedback({"10.wav", "11.wav"}, {lcy::UnlockResult::FingerAccepted});
    if (i >= 0) {
      latency.push_back(std::chrono::duration<double, std::micro>(done - start).count());
      callback.push_back(std::chrono::duration<double, std::micro>(returned - start).count());
    }
  }
  CHECK(writes == 3 * rounds);
  std::cout << "PTY successful verification, write calls per operation: legacy replay="
            << baseline << ", current=" << writes / rounds << '\n';
  report("callback", callback);
  report("event to result", latency);
}
}  // namespace

extern "C" ssize_t __real_write(int, const void*, size_t);
extern "C" ssize_t __wrap_write(int fd, const void* data, size_t size) {
  if (fd <= STDERR_FILENO) return __real_write(fd, data, size);
  ++writes;
  switch (fault.exchange(Fault::None)) {
    case Fault::Interrupt: errno = EINTR; return -1;
    case Fault::Error: errno = EIO; return -1;
    case Fault::ShortWrite: size /= 2; break;
    case Fault::None: break;
  }
  return __real_write(fd, data, size);
}

void Pty::send(const Bytes& bytes) const {
  CHECK(__real_write(master, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
}

int main() {
  char dir[] = "/tmp/team12-finger-XXXXXX";
  if (!::mkdtemp(dir)) return 1;
  int result = 0;
  try {
    const std::string path = std::string(dir) + "/counter";
    protocol(path);
    failures(path);
    measure(path);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  fs::remove_all(dir);
  return result;
}
