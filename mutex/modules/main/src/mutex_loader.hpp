#ifndef _MUTEX_LOADER_H_
#define _MUTEX_LOADER_H_

#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "mutex_node.hpp"
namespace lcy {

class mutexLoader {
 public:
  explicit mutexLoader();
  ~mutexLoader();
  void run(mutexNode::AudioSink audio = {});
  void stop();

 private:
  team12::InputPressure pressure_;
  std::unique_ptr<team12::timing::Recorder> timing_;
  std::vector<std::shared_ptr<mutexNode>> node_objs_;
  void createNode(const mutexNode::AudioSink& audio);
};

}  // namespace lcy

#endif
