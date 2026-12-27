#include "serialTermios.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

int main() {
  // A pseudo-terminal exercises the production termios settings without USB.
  const int master = posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
    std::perror("create pseudo-terminal");
    return 1;
  }
  const auto* path = ptsname(master);
  if (!path) return 1;
  SerialTermios port(path, 57600, "test");
  if (!port.serialOpen() || !port.isOpen_) return 1;

  constexpr std::array<unsigned char, 8> bytes{0xef, 0x01, 0xff, 0, 13, 10, 17, 19};
  if (write(master, bytes.data(), bytes.size()) != static_cast<ssize_t>(bytes.size()))
    return 1;

  std::array<unsigned char, bytes.size()> received{};
  std::size_t offset = 0;
  while (offset < received.size()) {
    auto size = port.receiveData(reinterpret_cast<char*>(received.data() + offset),
                                 received.size() - offset);
    if (size <= 0) break;
    offset += size;
  }
  port.serialClose();
  close(master);
  if (offset != bytes.size() || received != bytes || port.isOpen_) {
    std::cerr << "Serial input changed or lost binary data, or port stayed open\n";
    return 1;
  }
  return 0;
}
