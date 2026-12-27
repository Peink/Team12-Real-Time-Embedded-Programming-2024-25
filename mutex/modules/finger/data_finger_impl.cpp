#include "data_finger_impl.hpp"

#include "fingerlib/finger.hpp"
#include "serialTermios.hpp"

#define VERIFICATION_NUM 15

static dataFingerImpl* this_ = nullptr;

static fingerEventInterFace fingerPrint_;

static void sendFingerPrintSerialData(const char* data, uint16_t data_len) {
  if (this_ != nullptr) {
    if (!this_->serialList_.empty()) {
      for (const auto& serial : this_->serialList_) {
        if (serial->name_ == "fingerEventInterFacePrint" && serial->isOpen_) {
          serial->sendData(data, data_len);
        }
      }
    }
  }
}

dataFingerImpl::dataFingerImpl() { this_ = this; }

dataFingerImpl::~dataFingerImpl() { serialDataCheckFlag_ = false; }

void dataFingerImpl::onInit() {
  fingerPrint_.setUARTSendData(sendFingerPrintSerialData);
  registerCallback(&fingerPrint_);
  for (auto it : serialmp_) {
    serialList_.push_back(std::make_shared<SerialTermios>(
        it.second.port, it.second.baudrate, it.first));
    if (!serialList_.back()->serialOpen()) {
      printf("%s serial open failed on %s\r\n", it.first.c_str(),
             it.second.port.c_str());
    }
  }

  serialDataCheckThread_ =
      std::make_shared<std::thread>(&dataFingerImpl::serialDataCheckRun_, this);
  serialDataCheckThread_->detach();

  fingerPrint_.deviceCheck();
}

void dataFingerImpl::hasEventCallback(lcy::mutex_event_with_param& e) {
  switch (e.event_type) {
    case KEY_PRESS_EVENT: {
      if (e.param == nullptr) {
        return;
      } else {
        int press_num = *(static_cast<int*>(e.param));
        printf("finger receive press num : %d\r\n", press_num);
        if (press_num == VERIFICATION_NUM) {
          printf("please press finger\r\n");
          if (fingerPrint_.press_FR()) {
            printf("verify finger success\r\n");
            playVideo("11.wav");
          } else {
            printf("verify finger failed\r\n");
            playVideo("12.wav");
          }
        }
      }
    } break;

    case ADD_FINGER_EVENT:{
      if (fingerPrint_.Add_FR()) {
        printf("add finger success \r\n");
        playVideo("13.wav");
      } else {
        printf("add finger failed \r\n");
        playVideo("14.wav");
      }
    }break;

    case DELETE_FINGER_EVENT:{
      if (fingerPrint_.Del_FR()) {
        printf("delete finger success \r\n");
        playVideo("15.wav");
      } else {
        printf("delete finger failed \r\n");
        playVideo("16.wav");
      }
    }break;
    default:
      break;
  }
}

void dataFingerImpl::serialDataCheckRun_() {
  while (serialDataCheckFlag_) {
    if (!serialList_.empty()) {
      for (const auto& serial : serialList_) {
        if (serial->isOpen_) {
          const auto readLen = serial->receiveData(readBuf_, READ_BUF_LEN);
          if (readLen > 0) {
            serial_with_params_event e;
            e.event_type = SERIAL_RECEIVE_EVENT;
            e.params = readBuf_;
            e.size = static_cast<std::size_t>(readLen);
            serialEvent(e);
          }
        }
      }
    }
    usleep(20 * 1000);
  }
}

void dataFingerImpl::serialEvent(serial_with_params_event& e) {
  for (auto& cb : adsCallbackInterfaces) {
    cb->hasEvent(e);
  }
}
