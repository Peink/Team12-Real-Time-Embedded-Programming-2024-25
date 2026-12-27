#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>

#include "mutex_node.hpp"

namespace {
struct Call {
  int node;
  const lcy::mutex_event_with_param* event;
  int type;
  void* payload;
};

class RecordingNode final : public lcy::mutexNode {
 public:
  RecordingNode(int id, std::vector<Call>& calls) : id_(id), calls_(calls) {}

  void onInit() override {}

  void hasEventCallback(lcy::mutex_event_with_param& event) override {
    calls_.push_back({id_, &event, event.event_type, event.param});
  }

 private:
  int id_;
  std::vector<Call>& calls_;
};
}  // namespace

int main() {
  std::vector<Call> calls;
  auto sender = std::make_shared<RecordingNode>(1, calls);
  int key = 7;
  lcy::mutex_event_with_param event;
  event.event_type = KEY_PRESS_EVENT;
  event.param = &key;

  sender->eventLoop(event);
  if (!calls.empty()) {
    std::cerr << "An unregistered node dispatched an event\n";
    return EXIT_FAILURE;
  }

  // The loader includes the sender in the callback list.
  std::vector<std::shared_ptr<lcy::mutexNode>> nodes{
      std::make_shared<RecordingNode>(2, calls), sender,
      std::make_shared<RecordingNode>(3, calls)};
  sender->setNodeCallbackInterfaceList(&nodes);
  sender->eventLoop(event);

  if (calls.size() != 3 || calls[0].node != 2 || calls[1].node != 1 ||
      calls[2].node != 3) {
    std::cerr << "Expected callbacks in registration order before return\n";
    return EXIT_FAILURE;
  }
  for (const auto& call : calls) {
    if (call.event != &event || call.type != KEY_PRESS_EVENT ||
        call.payload != &key) {
      std::cerr << "Incorrect event delivered to node " << call.node << '\n';
      return EXIT_FAILURE;
    }
  }

  sender->setNodeCallbackInterfaceList(nullptr);
  calls.clear();
  sender->eventLoop(event);
  if (!calls.empty()) {
    std::cerr << "Callbacks ran after the list was detached\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
