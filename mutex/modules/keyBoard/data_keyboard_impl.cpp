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

  // Outputs have already settled. Share a single deadline across all four
  // event descriptors and still poll every line to detect chords.
  const auto deadline = Keypad::Clock::now() + std::chrono::milliseconds(1);
  index = Matrix::idle;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    auto* line = lines.owned[i];
    const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(
        deadline - Keypad::Clock::now()).count();
    const timespec timeout{0, remaining > 0 ? static_cast<long>(remaining) : 0L};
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

dataKeyBoardImpl::~dataKeyBoardImpl() { stop(); }

void dataKeyBoardImpl::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    interrupted_ = true;
    keys_.clear();
    running_ = false;
  }
  ready_.notify_all();
  if (scanner_.joinable()) scanner_.join();
  if (dispatcher_.joinable()) dispatcher_.join();
  if (chip_) gpiod_chip_close(chip_);
  chip_ = nullptr;
  pad_.reset();
  matrix_.requireRelease();
}

void dataKeyBoardImpl::onInit() {
  if (chip_) return;
  chip_ = gpiod_chip_open_by_name("gpiochip0");
  if (!chip_) {
    std::cerr << "Keyboard GPIO unavailable. Scanner not started.\n";
    return;
  }
  running_ = true;
  dispatcher_ = std::thread(&dataKeyBoardImpl::dispatch, this);
  scanner_ = std::thread(&dataKeyBoardImpl::scan, this);
}

// The only state-machine consumer owns the duration of this operation.
// A key held through a warning must never turn into its confirmation.
void dataKeyBoardImpl::beginExclusive() {
  std::lock_guard<std::mutex> lock(mutex_);
  exclusive_ = true;
  interrupted_ = touching_ || !keys_.empty();
  keys_.clear();
}

bool dataKeyBoardImpl::endExclusive() {
  std::lock_guard<std::mutex> lock(mutex_);
  exclusive_ = false;
  barrier_ = Keypad::Clock::now();
  matrix_.requireRelease();
  return !interrupted_;
}

bool dataKeyBoardImpl::authorizationCurrent() {
  std::lock_guard<std::mutex> lock(mutex_);
  // The synchronous adapter can also be used without a physical scanner.
  if (!chip_) return true;
  return running_ && faults_ == dispatchFaults_ &&
         Keypad::Clock::now() - released_ <= std::chrono::milliseconds(100);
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
      [this](const keypad::Pin& pin) {
        if (!authorizationCurrent()) return keypad::SaveResult::Unchanged;
        beginExclusive();
        const auto result = file_.save(pin);
        if (!endExclusive()) std::cerr << "Input ignored while saving PIN. Retry.\n";
        return result;
      });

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
      if (authorizationCurrent()) notify(ADD_FINGER_EVENT);
      else playVideo("3.wav");
      break;
    case Action::ConfirmErase: {
      std::cerr << "WARNING: Erase ALL fingerprints? Press delete again within "
                   "10 seconds after three short beeps. Any other key cancels.\n";
      event.keyFeedbackHandled = true;
      bool warned = false;
      beginExclusive();
      notify(ERASE_WARNING_EVENT, &warned);
      warned = endExclusive() && warned;
      pad_.warningFinished(warned, Keypad::Clock::now());
      if (!warned) {
        std::cerr << "Erase cancelled. Warning interrupted or input detected.\n";
        playVideo("3.wav");
      }
      break;
    }
    case Action::EraseAll:
      if (authorizationCurrent()) notify(DELETE_FINGER_EVENT);
      else playVideo("3.wav");
      break;
  }
}

void dataKeyBoardImpl::scan() {
  using namespace std::chrono_literals;
  while (running_) {
    const auto started = Keypad::Clock::now();
    int row = Matrix::idle, column = Matrix::idle;
    const bool valid = scanAxis(chip_, Matrix::rows, Matrix::columns, row) &&
                       scanAxis(chip_, Matrix::columns, Matrix::rows, column);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_) return;
      touching_ = !valid || row != Matrix::idle || column != Matrix::idle;
      if (exclusive_) {
        if (touching_) interrupted_ = true;
      } else {
        // A scan that straddled the end of a warning must not silently
        // discard a touch or turn it into a new confirmation.
        int key = valid && !(started <= barrier_ && touching_)
                      ? matrix_.sample(row, column) : Matrix::invalid;
        if (key != Matrix::idle) {
          if (key == Matrix::invalid || keys_.size() >= 8) {
            ++faults_;
            keys_.clear();
            matrix_.requireRelease();
            key = Matrix::invalid;
          }
          keys_.push_back({key, Keypad::Clock::now()});
          ready_.notify_one();
        }
      }
    }
    // Keep the debounce interval independent of how many lines were active.
    std::this_thread::sleep_until(started + (valid ? 12ms : 100ms));
  }
}

void dataKeyBoardImpl::dispatch() {
  using namespace std::chrono_literals;
  while (running_) {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait_for(lock, 50ms, [this] { return !running_ || !keys_.empty(); });
    if (!running_) return;
    const auto now = Keypad::Clock::now();
    if (pad_.expire(now)) {
      keys_.clear();
      matrix_.requireRelease();
      lock.unlock();
      playVideo("3.wav");
      continue;
    }
    if (keys_.empty()) continue;
    auto input = keys_.front();
    keys_.pop_front();
    released_ = input.released;
    dispatchFaults_ = faults_;
    if (input.key == Matrix::invalid || now - input.released > 100ms) {
      pad_.reset();
      keys_.clear();
      matrix_.requireRelease();
      lock.unlock();
      std::cerr << "Keyboard scan invalid or delayed. Input cancelled.\n";
      playVideo("9.wav");
      continue;
    }
    lock.unlock();
    // This thread owns both the payload and the synchronous callback chain.
    notify(KEY_PRESS_EVENT, &input.key);
  }
}
