#include "zmq_publisher.hpp"

ZmqPublisher::ZmqPublisher(zmq::context_t& context, const std::string& host,
                           const char* port)
    : socket_(context, zmq::socket_type::pub) {
  socket_.set(zmq::sockopt::linger, 0);
  socket_.set(zmq::sockopt::sndhwm, 2);
  socket_.bind("tcp://" + host + ":" + port);
}

bool ZmqPublisher::write(const void* data, std::size_t size) {
  try {
    return socket_.send(zmq::buffer(data, size), zmq::send_flags::dontwait)
        .has_value();
  } catch (const zmq::error_t&) {
    // The caller counts failed sends separately from camera failures.
    return false;
  }
}
