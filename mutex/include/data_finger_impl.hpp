#pragma once

#include <chrono>
#include <mutex>
#include <string>
#include <thread>

#include "mutex_node.hpp"
#include "serialTermios.hpp"

class dataFingerImpl final : public lcy::mutexNode {
 public:
  enum class State { New, Starting, Ready, Busy, Offline, Stopped };

  explicit dataFingerImpl(std::string device = team12::runtime::fingerDevice(),
                          std::string counter = team12::runtime::dataPath("fingerNum.txt"),
                          std::chrono::milliseconds timeout = std::chrono::seconds(2));
  ~dataFingerImpl() override;

  void onInit() override;
  void stop() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;
  State state() const;

 private:
  enum class Task { Verify, Enroll, Erase };
  static const char* feedback(Task task, bool success);
  void run();

  SerialTermios port_;
  const std::string counter_;
  const std::chrono::milliseconds timeout_;
  std::thread worker_;
  std::mutex lifecycle_;
  mutable std::mutex mutex_;
  State state_ = State::New;
  Task task_ = Task::Verify;  // Valid only while Busy. There is no backlog.
};
