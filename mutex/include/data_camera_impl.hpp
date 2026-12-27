#pragma once

#include <atomic>
#include <thread>

#include "mutex_node.hpp"

class dataCameraImpl final : public lcy::mutexNode {
 public:
  ~dataCameraImpl() override { stop(); }
  void onInit() override;
  void stop() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;

 private:
  void run();
  std::thread worker_;
  std::atomic<bool> running_{false};
  std::atomic<bool> captureRequested_{false};
};
