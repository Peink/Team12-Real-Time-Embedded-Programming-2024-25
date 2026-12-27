#include "zmq_publisher.hpp"

#include <iostream>
#include <string>

void ZmqPublisher::onInit(const char* port) {
  socket_.bind(std::string("tcp://*:") + port);
}

void ZmqPublisher::read(char* data, int size) {}

void ZmqPublisher::write(const char* data, int size) {
  if (!socket_.send(zmq::buffer(data, size), zmq::send_flags::none)) {
    std::cerr << "ZeroMQ message was not sent\n";
  }
}
