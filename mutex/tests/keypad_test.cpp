#include "keypad_state.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string_view>

namespace {
using namespace std::chrono_literals;
using keypad::Action;
using keypad::Keypad;
using keypad::Pin;
using keypad::SaveResult;
using keypad::parsePin;

// Synthetic inputs only. Never include the entered digits in a failure report.
constexpr std::string_view current = "064271";
constexpr std::string_view replacement = "823590";
constexpr Pin initial{'0', '6', '4', '2', '7', '1'};
constexpr Pin updated{'8', '2', '3', '5', '9', '0'};
constexpr int confirm = 10, cancel = 11, change = 12, enroll = 13, erase = 14;
constexpr int finger = 15;

void require(bool condition, int line) {
  if (!condition) {
    std::cerr << "Keypad check failed at source line " << line << '\n';
    std::exit(EXIT_FAILURE);
  }
}
#define CHECK(condition) require((condition), __LINE__)

struct Fixture {
  explicit Fixture(std::optional<Pin> pin = initial) : pad(pin) {}

  Keypad pad;
  Keypad::Clock::time_point now{};
  std::optional<SaveResult> nextWrite;

  Action press(int key) {
    return pad.press(key, now, [this](const Pin& candidate) {
      // Any early, duplicate or unexpected write is a test failure.
      CHECK(nextWrite.has_value() && candidate == updated);
      const auto result = *nextWrite;
      nextWrite.reset();
      return result;
    });
  }

  void type(std::string_view digits) {
    for (char digit : digits) CHECK(press(digit - '0') == Action::None);
  }

  Action submit(std::string_view digits) {
    type(digits);
    return press(confirm);
  }

  void authorize(int mode, Action expected) {
    CHECK(press(mode) == Action::RequestCurrent);
    CHECK(submit(current) == expected);
  }
};

void parsing() {
  CHECK(parsePin(current) == initial);
  CHECK(parsePin("064271\n") == initial);
  CHECK(parsePin("064271\r\n") == initial);
  for (auto text : {"", "06427", "0642710", "06427a", " 64271", "064271 ",
                    "064271\r", "064271\n\n", "064271\r\n\n", "064271\n823590"}) {
    CHECK(!parsePin(text));
  }
  CHECK(!parsePin(std::string_view("064271\0", 7)));
  CHECK(!parsePin(std::string_view("06\0" "271", 6)));
}

void unavailable(Fixture& keys) {
  CHECK(keys.press(confirm) == Action::Unavailable);
  CHECK(keys.submit(current) == Action::Unavailable);
  CHECK(keys.submit(replacement) == Action::Unavailable);
  for (int key : {change, enroll, erase}) {
    CHECK(keys.press(key) == Action::Unavailable);
  }
  CHECK(keys.press(cancel) == Action::Cancelled);
  CHECK(keys.press(finger) == Action::None);
  CHECK(keys.press(confirm) == Action::Unavailable);
}

void invalidLengths() {
  for (std::string_view text : {"", "0", "06", "064", "0642", "06427",
                                "0642710", "0064271", "064271064271"}) {
    Fixture keys;
    CHECK(keys.submit(text) == Action::Invalid);
    CHECK(keys.submit(current) == Action::Accepted);
    for (int mode : {change, enroll, erase}) {
      CHECK(keys.press(mode) == Action::RequestCurrent);
      CHECK(keys.submit(text) == Action::Invalid);
      CHECK(keys.submit(current) == Action::Accepted);
    }
    keys.authorize(change, Action::RequestNew);
    CHECK(keys.submit(text) == Action::Invalid);
    CHECK(keys.submit(current) == Action::Accepted);
    keys.authorize(change, Action::RequestNew);
    CHECK(keys.submit(replacement) == Action::RepeatNew);
    CHECK(keys.submit(text) == Action::Invalid);
    CHECK(keys.submit(current) == Action::Accepted);
  }
}

void navigation() {
  Fixture keys;
  CHECK(keys.submit(replacement) == Action::Rejected);
  CHECK(keys.submit(current) == Action::Accepted);
  CHECK(keys.press(confirm) == Action::Invalid);
  for (int mode : {change, enroll, erase}) {
    keys.type(current);
    CHECK(keys.press(mode) == Action::RequestCurrent);
    CHECK(keys.press(confirm) == Action::Invalid);
    CHECK(keys.press(mode) == Action::RequestCurrent);
    CHECK(keys.submit(replacement) == Action::ManagementRejected);
    CHECK(keys.submit(current) == Action::Accepted);
    CHECK(keys.press(mode) == Action::RequestCurrent);
    keys.type(current.substr(0, 3));
    CHECK(keys.press(cancel) == Action::Cancelled);
    CHECK(keys.submit(current.substr(3)) == Action::Invalid);
    keys.type(current);
    CHECK(keys.press(finger) == Action::None);
    CHECK(keys.press(confirm) == Action::Invalid);
  }
  CHECK(keys.press(erase) == Action::RequestCurrent);
  keys.type(current);
  CHECK(keys.press(enroll) == Action::RequestCurrent);
  CHECK(keys.press(confirm) == Action::Invalid);
  keys.type(current);
  CHECK(keys.press(-1) == Action::Invalid);
  CHECK(keys.press(confirm) == Action::Invalid);
  keys.authorize(enroll, Action::Enroll);
  CHECK(keys.press(confirm) == Action::Invalid);
  CHECK(keys.submit(current) == Action::Accepted);
}

void changes() {
  // At both new-PIN prompts, an interruption must discard the partial
  // entry and previously verified credentials, even when reselecting Change.
  for (bool repeat : {false, true}) {
    for (int key : {cancel, finger, change, enroll, erase}) {
      Fixture keys;
      keys.authorize(change, Action::RequestNew);
      if (repeat) CHECK(keys.submit(replacement) == Action::RepeatNew);
      keys.type(current.substr(0, 3));
      const auto action = keys.press(key);
      if (key == cancel) CHECK(action == Action::Cancelled);
      else if (key == finger) CHECK(action == Action::None);
      else CHECK(action == Action::RequestCurrent);
      CHECK(keys.submit(current.substr(3)) == Action::Invalid);
      CHECK(keys.submit(current) == Action::Accepted);
    }
  }

  Fixture mismatch;
  mismatch.authorize(change, Action::RequestNew);
  CHECK(mismatch.submit(replacement) == Action::RepeatNew);
  CHECK(mismatch.submit(current) == Action::Mismatch);
  CHECK(mismatch.submit(current) == Action::Accepted);

  Fixture interrupted;
  interrupted.authorize(change, Action::RequestNew);
  CHECK(interrupted.submit(replacement) == Action::RepeatNew);
  interrupted.type(replacement);
  CHECK(interrupted.press(cancel) == Action::Cancelled);
  CHECK(interrupted.press(confirm) == Action::Invalid);
  CHECK(interrupted.submit(current) == Action::Accepted);

  for (auto result : {SaveResult::Saved, SaveResult::Unchanged,
                      SaveResult::Uncertain}) {
    Fixture keys;
    keys.authorize(change, Action::RequestNew);
    CHECK(keys.submit(replacement) == Action::RepeatNew);
    keys.type(replacement);
    keys.nextWrite = result;
    const auto action = keys.press(confirm);
    CHECK(!keys.nextWrite);
    if (result == SaveResult::Uncertain) {
      CHECK(action == Action::Unavailable);
      unavailable(keys);
    } else {
      const bool saved = result == SaveResult::Saved;
      CHECK(action == (saved ? Action::Changed : Action::SaveFailed));
      CHECK(keys.submit(saved ? current : replacement) == Action::Rejected);
      CHECK(keys.submit(saved ? replacement : current) == Action::Accepted);
    }
  }
}

void idleExpiry() {
  Fixture keys;
  keys.type(current);
  keys.now += 30s;
  CHECK(keys.press(confirm) == Action::Invalid);

  keys.authorize(change, Action::RequestNew);
  keys.now += 30s;
  CHECK(keys.pad.expire(keys.now));
  CHECK(keys.submit(replacement) == Action::Rejected);

  keys.authorize(change, Action::RequestNew);
  keys.now += 29s;
  CHECK(keys.submit(replacement) == Action::RepeatNew);
  keys.now += 29s;
  CHECK(!keys.pad.expire(keys.now));
  keys.now += 1s;
  CHECK(keys.submit(replacement) == Action::Rejected);
  CHECK(keys.submit(current) == Action::Accepted);
}

void eraseConfirmation() {
  Fixture notWarned;
  notWarned.authorize(erase, Action::ConfirmErase);
  CHECK(notWarned.press(erase) == Action::Cancelled);
  notWarned.pad.warningFinished(true, notWarned.now);
  CHECK(notWarned.press(erase) == Action::RequestCurrent);

  Fixture timely;
  timely.authorize(erase, Action::ConfirmErase);
  timely.now += 3s;  // Playback time must not shorten the user's window.
  timely.pad.warningFinished(true, timely.now);
  timely.now += 9999ms;
  CHECK(!timely.pad.expire(timely.now));
  CHECK(timely.press(erase) == Action::EraseAll);
  CHECK(timely.press(erase) == Action::RequestCurrent);
  CHECK(timely.press(erase) == Action::RequestCurrent);
  CHECK(timely.press(confirm) == Action::Invalid);

  Fixture silent;
  silent.authorize(erase, Action::ConfirmErase);
  silent.pad.warningFinished(false, silent.now);
  CHECK(silent.press(erase) == Action::RequestCurrent);

  Fixture stalled;
  stalled.authorize(erase, Action::ConfirmErase);
  stalled.now += 10s;
  stalled.pad.warningFinished(true, stalled.now);
  CHECK(stalled.press(erase) == Action::RequestCurrent);

  Fixture timer;
  timer.authorize(erase, Action::ConfirmErase);
  timer.now += 2s;
  timer.pad.warningFinished(true, timer.now);
  timer.now += 10s;
  CHECK(timer.pad.expire(timer.now));
  CHECK(!timer.pad.expire(timer.now));
  CHECK(timer.press(erase) == Action::RequestCurrent);

  for (auto delay : {10s, 11s}) {
    Fixture late;
    late.authorize(erase, Action::ConfirmErase);
    late.now += delay;
    CHECK(late.press(erase) == Action::RequestCurrent);
    CHECK(!late.pad.expire(late.now));
    CHECK(late.press(erase) == Action::RequestCurrent);
  }

  for (int key = 0; key <= finger; ++key) {
    if (key == erase) continue;
    Fixture interrupted;
    interrupted.authorize(erase, Action::ConfirmErase);
    interrupted.pad.warningFinished(true, interrupted.now);
    const auto action = interrupted.press(key);
    CHECK(action == (key == finger ? Action::None : Action::Cancelled));
    CHECK(interrupted.press(erase) == Action::RequestCurrent);
    CHECK(interrupted.press(confirm) == Action::Invalid);
  }
}
}  // namespace

int main() {
  parsing();
  Fixture missing(std::nullopt);
  unavailable(missing);
  invalidLengths();
  navigation();
  changes();
  idleExpiry();
  eraseConfirmation();
  return EXIT_SUCCESS;
}
