#include <pthread.h>
#include <signal.h>

#include <exception>
#include <iostream>

#include "node_impl.hpp"

int main() {
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);
  sigaddset(&signals, SIGTERM);
  // Set the mask before creating any workers. Shutdown runs on the main thread.
  if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0) return 1;
  try {
    NodeImpl app;
    app.start();
    int signal = 0;
    return sigwait(&signals, &signal) == 0 ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << "Startup failed: " << error.what() << '\n';
    return 1;
  }
}
