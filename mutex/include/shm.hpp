#pragma once

#include <semaphore.h>
#include <cstddef>

// Optional, fixed-size single-slot mailbox. No camera code depends on it.
class Shm {
 public:
  Shm() = default;
  explicit Shm(std::size_t size);
  ~Shm();
  Shm(const Shm&) = delete;
  Shm& operator=(const Shm&) = delete;

  bool onInit(int size);
  bool write(const char* data, int len);
  bool read(char* data, int len);

 private:
  void reset();
  std::size_t size_ = 0;
  char* memory_ = nullptr;
  sem_t* writable_ = SEM_FAILED;
  sem_t* readable_ = SEM_FAILED;
  bool owner_ = false;
};
