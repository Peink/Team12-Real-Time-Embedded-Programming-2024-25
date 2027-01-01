#pragma once

#include <cstring>
#include <string_view>

#ifdef __linux__
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "mutex_node.hpp"

namespace team12 {

// Both producers share an unconnected datagram socket. A receiver restart
// needs no reconnect, and a missing or full socket never holds up the lock.
class UnlockNotifier {
 public:
  explicit UnlockNotifier(const std::string& path) {
#ifdef __linux__
    if (path.empty() || path.front() != '/' || path.size() >= sizeof(address_.sun_path))
      return;
    address_.sun_family = AF_UNIX;
    std::memcpy(address_.sun_path, path.c_str(), path.size() + 1);
    fd_ = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
#else
    (void)path;
#endif
  }

  UnlockNotifier(const UnlockNotifier&) = delete;
  UnlockNotifier& operator=(const UnlockNotifier&) = delete;

  ~UnlockNotifier() {
#ifdef __linux__
    if (fd_ >= 0) ::close(fd_);
#endif
  }

  static std::string_view message(lcy::UnlockResult result) {
    switch (result) {
      case lcy::UnlockResult::PinAccepted: return "pin_ok";
      case lcy::UnlockResult::PinRejected: return "pin_fail";
      case lcy::UnlockResult::FingerAccepted: return "finger_ok";
      case lcy::UnlockResult::FingerRejected: return "finger_fail";
    }
    return {};
  }

  void send(lcy::UnlockResult result) const noexcept {
#ifdef __linux__
    if (fd_ < 0) return;
    const auto text = message(result);
    if (!text.empty())
      ::sendto(fd_, text.data(), text.size(), MSG_DONTWAIT | MSG_NOSIGNAL,
               reinterpret_cast<const sockaddr*>(&address_), sizeof(address_));
#else
    (void)result;
#endif
  }

 private:
#ifdef __linux__
  sockaddr_un address_{};
  int fd_ = -1;
#endif
};

}  // namespace team12
