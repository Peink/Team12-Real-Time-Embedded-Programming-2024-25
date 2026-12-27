#include "runtime_paths.hpp"
#include "runtime_trace.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace team12::timing;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

void set(const char* name, const char* value) {
#ifdef _WIN32
  require(_putenv_s(name, value) == 0, "Environment setup failed");
#else
  require(setenv(name, value, 1) == 0, "Environment setup failed");
#endif
}

void paths() {
  using namespace team12::runtime;
  set("TEAM12_TIMING_CSV", "");
  set("TEAM12_GPIO_CHIP", "");
  set("TEAM12_FINGER_DEVICE", "");
  set("TEAM12_DATA_DIR", "");
  require(!Recorder::fromEnvironment() && gpioChipName() == "gpiochip0" &&
          fingerDevice() == "/dev/ttyUSB0" &&
          dataPath("audio/") == HOME_PREFIX "audio/", "Defaults changed");
  set("TEAM12_GPIO_CHIP", "/dev/gpiochip4");
  set("TEAM12_FINGER_DEVICE", "/dev/fake");
  set("TEAM12_DATA_DIR", "/fake");
  require(gpioChipName() == "gpiochip4" && fingerDevice() == "/dev/fake" &&
          dataPath("password.txt") == "/fake/password.txt", "Override ignored");
  set("TEAM12_DATA_DIR", "/fake/");
  require(dataPath("fingerNum.txt") == "/fake/fingerNum.txt", "Extra separator");
  for (auto name : {"gpiochip", "/dev/tty0", "gpiochip1/2", "gpiochip-1"}) {
    set("TEAM12_GPIO_CHIP", name);
    require(gpioChipName().empty(), "Malformed GPIO chip accepted");
  }
}

void concurrent() {
  Recorder trace("", 128);
  auto produce = [&trace](EventId base) {
    for (unsigned i = 0; i < 100; ++i) trace.mark(Stage::Callback, base + i);
  };
  std::thread worker(produce, 100);
  produce(0);
  worker.join();
  require(trace.size() == 128 && trace.dropped() == 72, "Lost overflow count");
  bool seen[200]{};
  for (std::size_t i = 0; i < trace.size(); ++i) {
    const auto& row = trace.at(i);
    require(row.event < 200 && !seen[row.event] && row.stage == Stage::Callback &&
            row.startUs == row.endUs, "Corrupt concurrent sample");
    seen[row.event] = true;
  }
}

void csv() {
  const auto path = std::filesystem::temp_directory_path() /
      ("team12-trace-" + std::to_string(Clock::now().time_since_epoch().count()) + ".csv");
  set("TEAM12_TIMING_CSV", path.string().c_str());
  require(Recorder::fromEnvironment() != nullptr, "Recording not enabled");
  Recorder trace(path.string(), 2);
  trace.record(Stage::Scan, 0, Time{}, Time{} + 42us);
  trace.record(Stage::Debounce, 1, Time{} + 42us, Time{} + 75us, 1);
  trace.mark(Stage::Discard, 1);
  require(trace.writeCsv(), "Cannot create timing CSV");
  const bool exclusive = !trace.writeCsv();
  std::ifstream file(path);
  std::string header, scan, debounce, summary, extra;
  std::getline(file, header);
  std::getline(file, scan);
  std::getline(file, debounce);
  std::getline(file, summary);
  const bool done = !std::getline(file, extra);
  file.close();
  std::filesystem::remove(path);
  require(exclusive && done &&
          header == "stage,event_id,start_us,end_us,queue_depth,dropped" &&
          scan == "scan,0,0,42,0,0" && debounce == "debounce,1,42,75,1,0" &&
          summary.find("summary,0,") == 0 && summary.substr(summary.size()-4) == ",0,1",
          "Unexpected timing fields, lost timestamp zero or unsafe overwrite");
}
}  // namespace

int main() {
  try {
    paths();
    concurrent();
    csv();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
