#pragma once

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include "statistics.hpp"
#ifdef __linux__
#include <sched.h>
#include <sys/resource.h>
#endif

namespace team12::bench {
// Only the fake GPIO driver calls this. Never change scheduling in the lock.
// No privilege escalation and no silent substitution of policies.
struct ReplaySchedule {
  int cpu = -1, policy = 0;
  const char* name = "default";
  bool started = false;
  std::atomic<bool> ok{false};

  bool configure() {
    const auto* core = std::getenv("TEAM12_REPLAY_CPU");
    const auto* type = std::getenv("TEAM12_REPLAY_POLICY");
    if (!core && !type) return true;
#ifdef __linux__
    if (core) {
      cpu_set_t allowed;
      if (sched_getaffinity(0, sizeof(allowed), &allowed)) return false;
      if (std::string_view(core) == "first") {
        for (int id = 0; id < CPU_SETSIZE; ++id) {
          if (CPU_ISSET(id, &allowed)) { cpu = id; break; }
        }
        if (cpu < 0) return false;
      } else {
        auto id = nonnegative(core);
        if (!id || *id >= CPU_SETSIZE || !CPU_ISSET(*id, &allowed)) return false;
        cpu = static_cast<int>(*id);
      }
    }
    if (type) {
      if (std::string_view(type) == "rr") policy = SCHED_RR;
      else if (std::string_view(type) == "fifo") policy = SCHED_FIFO;
      else return false;
      name = type;
      // Limit uninterrupted real-time execution to 50 ms or the existing
      // tighter hard limit. A runaway benchmark is terminated by the kernel.
      rlimit bound{};
      if (getrlimit(RLIMIT_RTTIME, &bound)) return false;
      bound.rlim_cur = bound.rlim_max = std::min<rlim_t>(50000, bound.rlim_cur);
      if (!bound.rlim_cur || setrlimit(RLIMIT_RTTIME, &bound)) return false;
    }
    return true;
#else
    return false;
#endif
  }

  // Invoked only on the scanner during its first simulated row request.
  void applyOnce() {
    if (started) return;
    started = true;
#ifdef __linux__
    if (cpu >= 0) {
      cpu_set_t mask;
      CPU_ZERO(&mask);
      CPU_SET(cpu, &mask);
      if (sched_setaffinity(0, sizeof(mask), &mask)) return;
    }
    if (policy) {
      sched_param p{};
      p.sched_priority = sched_get_priority_min(policy);
      if (p.sched_priority < 0 || sched_setscheduler(0, policy, &p)) return;
    }
#endif
    ok = true;
  }
};
}  // namespace team12::bench
