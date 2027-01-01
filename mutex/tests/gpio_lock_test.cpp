#include "gpio_lock.hpp"

#include "fake_gpio/lock_fixture.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace fake_gpio;
using team12::access::availableLine;
using team12::access::makeGpio;

void check(bool ok, int line) {
  if (!ok) throw std::runtime_error("Lock GPIO test failed on line " + std::to_string(line));
}
#define CHECK(expr) check((expr), __LINE__)

void rejected(unsigned line) {
  try {
    auto output = makeGpio(line, true);
  } catch (const std::invalid_argument&) {
    return;
  } catch (const std::runtime_error&) {
    return;
  }
  throw std::runtime_error("Unexpected GPIO request success");
}

void configuration() {
  environment("TEAM12_GPIO_CHIP", "unknown");
  rejected(25);
  environment("TEAM12_GPIO_CHIP", "/dev/gpiochip4");
  for (unsigned line : {0u, 1u, 2u, 6u, 11u, 16u, 17u, 18u, 22u, 23u, 24u, 26u,
                        27u, 28u, std::numeric_limits<unsigned>::max()}) {
    CHECK(!availableLine(line));
    rejected(line);
  }
  expectCalls({});
  CHECK(availableLine(25));
}

void startupFailures() {
  failOn(Failure::Open);
  rejected(25);
  expectCalls({Call::Open});
  failOn(Failure::Lookup);
  rejected(25);
  expectCalls({Call::Open, Call::Lookup, Call::Close});
  failOn(Failure::Request);
  rejected(25);
  expectCalls({Call::Open, Call::Lookup, Call::RequestLow, Call::Close});
  failOn(Failure::None);
}

void exercise(bool high) {
  const auto safe = high ? Call::Low : Call::High;
  const auto release = high ? Call::High : Call::Low;
  auto output = makeGpio(25, high);
  expectCalls({Call::Open, Call::Lookup, high ? Call::RequestLow : Call::RequestHigh});
  CHECK(output->setReleased(true));
  CHECK(output->setReleased(false));
  expectCalls({release, safe});

  failWrites(1);
  CHECK(!output->setReleased(true));
  expectCalls({release, safe});
  failWrites(2);
  CHECK(!output->setReleased(false));
  expectCalls({safe, safe});
  CHECK(output->setReleased(false));
  expectCalls({safe});

  CHECK(output->setReleased(true));
  output.reset();
  expectCalls({release, safe, Call::Release, Call::Close});
}
}  // namespace

int main() {
  try {
    configuration();
    startupFailures();
    exercise(true);
    exercise(false);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
