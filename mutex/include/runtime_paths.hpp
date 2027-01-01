#pragma once

#include <cstdlib>
#include <string>

#define HOME_PREFIX "/home/team12/embedded-project-door-lock/"

namespace team12::runtime {

inline std::string setting(const char* key, const char* fallback) {
  const char* value = std::getenv(key);
  return value && *value ? value : fallback;
}

inline std::string dataPath(const char* relative) {
  auto root = setting("TEAM12_DATA_DIR", HOME_PREFIX);
  if (root.back() != '/') root += '/';
  return root + relative;
}

inline std::string fingerDevice() {
  return setting("TEAM12_FINGER_DEVICE", "/dev/ttyUSB0");
}

inline std::string alertSocket() {
  // An explicitly empty override disables reporting.
  if (const char* path = std::getenv("TEAM12_ALERT_SOCKET")) return path;
  const auto home = setting("HOME", "");
  if (home.empty() || home.front() != '/') return {};
  return home + "/.config/team12-viewer/device.sock";
}

// libgpiod v1 open_by_name expects the chip basename. An invalid override
// must not cause fallback to a different physical device.
inline std::string gpioChipName() {
  auto name = setting("TEAM12_GPIO_CHIP", "gpiochip0");
  if (name.compare(0, 5, "/dev/") == 0) name.erase(0, 5);
  if (name.compare(0, 8, "gpiochip") != 0 || name.size() <= 8 ||
      name.find_first_not_of("0123456789", 8) != std::string::npos) return {};
  return name;
}

}  // namespace team12::runtime
