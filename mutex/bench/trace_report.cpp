// Read a completed runtime trace OR an independent logic-analyzer export.
// These two clocks are never subtracted from each other.
#include "statistics.hpp"
#include <array>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>

namespace {
using namespace team12::bench;

std::vector<std::string> split(std::string row) {
  if (!row.empty() && row.back() == '\r') row.pop_back();
  std::vector<std::string> result;
  std::size_t start = 0;
  for (;;) {
    const auto comma = row.find(',', start);
    result.push_back(row.substr(start, comma - start));
    if (comma == std::string::npos) return result;
    start = comma + 1;
  }
}

void print(std::ostream& out, const std::string& name, Samples samples) {
  const Distribution d(std::move(samples));
  out << name << ',' << d.sorted.size() << ',' << d.meanMs() << ',' << d.ms(50)
      << ',' << d.ms(95) << ',' << d.ms(99) << ',' << d.ms(99.9) << ',' << d.ms(100) << '\n';
}

bool analyze(std::istream& in, std::ostream& out) {
  std::string row;
  if (!std::getline(in, row)) return false;
  const auto header = split(row);
  const bool external = header == split("release_us,buzzer_us");
  if (!external && header != split("stage,event_id,start_us,end_us,queue_depth,dropped"))
    return false;
  std::map<std::string, Samples> durations;
  std::map<long long, long long> released, pending;
  bool closed = false;
  long long depth = 0, previous = -1, previousEdge = -1;
  int missing = 0, late = 0, rows = 0;
  while (std::getline(in, row)) {
    if (closed || ++rows > 2000000) return false;
    const auto f = split(row);
    if (f.size() != header.size()) return false;
    if (external) {
      const auto contact = nonnegative(f[0]);
      if (!contact || *contact <= previous || *contact <= previousEdge) return false;
      previous = *contact;
      if (f[1].empty()) { ++missing; continue; }
      const auto edge = nonnegative(f[1]);
      if (!edge || *edge < *contact) return false;
      previousEdge = *edge;
      const auto elapsed = *edge - *contact;
      durations["release_to_drive"].push_back(elapsed);
      if (elapsed > 100000) ++late;
    } else {
      if (f[0].empty() || f[0].size() > 32 ||
          f[0].find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos)
        return false;
      const auto id = nonnegative(f[1]), start = nonnegative(f[2]), end = nonnegative(f[3]);
      const auto q = nonnegative(f[4]), lost = nonnegative(f[5]);
      if (!id || !start || !end || *end < *start || !q || !lost || *lost) return false;
      depth = std::max(depth, *q);
      if (f[0] == "summary") { closed = true; continue; }
      durations[f[0]].push_back(*end - *start);
      if (*id > 0 && f[0] == "debounce") released[*id] = *end;
      if (*id > 0 && f[0] == "feedback_queued") pending[*id] = *end;
      if (*id > 0 && f[0] == "buzzer_on") {
        const auto request = pending.find(*id), ready = released.find(*id);
        if (request == pending.end() || ready == released.end() ||
            *end < request->second || request->second < ready->second) return false;
        durations["feedback_to_drive"].push_back(*end - request->second);
        durations["debounced_to_drive"].push_back(*end - ready->second);
        pending.erase(request);
      }
      if (f[0] == "scan") {
        if (previous >= 0) {
          if (*start <= previous) return false;
          durations["scan_interval"].push_back(*start - previous);
        }
        previous = *start;
      }
    }
  }
  if (in.bad() || !rows || (!external && (!closed || previous < 0))) return false;
  out << std::fixed << std::setprecision(3);
  out << "metric,n,mean_ms,p50_ms,p95_ms,p99_ms,p999_ms,max_ms\n";
  for (auto& [name, samples] : durations) print(out, name, std::move(samples));
  if (external) {
    out << "missing," << missing << ",,,,,,\nlate," << late
        << ",,,,,,\nplanned," << rows << ",,,,,,\n";
  } else {
    out << "queue_peak," << depth << ",,,,,,\n"
        << "queued_without_drive," << pending.size() << ",,,,,,\n";
  }
  return static_cast<bool>(out);
}

bool exercise() {
  std::ostringstream result;
  auto check = [&](const std::string& csv) {
    std::istringstream stream(csv);
    return analyze(stream, result);
  };
  const std::string probes = "release_us,buzzer_us\n";
  const std::string traces = "stage,event_id,start_us,end_us,queue_depth,dropped\n"
        "scan,0,5000,6000,0,0\nscan,0,17000,18000,2,0\n";
  return check(probes + "1000,101000\n400000,\n900000,1000001\n") &&
         result.str().find("missing,1,") != std::string::npos &&
         result.str().find("late,1,") != std::string::npos &&
         !check(probes + "12,11\n") && !check(probes + "0,51\n50,250\n") &&
         !check(traces) && !check(traces + "summary,0,0,0,0,3\n") &&
         check(traces + "debounce,1,0,500,1,0\nfeedback_queued,1,1000,1000,0,0\n"
               "buzzer_on,1,1600,2000,0,0\nsummary,0,0,0,0,0\n") &&
         result.str().find("feedback_to_drive,1,1.000") != std::string::npos &&
         result.str().find("debounced_to_drive,1,1.500") != std::string::npos &&
         result.str().find("scan_interval,1,12.000") != std::string::npos;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  if (std::string_view(argv[1]) == "--self-test") return exercise() ? 0 : 1;
  std::ifstream file(argv[1]);
  if (!analyze(file, std::cout)) {
    std::cerr << "Invalid, incomplete or overflowing trace. No report produced.\n";
    return 1;
  }
}
