#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>

#include "serialTermios.hpp"

namespace fingerprint {

enum class Outcome { Success, Failed, Uncertain };

// The worker is the sole owner of this session. The sensor has no request IDs,
// so an ambiguous reply permanently ends the session instead of being retried.
class Sensor {
 public:
  Sensor(SerialTermios& port, const std::string& counter,
         std::chrono::milliseconds timeout, std::function<void()> prompt);

  bool start();
  bool online() const { return online_; }
  Outcome verifyFinger();
  Outcome enroll();
  Outcome eraseAll();

 private:
  using Byte = std::uint8_t;

  Byte command(std::initializer_list<Byte> payload, std::size_t resultSize = 0);
  void waitForFinger();
  Outcome commitCounter(Byte status, Byte number);

  SerialTermios& port_;
  const std::string counter_;
  const std::chrono::milliseconds timeout_;
  std::function<void()> prompt_;
  bool online_ = false;
  std::uint16_t matchedPage_ = 0;
};

}  // namespace fingerprint
