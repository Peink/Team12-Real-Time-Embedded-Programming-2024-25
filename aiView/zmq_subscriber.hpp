#pragma once

#include <zmq.hpp>

#include <string>

struct VideoEndpoints {
  std::string video;
  std::string commands;
  static VideoEndpoints configured();
};

// Both sockets live on the receiver thread. No GUI objects are touched there.
class ZmqSubscriber {
 public:
  explicit ZmqSubscriber(const VideoEndpoints& endpoints);
  void next(zmq::message_t& frame, zmq::message_t& command);

 private:
  zmq::context_t context_{1};
  zmq::socket_t video_{context_, zmq::socket_type::sub};
  zmq::socket_t commands_{context_, zmq::socket_type::sub};
};
