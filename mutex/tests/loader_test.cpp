#include "mutex_loader.hpp"
#include "mutex_node_factory.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::vector<std::string> started, delivered, stopped;

class Probe final : public lcy::mutexNode {
 public:
  explicit Probe(const char* name) : name_(name) {}

  void onInit() override {
    if (!nodeCallbackInterfaceList || nodeCallbackInterfaceList->size() != 4)
      throw std::runtime_error("Incomplete callback list at startup");
    for (const auto& other : *nodeCallbackInterfaceList)
      if (other->nodeCallbackInterfaceList != nodeCallbackInterfaceList)
        throw std::runtime_error("Inconsistent callback list at startup");

    started.push_back(name_);
    if (name_ == "keyBoard") {
      lcy::mutex_event_with_param event;
      event.event_type = KEY_PRESS_EVENT;
      eventLoop(event);
    }
  }

  void hasEventCallback(lcy::mutex_event_with_param&) override {
    delivered.push_back(name_);
  }

  void stop() override {
    if (!nodeCallbackInterfaceList || nodeCallbackInterfaceList->size() != 4)
      throw std::runtime_error("Callback targets destroyed before stop");
    stopped.push_back(name_);
  }

 private:
  std::string name_;
};
}  // namespace

std::shared_ptr<lcy::mutexNode> lcy::mutexNodeFactory::createNode(const char* name) {
  return std::make_shared<Probe>(name);
}

int main() {
  lcy::mutexLoader loader;
  loader.run();
  loader.run();
  if (started != std::vector<std::string>{"finger", "camera", "echo", "keyBoard"} ||
      delivered != std::vector<std::string>{"finger", "keyBoard", "echo", "camera"}) {
    std::cerr << "Unexpected initialization or dispatch order\n";
    return 1;
  }
  loader.stop();
  loader.stop();
  if (stopped != std::vector<std::string>{"keyBoard", "echo", "finger", "camera"})
    return 1;
  return 0;
}
