#ifndef _NODE_MUTEX_IMPL_H_
#define _NODE_MUTEX_IMPL_H_

#include <thread>
#include <vector>

#include "mutex_loader.hpp"
#include "audio_player.hpp"

class NodeImpl {
 public:
  NodeImpl();
  ~NodeImpl();

  void start();

 private:
  lcy::AudioPlayer audio_;
  const std::unique_ptr<lcy::mutexLoader> loader_;
};

#endif
