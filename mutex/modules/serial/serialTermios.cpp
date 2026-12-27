#include "serialTermios.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <utility>

using namespace std::chrono_literals;

SerialTermios::SerialTermios(std::string path, speed_t baudrate, std::string name)
    : path_(std::move(path)), baudrate_(baudrate) {
  name_ = std::move(name);
}

SerialTermios::~SerialTermios() { serialClose(); }

bool SerialTermios::serialOpen() {
  if (isOpen_) return true;
  fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) return false;
  wakeFd_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (wakeFd_ < 0 || !configurePort()) {
    serialClose();
    return false;
  }
  isOpen_ = true;
  return true;
}

void SerialTermios::serialClose() {
  isOpen_ = false;
  if (fd_ >= 0) ::close(fd_);
  if (wakeFd_ >= 0) ::close(wakeFd_);
  fd_ = wakeFd_ = -1;
}

void SerialTermios::wake() const {
  if (wakeFd_ < 0) return;
  while (eventfd_write(wakeFd_, 1) < 0 && errno == EINTR) {}
}

// A serial read when there is no outstanding command is ambiguous. Watch
// for it and for disconnects even when the user is not pressing any keys.
bool SerialTermios::waitForRequest() const {
  if (!isOpen_) return false;
  pollfd fds[] = {{fd_, POLLIN, 0}, {wakeFd_, POLLIN, 0}};
  int rc;
  do {
    rc = ::poll(fds, 2, -1);
  } while (rc < 0 && errno == EINTR);
  if (rc < 0 || fds[0].revents || !(fds[1].revents & POLLIN)) return false;
  eventfd_t count;
  do {
    rc = ::eventfd_read(wakeFd_, &count);
  } while (rc < 0 && errno == EINTR);
  return rc == 0;
}

bool SerialTermios::configurePort() {
  termios tty{};
  if (tcgetattr(fd_, &tty) != 0) return false;
  speed_t speed;
  switch (baudrate_) {
    case 57600: speed = B57600; break;
    case 115200: speed = B115200; break;
    default: return false;
  }
  if (cfsetospeed(&tty, speed) != 0 || cfsetispeed(&tty, speed) != 0) return false;
  tty.c_iflag = tty.c_lflag = tty.c_oflag = 0;
  tty.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
  tty.c_cflag |= CS8 | CLOCAL | CREAD;
  tty.c_cc[VMIN] = 1;
  tty.c_cc[VTIME] = 0;
  return tcsetattr(fd_, TCSANOW, &tty) == 0;
}

// Return 1 for readiness, 0 for timeout, -1 for cancellation or I/O failure.
// A write is never started with unsolicited bytes waiting in the input queue.
int SerialTermios::waitFor(short events, Clock::time_point deadline) const {
  if (!isOpen_) return -1;
  pollfd fds[] = {{fd_, static_cast<short>(events | POLLIN), 0},
                  {wakeFd_, POLLIN, 0}};
  for (;;) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
    if (left.count() <= 0) return 0;
    const int ms = left.count() > INT_MAX ? INT_MAX : static_cast<int>(left.count());
    const auto rc = ::poll(fds, 2, ms);
    if (rc < 0 && errno == EINTR) continue;
    if (rc <= 0) return rc;
    if (fds[1].revents || (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) return -1;
    if (events == POLLOUT && (fds[0].revents & POLLIN)) return -1;
    if (Clock::now() >= deadline) return 0;
    if (fds[0].revents & events) return 1;
  }
}

bool SerialTermios::waitQuiet(std::chrono::milliseconds interval) {
  return waitFor(POLLIN, Clock::now() + interval) == 0;
}

bool SerialTermios::writeFrame(const std::uint8_t* data, std::size_t size,
                               Clock::time_point deadline) {
  if (!data || size == 0) return false;
  while (size) {
    if (waitFor(POLLOUT, deadline) != 1) return false;
    const auto n = ::write(fd_, data, size);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
    if (n <= 0) return false;
    data += n;
    size -= static_cast<std::size_t>(n);
  }
  return true;
}

ssize_t SerialTermios::readSome(std::uint8_t* data, std::size_t size,
                               Clock::time_point deadline) {
  if (!data || !size) return -1;
  for (;;) {
    const int rc = waitFor(POLLIN, deadline);
    if (rc <= 0) return rc;
    const auto n = ::read(fd_, data, size);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
    return n == 0 ? -1 : n;
  }
}

ssize_t SerialTermios::sendData(const char* buffer, ssize_t len) {
  if (len <= 0) return -1;
  return writeFrame(reinterpret_cast<const std::uint8_t*>(buffer), len,
                    Clock::now() + 2s) ? len : -1;
}

ssize_t SerialTermios::receiveData(char* buffer, ssize_t max_len) {
  if (max_len <= 0) return -1;
  return readSome(reinterpret_cast<std::uint8_t*>(buffer), max_len,
                  Clock::now() + 100ms);
}
