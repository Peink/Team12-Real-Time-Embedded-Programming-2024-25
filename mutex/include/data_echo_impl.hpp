#ifndef _DATA_ECHO_IMPL_H_
#define _DATA_ECHO_IMPL_H_

#include <gpiod.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "mutex_node.hpp"

#define ECHO_PIN 6
#define TRIG_PIN 16
#define BING_PIN 2
#define CHIP_NAME "gpiochip0"

#ifndef CONSUMER
#define CONSUMER "Consumer"
#endif

class dataEchoImpl : public lcy::mutexNode {
 public:
  dataEchoImpl();
  ~dataEchoImpl();

  void onInit() override;
  void hasEventCallback(lcy::mutex_event_with_param &e) override;

  typedef struct {
    gpiod_line_event event;
  } echo_event;

  class EchoEventCallbackInterface {
   public:
    virtual void hasEvent(echo_event &e) = 0;
  };

  void registerCallback(EchoEventCallbackInterface *ci) {
    adsCallbackInterfaces.push_back(ci);
  }

  void buzzerStart();
  void buzzerEnd();

 private:
  std::thread echoDataCheckThread_;
  std::atomic<bool> running_{false};
  void echoDataCheckRun_();
  std::vector<EchoEventCallbackInterface *> adsCallbackInterfaces;
  void echoEvent(echo_event &e);

  gpiod_chip *chip_ = nullptr;
  gpiod_line *buzzer_ = nullptr;
  gpiod_line *trigger_ = nullptr;
  gpiod_line *echo_ = nullptr;
  void closeGpio();

  std::mutex buzzerMutex_;
  std::condition_variable interrupted_;
  bool alarmActive_ = false;
  bool pulsing_ = false;
  bool cancelPulse_ = false;
  bool buzzerFault_ = false;
  bool driveBuzzer(int level);
  bool pulseBuzzer(int count, std::chrono::milliseconds duration);
};

class echoEventInterFace : public dataEchoImpl::EchoEventCallbackInterface {
 public:
  echoEventInterFace() = default;
  ~echoEventInterFace() = default;
  void hasEvent(dataEchoImpl::echo_event &e) override;
  bool start_catch_picture_flag = true;
};

#endif
