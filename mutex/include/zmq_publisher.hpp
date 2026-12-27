#pragma once

#include <zmq.hpp>
#include <cstddef>

class ZmqPublisher {
 public:
  ZmqPublisher(zmq::context_t& context, const char* port);
  bool write(const void* data, std::size_t size);

 private:
  zmq::socket_t socket_;
};
