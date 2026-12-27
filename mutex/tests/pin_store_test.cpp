#include "pin_store.hpp"

#include <fcntl.h>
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
  DirectorySync, ReadbackClose
};
// The linker, not the compiler, redirects calls to the wrappers below.
// Always reload their single-threaded state after invoking the store.
volatile Fault fault = Fault::None;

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

  // Privileged processes may still read mode 0000. Also exercise a load
  // failure unconditionally, independent of the test runner's privileges.
  require(::chmod(path.c_str(), 0000) == 0, "Permission test setup failed");
  if (::access(path.c_str(), R_OK) != 0)
    require(!store.load(), "Unreadable file accepted");
  require(::chmod(path.c_str(), 0600) == 0, "Permission restore failed");
  fault = Fault::ReadbackClose;
  require(!store.load() && fault == Fault::None, "Failed load accepted");

  Pin invalid = first;
  invalid[4] = '\0';
  require(store.save(invalid) == SaveResult::Unchanged && store.load() == first,
          "Invalid PIN replaced the old file");

  const auto trySave = [&](Fault inject, SaveResult expected, const Pin& onDisk,
                           const char* operation) {
    fault = inject;
    const auto result = store.save(next);
    require(fault == Fault::None, operation);
    require(result == expected, "Wrong result for injected I/O fault");
    require(store.load() == onDisk, "Unexpected PIN after injected I/O fault");
    for (const auto& entry : fs::directory_iterator(dir)) {
      require(entry.path() == path, "Temporary file leaked");
    }
  };

  trySave(Fault::ShortThenError, SaveResult::Unchanged, first, "Missed write error");
  trySave(Fault::FileSync, SaveResult::Unchanged, first, "Missed file sync");
  trySave(Fault::Close, SaveResult::Unchanged, first, "Missed file close");
  trySave(Fault::Rename, SaveResult::Unchanged, first, "Missed rename");
  trySave(Fault::ShortWrite, SaveResult::Saved, next, "Missed short write");
  require(store.save(first) == SaveResult::Saved, "Test reset failed");
  trySave(Fault::DirectorySync, SaveResult::Uncertain, next, "Missed directory sync");
  require(store.save(first) == SaveResult::Saved, "Test reset failed");
  trySave(Fault::ReadbackClose, SaveResult::Uncertain, next, "Missed readback close");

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
  // Fortified builds may use a checked variant of read(). Inject failure at
  // the end of load() instead, on the read-only regular file, never the
  // read/write temporary file or the directory used during replacement.
  bool fail = fault == Fault::Close;
  if (fault == Fault::ReadbackClose) {
    const int flags = ::fcntl(fd, F_GETFL);
    struct stat info {};
    fail = flags >= 0 && (flags & O_ACCMODE) == O_RDONLY &&
           ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
  }
  const int result = __real_close(fd);
  return fail ? failIo() : result;
}

int __wrap_rename(const char* from, const char* to) {
  return fault == Fault::Rename ? failIo() : __real_rename(from, to);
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
