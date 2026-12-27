#pragma once

#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <termios.h>

#include "serialInterface.hpp"

// Only the owner performs serial I/O. Another thread may wake an idle owner
// to submit a request, or interrupt an active transaction during shutdown.
class SerialTermios final : public serialInterface {
 public:
  using Clock = std::chrono::steady_clock;
  SerialTermios(std::string path, speed_t baudrate, std::string name);
  ~SerialTermios() override;
  SerialTermios(const SerialTermios&) = delete;
  SerialTermios& operator=(const SerialTermios&) = delete;

  bool serialOpen() override;
  void serialClose() override;
  void wake() const;
  bool waitForRequest() const;

  ssize_t receiveData(char* buffer, ssize_t max_len) override;
  ssize_t sendData(const char* buffer, ssize_t buffer_len) override;
  bool writeFrame(const std::uint8_t* data, std::size_t size, Clock::time_point deadline);
  ssize_t readSome(std::uint8_t* data, std::size_t size, Clock::time_point deadline);
  bool waitQuiet(std::chrono::milliseconds interval);

 private:
  int waitFor(short events, Clock::time_point deadline) const;
  bool configurePort();

  const std::string path_;
  const speed_t baudrate_;
  int fd_ = -1;
  int wakeFd_ = -1;
};
