#include "mutex_loader.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <iostream>
#include <thread>

#include "mutex_node_factory.hpp"

namespace lcy {

std::vector<std::string> node_list = {"finger", "keyBoard", "echo", "camera"};

mutexLoader::mutexLoader() {}

void mutexLoader::run() { createNode(); }

void mutexLoader::createNode() {
  for (const auto& name : node_list) {
    auto node = mutexNodeFactory::createNode(name.c_str());
    if (node) {
      printf("create success \r\n");
      node->onInit();
      node_objs_.push_back(node);
      node->setNodeCallbackInterfaceList(&node_objs_);
    }
  }
}

}  // namespace lcy
