#pragma once

#include <zmq.hpp>
#include <cstddef>
#include <string>

class ZmqPublisher {
 public:
  ZmqPublisher(zmq::context_t& context, const std::string& host, const char* port);
  bool write(const void* data, std::size_t size);

 private:
  zmq::socket_t socket_;
};
