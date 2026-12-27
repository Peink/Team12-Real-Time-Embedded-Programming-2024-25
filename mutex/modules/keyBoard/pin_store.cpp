#include "pin_store.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace keypad {
namespace {

bool writePin(int fd, const Pin& pin) {
  std::size_t offset = 0;
  while (offset < pin.size()) {
    const auto count = ::write(fd, pin.data() + offset, pin.size() - offset);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
    offset += static_cast<std::size_t>(count);
  }
  return true;
}

bool syncFile(int fd) {
  int result;
  do {
    result = ::fsync(fd);
  } while (result < 0 && errno == EINTR);
  return result == 0;
}

std::optional<Pin> readPin(int fd) {
  struct stat info {};
  if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) return std::nullopt;

  // Reserve one extra byte beyond a PIN with CRLF to detect trailing data.
  char bytes[Pin{}.size() + 3];
  std::size_t used = 0;
  while (used < sizeof(bytes)) {
    const auto count = ::read(fd, bytes + used, sizeof(bytes) - used);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0) return std::nullopt;
    if (count == 0) return parsePin({bytes, used});
    used += static_cast<std::size_t>(count);
  }
  return std::nullopt;
}

}  // namespace

PinFile::PinFile(std::string path) : path_(std::move(path)) {}

std::optional<Pin> PinFile::load() const {
  if (path_.find('\0') != std::string::npos) return std::nullopt;
  const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return std::nullopt;
  const auto pin = readPin(fd);
  if (::close(fd) != 0) return std::nullopt;
  return pin;
}

SaveResult PinFile::save(const Pin& pin) const {
  if (path_.empty() || path_.find('\0') != std::string::npos ||
      !parsePin({pin.data(), pin.size()})) {
    return SaveResult::Unchanged;
  }
  struct stat info {};
  if (::lstat(path_.c_str(), &info) == 0) {
    if (!S_ISREG(info.st_mode)) return SaveResult::Unchanged;
  } else if (errno != ENOENT) {
    return SaveResult::Unchanged;
  }

  const auto slash = path_.rfind('/');
  const auto parent = slash == std::string::npos ? "." : path_.substr(0, slash + 1);
  std::string temp = path_ + ".XXXXXX";
  const int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir < 0) return SaveResult::Unchanged;

  // mkostemp opens an exclusive file in the same directory as the target.
  const int fd = ::mkostemp(temp.data(), O_CLOEXEC);
  if (fd < 0) {
    ::close(dir);
    return SaveResult::Unchanged;
  }
  const bool ready = ::fchmod(fd, S_IRUSR | S_IWUSR) == 0 &&
                     writePin(fd, pin) && syncFile(fd);
  // A failed close must prevent replacement. Never retry close on Linux.
  const bool closed = ::close(fd) == 0;
  if (!ready || !closed || ::rename(temp.c_str(), path_.c_str()) != 0) {
    ::unlink(temp.c_str());
    ::close(dir);
    return SaveResult::Unchanged;
  }

  // The path now refers to the new inode. Do not assume the old PIN is valid.
  const bool synced = syncFile(dir);
  const bool dirClosed = ::close(dir) == 0;
  if (!synced || !dirClosed || load() != pin) return SaveResult::Uncertain;
  return SaveResult::Saved;
}

}  // namespace keypad
