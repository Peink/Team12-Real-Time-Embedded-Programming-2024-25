#include "zmq_subscriber.hpp"

#include <chrono>
#include <cstdlib>

#include "../mutex/modules/camera/video_packet.hpp"

VideoEndpoints VideoEndpoints::configured() {
  const char* host = std::getenv("TEAM12_VIDEO_HOST");
  const auto prefix = std::string("tcp://") +
                      (host && *host ? host : "192.168.143.8") + ":";
  return {prefix + "5557", prefix + "5558"};
}

ZmqSubscriber::ZmqSubscriber(const VideoEndpoints& endpoints) {
  for (auto* socket : {&video_, &commands_}) {
    socket->set(zmq::sockopt::linger, 0);
    socket->set(zmq::sockopt::subscribe, "");
    socket->set(zmq::sockopt::conflate, 1);
  }
  video_.set(zmq::sockopt::maxmsgsize,
             static_cast<std::int64_t>(team12::video::kLegacySize));
  commands_.set(zmq::sockopt::maxmsgsize, std::int64_t{128});
  video_.connect(endpoints.video);
  commands_.connect(endpoints.commands);
}

bool ZmqSubscriber::next(zmq::message_t& frame, bool& capture) {
  zmq::pollitem_t items[] = {{commands_.handle(), 0, ZMQ_POLLIN, 0},
                             {video_.handle(), 0, ZMQ_POLLIN, 0}};
  zmq::poll(items, 2, std::chrono::milliseconds(100));
  if (items[0].revents & ZMQ_POLLIN) {
    zmq::message_t command;
    if (commands_.recv(command, zmq::recv_flags::dontwait) &&
        team12::video::isCapture(command.data(), command.size())) capture = true;
  }
  return (items[1].revents & ZMQ_POLLIN) &&
         video_.recv(frame, zmq::recv_flags::dontwait).has_value();
}
