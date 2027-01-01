#ifndef _MUTEX_NODE_H_
#define _MUTEX_NODE_H_

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "input_pressure.hpp"
#include "runtime_paths.hpp"
#include "runtime_trace.hpp"

typedef struct {
  unsigned int line_num;
  struct gpiod_line* line;
  int val;
} gpio_t;

enum {
  NULL_EVENT,
  KEY_PRESS_EVENT,
  ECHO_DISTANCE_DANGER_EVENT,
  ADD_FINGER_EVENT,
  VERIFICATION_FINGER_EVENT,
  DELETE_FINGER_EVENT,
  ERASE_WARNING_EVENT,  // bool* response, true only after the warning succeeds
};

namespace lcy {

// Authentication results only. Never pass a PIN, sensor ID or raw key event.
enum class UnlockResult { PinAccepted, PinRejected, FingerAccepted, FingerRejected };

// Only local verification nodes receive this interface. The optional viewer
// is a separate, one-way observer and cannot participate in authorization.
class AccessGate {
 public:
  virtual ~AccessGate() = default;
  virtual void beginFingerprint() noexcept = 0;
  virtual void cancel() noexcept = 0;
  virtual void verified(UnlockResult result) noexcept = 0;
};

class mutex_event_with_param {
 public:
  mutex_event_with_param() {
    event_type = NULL_EVENT;
    param = nullptr;
  }
  ~mutex_event_with_param() = default;

  int event_type;
  void* param;
  bool keyFeedbackHandled = false;
  team12::timing::EventId eventId = 0;
};

class mutexNode {
 public:
  explicit mutexNode() = default;
  virtual ~mutexNode() = default;

  virtual void onInit() = 0;
  virtual void stop() {}

  void setNodeCallbackInterfaceList(
      std::vector<std::shared_ptr<mutexNode>>* list) {
    nodeCallbackInterfaceList = list;
  }

  void eventLoop(mutex_event_with_param& e) {
    if (nodeCallbackInterfaceList != nullptr) {
      for (const auto& node : *nodeCallbackInterfaceList) {
        node->hasEventCallback(e);
      }
    }
  }

  virtual void hasEventCallback(mutex_event_with_param& e) = 0;

  std::vector<std::shared_ptr<mutexNode>>* nodeCallbackInterfaceList = nullptr;

  using AudioSink = std::function<void(const char*)>;
  using UnlockSink = std::function<void(UnlockResult)>;
  // Installed by the loader before any producer starts.
  void setInputPressure(team12::InputPressure* state) { pressure_ = state; }
  void setTimingRecorder(team12::timing::Recorder* recorder) { timing_ = recorder; }
  void setAudioSink(AudioSink sink) { audio_ = std::move(sink); }
  void setUnlockSink(UnlockSink sink) { unlock_ = std::move(sink); }
  void setAccessGate(AccessGate* gate) { access_ = gate; }
  void playVideo(const char* file) const { if (audio_) audio_(file); }

 protected:
  void reportUnlock(UnlockResult result) const {
    if (access_) access_->verified(result);
    if (unlock_) unlock_(result);
  }
  void cancelAccess() const { if (access_) access_->cancel(); }
  void beginFingerprint() const { if (access_) access_->beginFingerprint(); }
  team12::InputPressure* pressure_ = nullptr;
  team12::timing::Recorder* timing_ = nullptr;

 private:
  AudioSink audio_;
  UnlockSink unlock_;
  AccessGate* access_ = nullptr;
};
}  // namespace lcy

#endif
