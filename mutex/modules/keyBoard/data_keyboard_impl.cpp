#include "data_keyboard_impl.hpp"

#include <gpiod.h>
#include <unistd.h>

#include <array>
#include <iostream>
#include <utility>

namespace {
using keypad::Action;
using keypad::Keypad;
using keypad::Matrix;
using Lines = std::array<unsigned, 4>;

// Only release lines that were successfully requested, even on partial setup.
struct ScanLines {
  std::array<gpiod_line*, 4> owned{};
  std::size_t count = 0;
  gpiod_line_bulk driven{};
  bool outputsRequested = false;

  ~ScanLines() {
    if (outputsRequested) gpiod_line_release_bulk(&driven);
    while (count) gpiod_line_release(owned[--count]);
  }

  bool pulse(gpiod_chip* chip, const Lines& inputs, const Lines& outputs) {
    for (unsigned pin : inputs) {
      auto* line = gpiod_chip_get_line(chip, pin);
      if (!line || gpiod_line_request_rising_edge_events(line, "keypad") < 0)
        return false;
      owned[count++] = line;
    }
    // Drive the entire axis together, including when several keys are down.
    // A low phase creates a fresh rising edge for every scan of a held key.
    gpiod_line_bulk_init(&driven);
    for (unsigned pin : outputs) {
      auto* line = gpiod_chip_get_line(chip, pin);
      if (!line) return false;
      gpiod_line_bulk_add(&driven, line);
    }
    constexpr int low[] = {0, 0, 0, 0};
    constexpr int high[] = {1, 1, 1, 1};
    if (gpiod_line_request_bulk_output(&driven, "keypad", low) < 0) return false;
    outputsRequested = true;
    usleep(1000);
    return gpiod_line_set_value_bulk(&driven, high) == 0;
  }
};

bool scanAxis(gpiod_chip* chip, const Lines& inputs, const Lines& outputs,
              int& index) {
  ScanLines lines;
  if (!lines.pulse(chip, inputs, outputs)) return false;
  usleep(1000);

  const timespec timeout{0, 1000000};
  index = Matrix::idle;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    auto* line = lines.owned[i];
    const int status = gpiod_line_event_wait(line, &timeout);
    if (status < 0) return false;
    if (status == 0) continue;
    gpiod_line_event edge{};
    if (gpiod_line_event_read(line, &edge) < 0) return false;
    if (edge.event_type == GPIOD_LINE_EVENT_RISING_EDGE) {
      index = index == Matrix::idle ? static_cast<int>(i) : Matrix::invalid;
    }
  }
  return true;
}
}  // namespace

dataKeyBoardImpl::dataKeyBoardImpl(std::string path)
    : file_(std::move(path)), pad_(file_.load()) {}

dataKeyBoardImpl::~dataKeyBoardImpl() {
  running_ = false;
  if (scanner_.joinable()) scanner_.join();
  if (chip_) gpiod_chip_close(chip_);
}

void dataKeyBoardImpl::onInit() {
  if (chip_) return;
  chip_ = gpiod_chip_open_by_name("gpiochip0");
  if (!chip_) {
    std::cerr << "Keyboard GPIO unavailable. Scanner not started.\n";
    return;
  }
  running_ = true;
  scanner_ = std::thread(&dataKeyBoardImpl::scan, this);
}

void dataKeyBoardImpl::notify(int type, void* param) {
  lcy::mutex_event_with_param event;
  event.event_type = type;
  event.param = param;
  eventLoop(event);  // Synchronous, including the warning acknowledgement.
}

void dataKeyBoardImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  if (event.event_type != KEY_PRESS_EVENT) return;
  if (!event.param) {
    pad_.reset();
    return;
  }
  const int key = *static_cast<const int*>(event.param);
  const auto action = pad_.press(key, Keypad::Clock::now(),
      [this](const keypad::Pin& pin) { return file_.save(pin); });

  switch (action) {
    case Action::None: break;
    case Action::Accepted: playVideo("1.wav"); break;
    case Action::Rejected: playVideo("2.wav"); break;
    case Action::Cancelled: playVideo("3.wav"); break;
    case Action::RequestCurrent: playVideo("4.wav"); break;
    case Action::RequestNew: playVideo("5.wav"); break;
    case Action::RepeatNew: playVideo("6.wav"); break;
    case Action::Changed: playVideo("7.wav"); break;
    case Action::Mismatch: playVideo("8.wav"); break;
    case Action::Invalid: playVideo("9.wav"); break;
    case Action::SaveFailed:
      std::cerr << "PIN was not changed. Check local storage.\n";
      playVideo("9.wav");
      break;
    case Action::Unavailable:
      std::cerr << "PIN operations disabled. Check provisioning and restart.\n";
      playVideo("9.wav");
      break;
    case Action::Enroll:
      notify(ADD_FINGER_EVENT);
      break;
    case Action::ConfirmErase: {
      std::cerr << "WARNING: Erase ALL fingerprints? Press delete again within "
                   "10 seconds after three short beeps. Any other key cancels.\n";
      event.keyFeedbackHandled = true;
      bool warned = false;
      notify(ERASE_WARNING_EVENT, &warned);
      matrix_.requireRelease();
      pad_.warningFinished(warned, Keypad::Clock::now());
      if (!warned) {
        std::cerr << "Erase cancelled. Warning unavailable.\n";
        playVideo("3.wav");
      }
      break;
    }
    case Action::EraseAll:
      notify(DELETE_FINGER_EVENT);
      break;
  }
}

void dataKeyBoardImpl::scan() {
  while (running_) {
    int row, column;
    if (!scanAxis(chip_, Matrix::rows, Matrix::columns, row) ||
        !scanAxis(chip_, Matrix::columns, Matrix::rows, column)) {
      pad_.reset();
      matrix_.requireRelease();
      std::cerr << "Keyboard GPIO scan failed. Input cancelled.\n";
      usleep(100000);
      continue;
    }
    if (pad_.expire(Keypad::Clock::now())) {
      matrix_.requireRelease();
      playVideo("3.wav");
    }
    int key = matrix_.sample(row, column);
    if (key == Matrix::invalid) {
      pad_.reset();
      playVideo("9.wav");
    } else if (key != Matrix::idle) {
      notify(KEY_PRESS_EVENT, &key);
    }
    usleep(1000);
  }
}
