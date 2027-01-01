#include "finger.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>

#include "acknowledgement.hpp"
#include "verification.hpp"

namespace fingerprint {
namespace {

using Byte = std::uint8_t;
constexpr Byte lastPage = 99;
constexpr Byte transportError = 0xff;

// Keep the legacy one-byte format. A deliberately empty file denotes a
// provisioned empty reader. A missing or damaged file is not an empty reader.
std::optional<Byte> readCounter(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return std::nullopt;
  struct stat info {};
  Byte number = 0;
  const bool valid = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
                     (info.st_size == 0 ||
                      (info.st_size == 1 && ::read(fd, &number, 1) == 1));
  if (::close(fd) != 0 || !valid || number > lastPage) return std::nullopt;
  return number;
}

bool saveCounter(const std::string& path, Byte number) {
  std::string temp = path + ".XXXXXX";
  const auto slash = path.rfind('/');
  const auto parent = slash == std::string::npos ? "." : path.substr(0, slash + 1);
  const int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir < 0) return false;
  const int fd = ::mkostemp(temp.data(), O_CLOEXEC);
  if (fd < 0) {
    ::close(dir);
    return false;
  }
  ssize_t written;
  do {
    written = ::write(fd, &number, 1);
  } while (written < 0 && errno == EINTR);
  const bool saved = written == 1 && ::fsync(fd) == 0;
  const bool closed = ::close(fd) == 0;
  if (!saved || !closed || ::rename(temp.c_str(), path.c_str()) != 0) {
    ::unlink(temp.c_str());
    ::close(dir);
    return false;
  }
  const bool synced = ::fsync(dir) == 0;
  return ::close(dir) == 0 && synced && readCounter(path) == number;
}

}  // namespace

Sensor::Sensor(SerialTermios& port, const std::string& counter,
               std::chrono::milliseconds timeout, std::function<void()> prompt)
    : port_(port), counter_(counter), timeout_(timeout), prompt_(std::move(prompt)) {}

bool Sensor::start() {
  online_ = true;
  online_ = command({0x13, 0, 0, 0, 0}) == kSuccess;
  return online_;
}

Sensor::Byte Sensor::command(std::initializer_list<Byte> payload,
                             std::size_t resultSize) {
  if (!online_) return transportError;
  // Fail closed unless one complete, unambiguous response is validated.
  online_ = false;
  std::array<Byte, 17> frame{0xef, 1, 0xff, 0xff, 0xff, 0xff, 1, 0};
  if (payload.size() == 0 || payload.size() > frame.size() - 11) return transportError;
  frame[8] = static_cast<Byte>(payload.size() + 2);
  auto pos = std::copy(payload.begin(), payload.end(), frame.begin() + 9);
  std::uint16_t sum = 0;
  for (auto it = frame.begin() + 6; it != pos; ++it) sum += *it;
  *pos++ = static_cast<Byte>(sum >> 8);
  *pos++ = static_cast<Byte>(sum);

  // Partial writes, fragmented replies and signal interruptions share one budget.
  const auto deadline = SerialTermios::Clock::now() + timeout_;
  if (!port_.writeFrame(frame.data(), pos - frame.begin(), deadline)) return transportError;
  Acknowledgement ack;
  while (!ack.ready()) {
    Byte chunk[45];  // One byte larger than the maximum accepted reply.
    const auto n = port_.readSome(chunk, sizeof(chunk), deadline);
    if (n <= 0) return transportError;
    ack.append(chunk, static_cast<std::size_t>(n));
  }
  const auto* reply = ack.validate(0xffffffff, resultSize);
  if (!reply) return transportError;
  if (resultSize == 4 && reply[9] == kSuccess)
    matchedPage_ = static_cast<std::uint16_t>((reply[10] << 8) | reply[11]);
  online_ = true;
  return reply[9];
}

void Sensor::waitForFinger() {
  if (!port_.waitQuiet(std::chrono::milliseconds(500))) online_ = false;
}

Outcome Sensor::verifyFinger() {
  prompt_();
  const auto result = verify(
      [this] { return command({0x01}); },
      [this] { return command({0x02, 1}); },
      [this] { return command({0x1b, 1, 0, 0, 0, lastPage + 1}, 4); },
      [this] { waitForFinger(); });
  if (result == Outcome::Success && matchedPage_ > lastPage) return Outcome::Failed;
  return result;
}

Outcome Sensor::commitCounter(Byte status, Byte number) {
  // Storage and erasure are not idempotent. A lost ACK or a failed local
  // commit requires reconciliation, never an automatic replay.
  if (!online_) return Outcome::Uncertain;
  if (status != kSuccess) return Outcome::Failed;
  if (saveCounter(counter_, number)) return Outcome::Success;
  online_ = false;
  return Outcome::Uncertain;
}

Outcome Sensor::enroll() {
  const auto number = readCounter(counter_);
  if (!number || *number >= lastPage) return Outcome::Failed;
  for (Byte buffer : {1, 2}) {
    prompt_();
    if (!captureImage([this] { return command({0x01}); },
                      [this] { waitForFinger(); }) ||
        command({0x02, buffer}) != kSuccess) return Outcome::Failed;
  }
  if (command({0x03}, 2) != kSuccess || command({0x05}) != kSuccess)
    return Outcome::Failed;
  const Byte next = *number + 1;
  return commitCounter(command({0x06, 2, 0, next}), next);
}

Outcome Sensor::eraseAll() {
  return commitCounter(command({0x0d}), 0);
}

}  // namespace fingerprint
