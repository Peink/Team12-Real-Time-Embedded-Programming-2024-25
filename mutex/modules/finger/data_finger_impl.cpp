#include "data_finger_impl.hpp"

#include <iostream>
#include <utility>

#include "fingerlib/finger.hpp"

dataFingerImpl::dataFingerImpl(std::string device, std::string counter,
                               std::chrono::milliseconds timeout)
    : port_(std::move(device), 57600, "fingerprint"),
      counter_(std::move(counter)), timeout_(timeout) {}

dataFingerImpl::~dataFingerImpl() { stop(); }

void dataFingerImpl::onInit() {
  std::lock_guard<std::mutex> lifecycle(lifecycle_);
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::New) return;
  if (!port_.serialOpen()) {
    state_ = State::Offline;
    std::cerr << "Fingerprint serial port unavailable\n";
    return;
  }
  state_ = State::Starting;
  try {
    worker_ = std::thread(&dataFingerImpl::run, this);
  } catch (...) {
    port_.serialClose();
    state_ = State::Offline;
    throw;
  }
}

void dataFingerImpl::stop() {
  std::lock_guard<std::mutex> lifecycle(lifecycle_);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == State::Stopped) return;
    state_ = State::Stopped;
    port_.wake();
  }
  if (worker_.joinable()) worker_.join();
  port_.serialClose();
}

dataFingerImpl::State dataFingerImpl::state() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return state_;
}

const char* dataFingerImpl::feedback(Task task, bool success) {
  if (task == Task::Verify) return success ? "11.wav" : "12.wav";
  if (task == Task::Enroll) return success ? "13.wav" : "14.wav";
  return success ? "15.wav" : "16.wav";
}

void dataFingerImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  Task task;
  switch (event.event_type) {
    case KEY_PRESS_EVENT:
      if (!event.param || *static_cast<const int*>(event.param) != 15) return;
      task = Task::Verify;
      break;
    case ADD_FINGER_EVENT: task = Task::Enroll; break;
    case DELETE_FINGER_EVENT: task = Task::Erase; break;
    default: return;
  }

  // The caller owns the event payload. Consume it synchronously and pass only
  // a value to the worker. Never enqueue a privileged operation for later.
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_ == State::Stopped || state_ == State::New) return;
    if (state_ == State::Ready) {
      if (task == Task::Verify) beginFingerprint();
      else cancelAccess();
      task_ = task;
      state_ = State::Busy;
      port_.wake();
      return;
    }
  }
  cancelAccess();
  playVideo(feedback(task, false));
}

void dataFingerImpl::run() {
  using fingerprint::Outcome;
  fingerprint::Sensor sensor(port_, counter_, timeout_, [this] {
    if (state() != State::Stopped) playVideo("10.wav");
  });
  sensor.start();
  std::unique_lock<std::mutex> lock(mutex_);
  while (state_ != State::Stopped && sensor.online()) {
    state_ = State::Ready;
    lock.unlock();
    const bool requested = port_.waitForRequest();
    lock.lock();
    if (state_ == State::Stopped) return;
    if (!requested || state_ != State::Busy) {
      // A disconnect may coincide with request admission. Reject it once.
      if (state_ == State::Busy) {
        const auto task = task_;
        lock.unlock();
        cancelAccess();
        playVideo(feedback(task, false));
        lock.lock();
      }
      break;
    }
    const auto task = task_;
    lock.unlock();

    Outcome result = Outcome::Failed;
    switch (task) {
      case Task::Verify: result = sensor.verifyFinger(); break;
      case Task::Enroll: result = sensor.enroll(); break;
      case Task::Erase: result = sensor.eraseAll(); break;
    }
    if (result == Outcome::Uncertain) {
      std::cerr << "Fingerprint database state uncertain. Check sensor and counter before restart.\n";
    }
    if (state() != State::Stopped) {
      playVideo(result == Outcome::Uncertain ? "9.wav"
                                            : feedback(task, result == Outcome::Success));
      if (task == Task::Verify) {
        if (result == Outcome::Success) reportUnlock(lcy::UnlockResult::FingerAccepted);
        else if (result == Outcome::NoMatch) reportUnlock(lcy::UnlockResult::FingerRejected);
        else cancelAccess();
      }
    }
    lock.lock();
  }
  if (state_ != State::Stopped) {
    state_ = State::Offline;
    port_.serialClose();
    std::cerr << "Fingerprint session offline. Check sensor before restart.\n";
  }
}
