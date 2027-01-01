#include "mutex_loader.hpp"

#include <stdexcept>

#include "mutex_node_factory.hpp"
#include "unlock_notifier.hpp"

namespace lcy {

mutexLoader::mutexLoader() = default;

mutexLoader::~mutexLoader() { stop(); }

void mutexLoader::stop() {
  if (node_objs_.empty()) return;
  // Deny new grants and restore the output before waiting for device I/O.
  // Keep the gate alive until both authentication producers have joined.
  if (access_) access_->stop();
  // Stop all event sources while every callback target still exists.
  for (auto index : {1, 2, 0, 3}) node_objs_[index]->stop();
  for (auto& node : node_objs_) {
    node->setNodeCallbackInterfaceList(nullptr);
    node->setTimingRecorder(nullptr);
    node->setInputPressure(nullptr);
    node->setUnlockSink({});
    node->setAccessGate(nullptr);
  }
  node_objs_.clear();
  access_.reset();
  pressure_.clear();
  if (timing_ && !timing_->writeCsv())
    std::cerr << "Cannot write timing CSV. Choose a new writable path.\n";
  timing_.reset();
}

void mutexLoader::run(mutexNode::AudioSink audio) {
  if (node_objs_.empty()) createNode(audio);
}

void mutexLoader::createNode(const mutexNode::AudioSink& audio) {
  auto finger = mutexNodeFactory::createNode("finger");
  auto keyboard = mutexNodeFactory::createNode("keyBoard");
  auto echo = mutexNodeFactory::createNode("echo");
  auto camera = mutexNodeFactory::createNode("camera");
  if (!finger || !keyboard || !echo || !camera)
    throw std::runtime_error("Missing smart lock module");

  // The keyboard consumes key feedback before Echo handles the same event.
  // Bind the entire list before workers can broadcast, including nested events.
  timing_ = team12::timing::Recorder::fromEnvironment();
  access_ = team12::access::Controller::fromEnvironment();
  node_objs_ = {finger, keyboard, echo, camera};
  for (const auto& node : node_objs_) {
    node->setTimingRecorder(timing_.get());
    node->setAudioSink(audio);
    node->setNodeCallbackInterfaceList(&node_objs_);
  }

  keyboard->setInputPressure(&pressure_);
  camera->setInputPressure(&pressure_);
  const auto notifier = std::make_shared<team12::UnlockNotifier>(team12::runtime::alertSocket());
  const auto report = [notifier](UnlockResult result) { notifier->send(result); };
  keyboard->setUnlockSink(report);
  finger->setUnlockSink(report);
  keyboard->setAccessGate(access_.get());
  finger->setAccessGate(access_.get());
  finger->onInit();
  camera->onInit();
  echo->onInit();
  keyboard->onInit();
}

}  // namespace lcy
