#include "zmq_publisher.hpp"

#include <string>

ZmqPublisher::ZmqPublisher(zmq::context_t& context, const char* port)
    : socket_(context, zmq::socket_type::pub) {
  socket_.set(zmq::sockopt::linger, 0);
  socket_.set(zmq::sockopt::sndhwm, 2);
  socket_.bind(std::string("tcp://*:") + port);
}

bool ZmqPublisher::write(const void* data, std::size_t size) {
  return socket_.send(zmq::buffer(data, size), zmq::send_flags::dontwait)
      .has_value();
}
