#include "audio_queue.hpp"

#include <chrono>
#include <iostream>

using namespace std::chrono_literals;
using lcy::AudioQueue;

#define CHECK(expr) do { if (!(expr)) { \
  std::cerr << #expr << " failed at line " << __LINE__ << '\n'; return 1; \
} } while (false)

int main() {
  AudioQueue queue;
  constexpr AudioQueue::Time start{};
  // 10.wav PCM data size / byte rate, excluding any aplay startup delay.
  constexpr auto prompt = 473776LL * 1000000 / 192000 * 1us;
  int delivered = 0;
  for (const auto* result : {"11.wav", "12.wav"}) {
    for (auto delay = 0ms; delay < 1s; delay += 100ms) {
      queue.enqueue("10.wav", start);
      CHECK(queue.take(start) == "10.wav");
      queue.enqueue(result, start + delay);
      CHECK(queue.take(start + prompt) == result);
      CHECK(queue.empty());
      ++delivered;
    }
  }
  std::cout << "Simulated 10.wav duration " << prompt.count()
            << " us, fingerprint results dequeued " << delivered << "/20\n";

  // The device may complete several steps while another clip is playing.
  for (auto file : {"4.wav", "5.wav", "6.wav", "10.wav", "10.wav", "11.wav"})
    queue.enqueue(file, start);
  CHECK(queue.take(start) == "11.wav");
  CHECK(queue.take(start) == "6.wav");
  CHECK(queue.empty());
  for (auto file : {"10.wav", "4.wav", "5.wav", "7.wav"}) queue.enqueue(file, start);
  CHECK(queue.take(start) == "7.wav");
  CHECK(queue.take(start) == "10.wav");
  CHECK(queue.empty());

  // Newer outcomes replace obsolete ones only within the same task.
  for (auto file : {"1.wav", "11.wav", "2.wav", "12.wav"}) queue.enqueue(file, start);
  CHECK(queue.take(start) == "2.wav");
  CHECK(queue.take(start) == "12.wav");
  CHECK(queue.empty());
  for (auto file : {"10.wav", "13.wav", "14.wav", "15.wav", "16.wav"})
    queue.enqueue(file, start);
  CHECK(queue.take(start) == "14.wav");
  CHECK(queue.take(start) == "16.wav");
  CHECK(queue.empty());

  // A full queue discards a prompt first. Further prompts cannot flush results.
  for (auto file : {"4.wav", "11.wav", "13.wav", "15.wav", "9.wav", "4.wav"})
    queue.enqueue(file, start);
  CHECK(queue.take(start) == "9.wav");
  for (int i = 0; i < 20; ++i) queue.enqueue("9.wav", start);
  CHECK(queue.take(start) == "11.wav");
  CHECK(queue.take(start) == "9.wav");
  CHECK(queue.take(start) == "13.wav");
  CHECK(queue.take(start) == "15.wav");
  CHECK(queue.empty());

  for (auto file : {"1.wav", "11.wav", "13.wav", "15.wav", "7.wav"}) queue.enqueue(file, start);
  CHECK(queue.take(start) == "11.wav");
  CHECK(queue.take(start) == "13.wav");
  CHECK(queue.take(start) == "15.wav");
  CHECK(queue.take(start) == "7.wav");
  CHECK(queue.empty());

  queue.enqueue("4.wav", start);
  CHECK(queue.take(start + 1999ms) == "4.wav");
  queue.enqueue("10.wav", start);
  CHECK(!queue.take(start + 2s));
  queue.enqueue("9.wav", start);
  queue.enqueue("8.wav", start);
  CHECK(!queue.take(start + 10s));
  queue.enqueue("3.wav", start);
  queue.clear();
  CHECK(!queue.take(start));
}
