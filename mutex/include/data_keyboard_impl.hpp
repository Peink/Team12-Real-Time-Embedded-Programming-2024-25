#pragma once

#include <atomic>
#include <string>
#include <thread>

#include "keypad_matrix.hpp"
#include "keypad_state.hpp"
#include "mutex_node.hpp"

struct gpiod_chip;

class dataKeyBoardImpl : public lcy::mutexNode {
 public:
  explicit dataKeyBoardImpl(std::string path = HOME_PREFIX "password.txt");
  ~dataKeyBoardImpl();

  void onInit() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;

 private:
  void scan();
  void notify(int type, void* param = nullptr);

  keypad::PinFile file_;
  keypad::Keypad pad_;
  keypad::Matrix matrix_;
  gpiod_chip* chip_ = nullptr;
  std::atomic<bool> running_{false};
  std::thread scanner_;
};
