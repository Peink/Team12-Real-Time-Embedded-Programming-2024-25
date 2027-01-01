#include "data_keyboard_impl.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Event = lcy::mutex_event_with_param;
std::vector<std::string> audio;
int openCalls = 0;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

struct Finger final : lcy::mutexNode {
  int verified = 0, added = 0, erased = 0;

  void onInit() override {}
  void hasEventCallback(Event& event) override {
    if (event.event_type == KEY_PRESS_EVENT && event.param &&
        *static_cast<int*>(event.param) == 15) ++verified;
    if (event.event_type == ADD_FINGER_EVENT) ++added;
    if (event.event_type == DELETE_FINGER_EVENT) ++erased;
    require(event.event_type != VERIFICATION_FINGER_EVENT,
            "Duplicate fingerprint verification event");
  }
};

struct Echo final : lcy::mutexNode {
  bool available = false;
  int warnings = 0, suppressed = 0;

  void onInit() override {}
  void hasEventCallback(Event& event) override {
    if (event.event_type == ERASE_WARNING_EVENT) {
      auto* response = static_cast<bool*>(event.param);
      require(response && !*response, "Warning must start unacknowledged");
      ++warnings;
      *response = available;
    }
    if (event.event_type == KEY_PRESS_EVENT && event.keyFeedbackHandled)
      ++suppressed;
  }
};

void checkAdapter(const fs::path& dir) {
  const auto path = dir / "test-pin";
  keypad::PinFile store(path.string());
  const keypad::Pin original{'0', '7', '2', '4', '1', '8'};
  const keypad::Pin next{'8', '5', '3', '9', '6', '0'};
  require(store.save(original) == keypad::SaveResult::Saved, "Setup failed");

  auto finger = std::make_shared<Finger>();
  std::vector<lcy::UnlockResult> results;
  auto keyboard = std::make_shared<dataKeyBoardImpl>(path.string());
  keyboard->setAudioSink([](const char* file) { audio.emplace_back(file); });
  keyboard->setUnlockSink([&](lcy::UnlockResult result) { results.push_back(result); });
  auto echo = std::make_shared<Echo>();
  std::vector<std::shared_ptr<lcy::mutexNode>> nodes{finger, keyboard, echo};
  keyboard->setNodeCallbackInterfaceList(&nodes);
  keyboard->onInit();
  require(openCalls == 1 && audio.empty(), "Unexpected GPIO initialization");

  // Dispatch through the production event loop in the loader's node order.
  constexpr int noPayload = -1;
  auto press = [&](int key, const char* prompt = nullptr, bool warning = false) {
    Event event;
    event.event_type = KEY_PRESS_EVENT;
    event.param = key == noPayload ? nullptr : &key;
    const int before = echo->warnings;
    keyboard->eventLoop(event);
    require(echo->warnings == before + warning && event.keyFeedbackHandled == warning &&
                echo->suppressed == echo->warnings,
            "Incorrect warning acknowledgement or duplicate key feedback");
    if (prompt) {
      require(audio.size() == 1 && audio.front() == prompt,
              "Wrong keypad prompt");
    } else {
      require(audio.empty(), "Unexpected keypad prompt");
    }
    audio.clear();
  };
  auto type = [&](const keypad::Pin& pin) {
    for (char digit : pin) press(digit - '0');
  };

  for (int interrupt : {15, noPayload}) {
    for (int i = 0; i < 3; ++i) press(original[i] - '0');
    press(interrupt);
    for (int i = 3; i < 6; ++i) press(original[i] - '0');
    press(10, "9.wav");
  }
  require(finger->verified == 1, "Fingerprint key was lost or repeated");
  press(15);
  require(finger->verified == 2, "Idle fingerprint verification was lost or repeated");
  press(12, "4.wav");
  type(original);
  press(10, "5.wav");
  type(next);
  press(10, "6.wav");
  type(next);
  press(15);
  press(10, "9.wav");
  require(finger->verified == 3 && store.load() == original,
          "Fingerprint verification did not safely interrupt the PIN change");
  press(13, "4.wav");
  type(original);
  press(10);
  press(10, "9.wav");
  require(finger->added == 1, "Enrollment must be one-shot");

  auto requestErase = [&] {
    press(14, "4.wav");
    type(original);
    press(10, echo->available ? nullptr : "3.wav", true);
    require(finger->erased == 0, "Premature erase");
  };
  press(14, "4.wav");
  type(next);
  press(10, "2.wav");
  requestErase();  // Warning unavailable: even a second delete cannot erase.
  press(14, "4.wav");
  press(11, "3.wav");
  echo->available = true;
  for (int interrupt : {11, 3, 10, noPayload}) {
    requestErase();
    press(interrupt, interrupt == noPayload ? nullptr : "3.wav");
    press(14, "4.wav");
    press(11, "3.wav");
  }
  requestErase();
  press(14);
  require(finger->erased == 1, "Confirmed erase was lost or repeated");
  press(14, "4.wav");
  press(10, "9.wav");
  require(finger->erased == 1, "Old erase authorization was reused");

  auto changePin = [&](const char* result) {
    press(12, "4.wav");
    type(original);
    press(10, "5.wav");
    type(next);
    press(10, "6.wav");
    type(next);
    press(10, result);
  };
  // A directory as the destination rejects the write even when run as root.
  fs::rename(path, dir / "original");
  fs::create_directory(path);
  changePin("9.wav");
  fs::remove(path);
  fs::rename(dir / "original", path);
  changePin("7.wav");
  require(store.load() == next, "Success prompt without a persisted change");
  require(results.empty(), "Invalid or management input counted as an unlock");
  type(original);
  press(10, "2.wav");
  type(next);
  press(10, "1.wav");
  require(results == std::vector<lcy::UnlockResult>{
              lcy::UnlockResult::PinRejected, lcy::UnlockResult::PinAccepted},
          "Missing or duplicate PIN results");
}
}  // namespace

extern "C" gpiod_chip* __wrap_gpiod_chip_open_by_name(const char*) {
  ++openCalls;
  return nullptr;
}

int main() {
  char temp[] = "/tmp/keypad-adapter-XXXXXX";
  if (!::mkdtemp(temp)) return EXIT_FAILURE;
  int result = EXIT_SUCCESS;
  try {
    checkAdapter(temp);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = EXIT_FAILURE;
  }
  fs::remove_all(temp);
  return result;
}
