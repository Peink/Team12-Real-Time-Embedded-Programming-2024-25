#include "access_controller.hpp"
#include "fake_gpio/lock_fixture.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
using namespace fake_gpio;
using namespace std::chrono_literals;
using team12::access::Clock;
using team12::access::Controller;
using Result = lcy::UnlockResult;

void require(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}

void authenticate(Controller& lock) {
  lock.verified(Result::PinAccepted);
  lock.beginFingerprint();
  lock.verified(Result::FingerAccepted);
}

void exercise(bool high, bool injectFailure) {
  environment("TEAM12_LOCK_ACTIVE", high ? "high" : "low");
  const auto safe = high ? Call::Low : Call::High;
  const auto release = high ? Call::High : Call::Low;
  failWrites(injectFailure ? 1 : 0);
  auto lock = Controller::fromEnvironment();
  require(lock != nullptr, "Missing GPIO controller");
  expectCalls({Call::Open, Call::Lookup, high ? Call::RequestLow : Call::RequestHigh});

  // A rejected fingerprint consumes the pending PIN.
  lock->verified(Result::PinAccepted);
  lock->beginFingerprint();
  lock->verified(Result::FingerRejected);
  lock->beginFingerprint();
  lock->verified(Result::FingerAccepted);
  require(!waitCalls(1, 40ms), "Released after invalid authorization");

  const auto start = Clock::now();
  authenticate(*lock);
  require(waitCalls(1, 1s), "No GPIO command after authorization");
  if (injectFailure) {
    // Driver fallback and worker restoration must both request inactive.
    require(waitCalls(3, 1s) && lock->faulted(), "Release error did not latch");
    expectCalls({release, safe, safe});
    authenticate(*lock);
    require(!waitCalls(1, 40ms), "Accepted a grant after output failure");
  } else {
    require(waitCalls(2, 1s), "Missing automatic relock");
    require(Clock::now() - start >= 200ms, "Premature relock");
    require(!lock->faulted(), "Unexpected GPIO fault");
    expectCalls({release, safe});
  }
  lock->stop();
  expectCalls({safe, Call::Release, Call::Close});
}
}  // namespace

int main() {
  try {
    environment("TEAM12_ACCESS_CSV", "");
    environment("TEAM12_GPIO_CHIP", "/dev/gpiochip4");
    environment("TEAM12_LOCK_MODE", "gpio");
    environment("TEAM12_LOCK_POLICY", "both");
    environment("TEAM12_LOCK_LINE", "25");
    environment("TEAM12_LOCK_HOLD_MS", "200");
    for (bool high : {false, true}) {
      exercise(high, false);
      exercise(high, true);
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
