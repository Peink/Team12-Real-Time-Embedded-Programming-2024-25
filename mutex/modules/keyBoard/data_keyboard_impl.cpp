#include "data_keyboard_impl.hpp"

#include <gpiod.h>
#include <unistd.h>

#include <array>
#include <iostream>
#include <optional>
#include <utility>

namespace {
using keypad::Action;
using keypad::Keypad;
using keypad::Matrix;
using team12::timing::Stage;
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

// Called with mutex_ held. Invalid scan notifications have no event ID.
void dataKeyBoardImpl::clearInputs() {
  if (timing_) {
    for (const auto& input : keys_)
      if (input.id) timing_->mark(Stage::Discard, input.id);
  }
  keys_.clear();
}

void dataKeyBoardImpl::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    interrupted_ = true;
    clearInputs();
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
  const auto chipName = team12::runtime::gpioChipName();
  if (chipName.empty()) {
    std::cerr << "Invalid TEAM12_GPIO_CHIP. Expected gpiochipN or /dev/gpiochipN.\n";
    return;
  }
  chip_ = gpiod_chip_open_by_name(chipName.c_str());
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
  clearInputs();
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

void dataKeyBoardImpl::notify(int type, void* param, team12::timing::EventId id) {
  lcy::mutex_event_with_param event;
  event.event_type = type;
  event.param = param;
  event.eventId = id;
  eventLoop(event);  // Synchronous, including the warning acknowledgement.
}

void dataKeyBoardImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  if (event.event_type != KEY_PRESS_EVENT) return;
  if (!event.param) {
    pad_.reset();
    cancelAccess();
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

  // Digit entry is not a verification result. Management, cancellation and
  // invalid input revoke any first factor or in-flight fingerprint request.
  if (key != 15 && action != Action::Accepted && action != Action::Rejected)
    cancelAccess();
  switch (action) {
    case Action::None: break;
    case Action::Accepted:
      if (!authorizationCurrent()) {
        cancelAccess();
        playVideo("3.wav");
        break;
      }
      playVideo("1.wav");
      reportUnlock(lcy::UnlockResult::PinAccepted);
      break;
    case Action::Rejected:
      playVideo("2.wav");
      reportUnlock(lcy::UnlockResult::PinRejected);
      break;
    case Action::ManagementRejected: playVideo("2.wav"); break;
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
  std::optional<Keypad::Clock::time_point> idleSince;
  team12::timing::EventId sequence = 0;
  while (running_) {
    const auto started = Keypad::Clock::now();
    int row = Matrix::idle, column = Matrix::idle;
    const bool valid = scanAxis(chip_, Matrix::rows, Matrix::columns, row) &&
                       scanAxis(chip_, Matrix::columns, Matrix::rows, column);
    const auto sampled = timing_ ? Keypad::Clock::now() : Keypad::Clock::time_point{};
    if (timing_)
      timing_->record(valid ? Stage::Scan : Stage::ScanError, 0, started, sampled);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!running_) return;
      touching_ = !valid || row != Matrix::idle || column != Matrix::idle;
      if (timing_) {
        // First observed fully idle scan, not the unobserved physical release.
        if (touching_ || exclusive_) idleSince.reset();
        else if (!idleSince) idleSince = sampled;
      }
      if (exclusive_) {
        if (touching_) interrupted_ = true;
      } else {
        // A scan that straddled the end of a warning must not silently
        // discard a touch or turn it into a new confirmation.
        int key = valid && !(started <= barrier_ && touching_)
                      ? matrix_.sample(row, column) : Matrix::invalid;
        if (key != Matrix::idle) {
          if (key == Matrix::invalid || keys_.size() >= 8) {
            // Invalidate a pending second factor immediately, even while
            // the dispatcher is still finishing an earlier key event.
            cancelAccess();
            if (pressure_ && key != Matrix::invalid && keys_.size() >= 8)
              pressure_->observe(Keypad::Clock::now(), {}, true);
            if (timing_ && valid)
              timing_->mark(keys_.size() >= 8 ? Stage::Overflow : Stage::ScanError, 0);
            ++faults_;
            clearInputs();
            matrix_.requireRelease();
            key = Matrix::invalid;
          }
          const auto released = Keypad::Clock::now();
          const auto id = timing_ && key != Matrix::invalid ? ++sequence : 0u;
          keys_.push_back({key, released, id});
          if (id) {
            timing_->record(Stage::Debounce, id, idleSince.value_or(released),
                            released, keys_.size());
            idleSince.reset();
          }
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
    if (pressure_ && !keys_.empty() && keys_.front().key != Matrix::invalid)
      pressure_->observe(now, now - keys_.front().released, false);
    if (pad_.expire(now)) {
      clearInputs();
      matrix_.requireRelease();
      lock.unlock();
      cancelAccess();
      playVideo("3.wav");
      continue;
    }
    if (keys_.empty()) continue;
    auto input = keys_.front();
    keys_.pop_front();
    if (timing_ && input.id)
      timing_->record(Stage::Queue, input.id, input.released, now, keys_.size());
    released_ = input.released;
    dispatchFaults_ = faults_;
    if (input.key == Matrix::invalid || now - input.released > 100ms) {
      if (timing_ && input.id) timing_->mark(Stage::Discard, input.id);
      pad_.reset();
      clearInputs();
      matrix_.requireRelease();
      lock.unlock();
      cancelAccess();
      std::cerr << "Keyboard scan invalid or delayed. Input cancelled.\n";
      playVideo("9.wav");
      continue;
    }
    lock.unlock();
    // This thread owns both the payload and the synchronous callback chain.
    const auto start = timing_ ? Keypad::Clock::now() : Keypad::Clock::time_point{};
    notify(KEY_PRESS_EVENT, &input.key, input.id);
    if (timing_)
      timing_->record(Stage::Callback, input.id, start, Keypad::Clock::now());
  }
}
