#include "mutex_loader.hpp"
#include "mutex_node_factory.hpp"
#include "fake_gpio/lock_fixture.hpp"

#include <chrono>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

namespace {
using namespace std::chrono_literals;
using namespace fake_gpio;
using Result = lcy::UnlockResult;

struct Node final : lcy::mutexNode {
  void onInit() override {}
  void hasEventCallback(lcy::mutex_event_with_param&) override {}
  using lcy::mutexNode::beginFingerprint;
  using lcy::mutexNode::cancelAccess;
  using lcy::mutexNode::reportUnlock;

  void scan() {
    beginFingerprint();
    reportUnlock(Result::FingerAccepted);
  }
};
std::map<std::string, std::shared_ptr<Node>> nodes;

void require(bool ok) {
  if (!ok) throw std::runtime_error("Unexpected authorization or GPIO state in loader");
}
}  // namespace

std::shared_ptr<lcy::mutexNode> lcy::mutexNodeFactory::createNode(const char* name) {
  return nodes[name] = std::make_shared<Node>();
}

int main() try {
  // Real loader and controller, in-memory pin driver, no datagram receiver.
  environment("TEAM12_ALERT_SOCKET", "");
  environment("TEAM12_TIMING_CSV", "");
  environment("TEAM12_ACCESS_CSV", "");
  environment("TEAM12_LOCK_MODE", "off");
  environment("TEAM12_GPIO_CHIP", "gpiochip4");
  environment("TEAM12_LOCK_LINE", "25");
  environment("TEAM12_LOCK_ACTIVE", "low");
  environment("TEAM12_LOCK_POLICY", "both");
  environment("TEAM12_LOCK_HOLD_MS", "5000");
  lcy::mutexLoader loader;
  loader.run();
  nodes.at("keyBoard")->reportUnlock(Result::PinAccepted);
  nodes.at("finger")->scan();
  loader.stop();
  expectCalls({});

  environment("TEAM12_LOCK_MODE", "gpio");
  loader.run();
  expectCalls({Call::Open, Call::Lookup, Call::RequestHigh});
  auto keys = nodes.at("keyBoard"), finger = nodes.at("finger");
  nodes.at("camera")->reportUnlock(Result::PinAccepted);
  finger->scan();
  keys->reportUnlock(Result::PinAccepted);
  nodes.at("echo")->scan();
  keys->cancelAccess();
  finger->scan();
  keys->reportUnlock(Result::PinAccepted);
  finger->beginFingerprint();
  keys->cancelAccess();  // Cancel a pending fingerprint operation.
  finger->reportUnlock(Result::FingerAccepted);
  require(!waitCalls(1, 50ms));
  keys->reportUnlock(Result::PinAccepted);
  finger->scan();
  require(waitCalls(1, 1s));
  expectCalls({Call::Low});
  loader.stop();
  expectCalls({Call::High, Call::High, Call::Release, Call::Close});
  // The nodes can outlive the loader. Neither sink may dangle.
  keys->reportUnlock(Result::PinAccepted);
  finger->scan();
  expectCalls({});
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
