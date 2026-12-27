#include "mutex_loader.hpp"

#include <stdexcept>

#include "mutex_node_factory.hpp"

namespace lcy {

mutexLoader::mutexLoader() = default;

void mutexLoader::run() {
  if (node_objs_.empty()) createNode();
}

void mutexLoader::createNode() {
  auto finger = mutexNodeFactory::createNode("finger");
  auto keyboard = mutexNodeFactory::createNode("keyBoard");
  auto echo = mutexNodeFactory::createNode("echo");
  auto camera = mutexNodeFactory::createNode("camera");
  if (!finger || !keyboard || !echo || !camera)
    throw std::runtime_error("Missing smart lock module");

  // The keyboard consumes key feedback before Echo handles the same event.
  // Bind the entire list before workers can broadcast, including nested events.
  node_objs_ = {finger, keyboard, echo, camera};
  for (const auto& node : node_objs_)
    node->setNodeCallbackInterfaceList(&node_objs_);

  finger->onInit();
  camera->onInit();
  echo->onInit();
  keyboard->onInit();
}

}  // namespace lcy
