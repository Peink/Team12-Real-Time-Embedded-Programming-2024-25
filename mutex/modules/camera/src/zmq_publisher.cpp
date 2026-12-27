#include "zmq_publisher.hpp"

#include <assert.h>
#include <unistd.h>

#include <iostream>

#include "zmq.hpp"

void ZmqPublisher::onInit(const char* port) {
  socket_.bind(std::string("tcp://*:") + port);
}

void ZmqPublisher::read(char* data, int size) {}

void ZmqPublisher::write(const char* data, int size) {
  int len = socket_.send(data, size, 0);
  // printf("len : %d\r\n", len);
}
