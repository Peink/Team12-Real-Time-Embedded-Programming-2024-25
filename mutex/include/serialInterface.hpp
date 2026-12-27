#pragma once

#include <unistd.h>

#include <string>

class serialInterface {
 public:
  serialInterface() = default;
  virtual ~serialInterface();

  virtual bool serialOpen() = 0;
  virtual void serialClose() = 0;
  virtual ssize_t receiveData(char* buffer, ssize_t max_len) = 0;
  virtual ssize_t sendData(const char* buffer, ssize_t buffer_len) = 0;

  std::string name_;
  bool isOpen_ = false;
};
