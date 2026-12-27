#include "zmq_subscriber.hpp"

#include <unistd.h>

#include <cassert>
#include <iostream>

#include "zmq.h"
#include "zmq.hpp"
#define IP_ADDR "192.168.143.8"

void ZmqSubscriber::Init(const char* port) {
  socket_.connect(std::string("tcp://") + IP_ADDR + ":" + port);
  socket_.setsockopt(ZMQ_SUBSCRIBE, "", 0);
}

size_t ZmqSubscriber::Read(void* data) {
  zmq::message_t msg;
  auto ret = socket_.recv(msg, zmq::recv_flags::none);
  if (ret > 0) {
    std::memcpy(data, msg.data(), ret.value());
  }

  return ret.value();
}
