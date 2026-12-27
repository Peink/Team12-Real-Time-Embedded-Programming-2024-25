#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "keypad_matrix.hpp"
#include "keypad_state.hpp"
#include "mutex_node.hpp"

struct gpiod_chip;

class dataKeyBoardImpl : public lcy::mutexNode {
 public:
  explicit dataKeyBoardImpl(
      std::string path = team12::runtime::dataPath("password.txt"));
  ~dataKeyBoardImpl();

  void onInit() override;
  void stop() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;

 private:
  void scan();
  void dispatch();
  void beginExclusive();
  bool endExclusive();
  bool authorizationCurrent();
  void clearInputs();
  void notify(int type, void* param = nullptr, team12::timing::EventId id = 0);

  keypad::PinFile file_;
  keypad::Keypad pad_;
  keypad::Matrix matrix_;
  gpiod_chip* chip_ = nullptr;
  std::atomic<bool> running_{false};
  struct Input {
    int key;
    keypad::Keypad::Clock::time_point released;
    team12::timing::EventId id;
  };
  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<Input> keys_;
  keypad::Keypad::Clock::time_point barrier_{}, released_{};
  unsigned faults_ = 0, dispatchFaults_ = 0;
  bool exclusive_ = false, interrupted_ = false, touching_ = false;
  std::thread scanner_, dispatcher_;
};
