#include "audio_player.hpp"

#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <iostream>

#include "mutex_node.hpp"

extern char** environ;
namespace lcy {
using namespace std::chrono_literals;

AudioPlayer::AudioPlayer() : thread_(&AudioPlayer::run, this) {}
AudioPlayer::~AudioPlayer() { stop(); }

void AudioPlayer::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    clips_.clear();
  }
  ready_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void AudioPlayer::enqueue(const char* file) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (stopping_ || !file) return;
  // Do not replay a long backlog of stale step-by-step instructions.
  if (clips_.size() >= 4) clips_.clear();
  clips_.push_back({file, Clock::now()});
  ready_.notify_one();
}

void AudioPlayer::run() {
  for (;;) {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait(lock, [this] { return stopping_ || !clips_.empty(); });
    if (stopping_) return;
    auto clip = std::move(clips_.front());
    clips_.pop_front();
    lock.unlock();
    if (Clock::now() - clip.requested < 2s) play(clip.name);
  }
}

void AudioPlayer::play(const std::string& file) {
  std::string path = team12::runtime::dataPath("audio/") + file;
  char player[] = "/usr/bin/aplay";
  char* argv[] = {player, path.data(), nullptr};
  pid_t pid;
  if (posix_spawn(&pid, player, nullptr, nullptr, argv, environ) != 0) {
    std::cerr << "Cannot start audio playback.\n";
    return;
  }
  const auto deadline = Clock::now() + 10s;
  for (;;) {
    int status = 0;
    const auto done = waitpid(pid, &status, WNOHANG);
    if (done == pid) {
      if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        std::cerr << "Audio playback failed.\n";
      return;
    }
    if (done < 0 && errno != EINTR) return;
    std::unique_lock<std::mutex> lock(mutex_);
    if (ready_.wait_for(lock, 20ms, [this] { return stopping_; }) ||
        Clock::now() >= deadline) {
      lock.unlock();
      kill(pid, SIGKILL);  // Only the child spawned for this clip.
      while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
      return;
    }
  }
}
}  // namespace lcy
