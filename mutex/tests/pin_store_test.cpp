#include "pin_store.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using keypad::Pin;
using keypad::PinFile;
using keypad::SaveResult;

enum class Fault {
  None, ShortWrite, ShortThenError, WriteError, FileSync, Close, Rename,
  DirectorySync, Readback
};
Fault fault = Fault::None;

int failIo() {
  fault = Fault::None;
  errno = EIO;
  return -1;
}

void require(bool passed, const char* message) {
  if (!passed) throw std::runtime_error(message);
}

void checkStore(const fs::path& dir) {
  const auto path = dir / "test-pin";
  const PinFile store(path.string());
  const Pin first{'0', '2', '6', '3', '4', '7'};
  const Pin next{'4', '9', '5', '7', '1', '8'};
  require(!store.load(), "Missing file accepted");
  const PinFile missingParent((dir / "missing" / "test-pin").string());
  require(missingParent.save(first) == SaveResult::Unchanged,
          "Could not create a temporary file but reported success");
  require(store.save(first) == SaveResult::Saved, "Initial save failed");
  require(store.load() == first, "PIN with a leading zero did not round-trip");
  struct stat info {};
  require(::stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600 &&
              info.st_size == 6,
          "Wrong file permissions or size");

  Pin invalid = first;
  invalid[4] = '\0';
  require(store.save(invalid) == SaveResult::Unchanged && store.load() == first,
          "Invalid PIN replaced the old file");

  const auto trySave = [&](Fault inject, SaveResult expected, const Pin& onDisk) {
    fault = inject;
    const auto result = store.save(next);
    require(fault == Fault::None, "Requested I/O fault was not triggered");
    require(result == expected, "Wrong result for injected I/O fault");
    require(store.load() == onDisk, "Unexpected PIN after injected I/O fault");
    for (const auto& entry : fs::directory_iterator(dir)) {
      require(entry.path() == path, "Temporary file leaked");
    }
  };

  for (auto error : {Fault::ShortThenError, Fault::FileSync, Fault::Close,
                     Fault::Rename}) {
    trySave(error, SaveResult::Unchanged, first);
  }
  trySave(Fault::ShortWrite, SaveResult::Saved, next);
  for (auto error : {Fault::DirectorySync, Fault::Readback}) {
    require(store.save(first) == SaveResult::Saved, "Test reset failed");
    trySave(error, SaveResult::Uncertain, next);
  }

  const auto link = dir / "link";
  fs::create_symlink(path, link);
  const PinFile alias(link.string());
  require(!alias.load() && alias.save(first) == SaveResult::Unchanged &&
              fs::is_symlink(link) && store.load() == next,
          "Symlink target was read or modified");

  for (auto suffix : {"", "\n", "\r\n"}) {
    std::ofstream(path, std::ios::binary) << "026347" << suffix;
    require(store.load() == first, "Valid line ending rejected");
  }
  for (auto text : {"", "02634", "0263470", "02634x", "026347\r",
                    "026347\n\n", "026347\r\nx", "026347\n495718"}) {
    std::ofstream(path, std::ios::binary) << text;
    require(!store.load(), "Malformed file accepted");
  }
}
}  // namespace

// GNU ld --wrap redirects only this test executable's calls. The device
// library uses the normal POSIX functions with no failure-injection code.
extern "C" {
ssize_t __real_write(int, const void*, size_t);
ssize_t __real_read(int, void*, size_t);
int __real_fsync(int);
int __real_close(int);
int __real_rename(const char*, const char*);

ssize_t __wrap_write(int fd, const void* data, size_t len) {
  if (fault == Fault::ShortWrite || fault == Fault::ShortThenError) {
    fault = fault == Fault::ShortWrite ? Fault::None : Fault::WriteError;
    return __real_write(fd, data, len / 2);
  }
  if (fault == Fault::WriteError) return failIo();
  return __real_write(fd, data, len);
}

int __wrap_fsync(int fd) {
  struct stat info {};
  if (::fstat(fd, &info) != 0) return -1;
  if ((fault == Fault::DirectorySync && S_ISDIR(info.st_mode)) ||
      (fault == Fault::FileSync && S_ISREG(info.st_mode))) return failIo();
  return __real_fsync(fd);
}

int __wrap_close(int fd) {
  const int result = __real_close(fd);
  return fault == Fault::Close ? failIo() : result;
}

int __wrap_rename(const char* from, const char* to) {
  return fault == Fault::Rename ? failIo() : __real_rename(from, to);
}

ssize_t __wrap_read(int fd, void* data, size_t len) {
  return fault == Fault::Readback ? failIo() : __real_read(fd, data, len);
}
}  // extern "C"

int main() {
  char temp[] = "/tmp/keypad-test-XXXXXX";
  if (!::mkdtemp(temp)) return 1;
  int result = 0;
  try {
    checkStore(temp);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  fs::remove_all(temp);
  return result;
}
