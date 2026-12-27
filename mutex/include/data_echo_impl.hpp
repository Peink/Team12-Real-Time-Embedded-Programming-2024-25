#pragma once

#include <gpiod.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <optional>
#include <thread>

#include "mutex_node.hpp"

#define ECHO_PIN 6
#define TRIG_PIN 16
#define BING_PIN 2

class dataEchoImpl : public lcy::mutexNode {
 public:
  ~dataEchoImpl() override;
  void onInit() override;
  void stop() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;
  void buzzerStart();
  void buzzerEnd();

 private:
  std::mutex lifecycle_;
  std::atomic<bool> running_{false};
  std::thread sensorThread_, feedbackThread_;
  gpiod_chip* chip_ = nullptr;
  gpiod_line* buzzer_ = nullptr;
  gpiod_line* trigger_ = nullptr;
  gpiod_line* echo_ = nullptr;
  void shutdown();
  void monitor();
  std::optional<std::chrono::nanoseconds> measurePulse();

  std::mutex mutex_;
  std::condition_variable wake_;
  bool feedback_ = false;
  team12::timing::EventId feedbackId_ = 0;
  bool alarm_ = false;
  bool fault_ = false;
  bool cancelled_ = false;
  std::optional<std::promise<bool>> warning_;
  std::chrono::steady_clock::time_point silentUntil_{};
  bool drive(int level, team12::timing::EventId id = 0);
  void feedbackLoop();
  bool warn();
};
