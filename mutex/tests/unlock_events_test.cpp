#include "unlock_notifier.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using lcy::UnlockResult;
using team12::UnlockNotifier;

void check(bool ok, int line) {
  if (!ok) throw std::runtime_error("Unlock event check failed on line " + std::to_string(line));
}
#define CHECK(expr) check((expr), __LINE__)

struct Producer : lcy::mutexNode {
  void onInit() override {}
  void hasEventCallback(lcy::mutex_event_with_param&) override {}
  using lcy::mutexNode::reportUnlock;
};

constexpr UnlockResult results[] = {UnlockResult::PinAccepted, UnlockResult::PinRejected,
                                    UnlockResult::FingerAccepted, UnlockResult::FingerRejected};

void messages() {
  Producer node;
  std::vector<std::string_view> sent;
  node.reportUnlock(UnlockResult::PinAccepted);
  node.setUnlockSink([&](UnlockResult result) { sent.push_back(UnlockNotifier::message(result)); });
  for (const auto result : results) node.reportUnlock(result);
  node.setUnlockSink({});
  node.reportUnlock(UnlockResult::FingerRejected);
  const std::vector<std::string_view> expected{"pin_ok", "pin_fail", "finger_ok", "finger_fail"};
  CHECK(sent == expected);
}

#ifdef __linux__
void datagrams(const std::string& path) {
  CHECK(!::unsetenv("TEAM12_ALERT_SOCKET"));
  CHECK(!::setenv("HOME", "/test", 1));
  CHECK(team12::runtime::alertSocket() == "/test/.config/team12-viewer/device.sock");
  CHECK(!::setenv("TEAM12_ALERT_SOCKET", "", 1));
  CHECK(team12::runtime::alertSocket().empty());
  CHECK(!::setenv("TEAM12_ALERT_SOCKET", path.c_str(), 1));
  UnlockNotifier sender(team12::runtime::alertSocket());
  sender.send(UnlockResult::PinRejected);  // No listener yet.

  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  CHECK(path.size() < sizeof(address.sun_path));
  std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
  for (int restart = 0; restart < 2; ++restart) {
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    CHECK(!::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)));
    for (const auto result : results) {
      sender.send(result);
      char data[64];
      auto size = ::recv(fd, data, sizeof(data), 0);
      CHECK(size > 0 && std::string_view(data, size) == UnlockNotifier::message(result));
    }
    // A blocking implementation hangs here once the receive queue is full.
    for (int i = 0; i < 100; ++i) sender.send(UnlockResult::PinRejected);
    CHECK(!::close(fd));
    sender.send(UnlockResult::PinAccepted);  // Stale path.
    CHECK(!::unlink(path.c_str()));
  }
}
#endif
}  // namespace

int main(int argc, char** argv) {
  int status = EXIT_SUCCESS;
#ifdef __linux__
  // The Python integration test supplies its own isolated temporary socket.
  if (argc == 3 && std::string_view(argv[1]) == "--fixture") {
    UnlockNotifier sender(argv[2]);
    for (const auto result : results) sender.send(result);
    return EXIT_SUCCESS;
  }
  char dir[] = "/tmp/team12-events-XXXXXX";
  if (!::mkdtemp(dir)) return EXIT_FAILURE;
  const std::string path = std::string(dir) + "/device.sock";
#else
  (void)argc;
  (void)argv;
#endif
  try {
    messages();
#ifdef __linux__
    datagrams(path);
#endif
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    status = EXIT_FAILURE;
  }
#ifdef __linux__
  ::unlink(path.c_str());
  ::rmdir(dir);
#endif
  return status;
}
