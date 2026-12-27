#include "shm.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstring>

namespace {
constexpr char kName[] = "/shared_memory";
constexpr char kWrite[] = "/shared_write_sem";
constexpr char kRead[] = "/shared_read_sem";
}  // namespace

Shm::Shm(std::size_t size) {
  if (size <= INT_MAX) onInit(static_cast<int>(size));
}

Shm::~Shm() { reset(); }

void Shm::reset() {
  if (memory_) munmap(memory_, size_);
  if (writable_ != SEM_FAILED) sem_close(writable_);
  if (readable_ != SEM_FAILED) sem_close(readable_);
  if (owner_) {
    if (writable_ != SEM_FAILED) sem_unlink(kWrite);
    if (readable_ != SEM_FAILED) sem_unlink(kRead);
    shm_unlink(kName);
  }
  writable_ = readable_ = SEM_FAILED;
  memory_ = nullptr;
  size_ = 0;
  owner_ = false;
}

bool Shm::onInit(int size) {
  if (size <= 0 || memory_) return false;
  int fd = shm_open(kName, O_CREAT | O_EXCL | O_RDWR, 0600);
  owner_ = fd >= 0;
  if (!owner_ && errno == EEXIST) fd = shm_open(kName, O_RDWR, 0);
  if (fd < 0) return false;
  struct stat status{};
  const bool valid = owner_ ? ftruncate(fd, size) == 0
                            : fstat(fd, &status) == 0 && status.st_size == size;
  void* mapping = valid ? mmap(nullptr, size, PROT_READ | PROT_WRITE,
                               MAP_SHARED, fd, 0) : MAP_FAILED;
  close(fd);
  if (mapping == MAP_FAILED) {
    reset();
    return false;
  }
  memory_ = static_cast<char*>(mapping);
  size_ = static_cast<std::size_t>(size);
  const int flags = owner_ ? O_CREAT | O_EXCL : 0;
  writable_ = sem_open(kWrite, flags, 0600, 1);
  readable_ = sem_open(kRead, flags, 0600, 0);
  if (writable_ == SEM_FAILED || readable_ == SEM_FAILED) {
    reset();
    return false;
  }
  return true;
}

bool Shm::write(const char* data, int len) {
  if (!memory_ || !data || len <= 0 || static_cast<std::size_t>(len) > size_ ||
      sem_trywait(writable_) != 0) return false;
  std::memcpy(memory_, data, len);
  std::memset(memory_ + len, 0, size_ - len);
  return sem_post(readable_) == 0;
}

bool Shm::read(char* data, int len) {
  if (!memory_ || !data || len <= 0 || static_cast<std::size_t>(len) > size_ ||
      sem_trywait(readable_) != 0) return false;
  std::memcpy(data, memory_, len);
  return sem_post(writable_) == 0;
}
