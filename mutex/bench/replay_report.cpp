// Analyze the 25 traced keypad_replay files as a single matched experiment.
#include "statistics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace team12::bench;
using View = std::string_view;
constexpr View header = "kind,index,expected_us,observed_us,elapsed_us,status";
constexpr const char* groups[] = {"v3", "after", "control", "vision", "full"};
constexpr int baseline[] = {-1, 0, -1, 2, 2};

struct Run {
  long long inputs = 0, period = 0, missing = 0, late = 0, gaps = 0, stalls = 0;
  double response = 0, scan = 0, maxResponse = 0, maxScan = 0;
  double deltaResponse = 0, deltaScan = 0;
};
using Group = std::array<Run, 5>;
using Experiment = std::array<Group, 5>;

void check(bool ok, const std::string& what) {
  if (!ok) throw std::runtime_error(what);
}

Run parse(std::istream& in) {
  Run run;
  Samples responses, intervals;
  std::string row;
  long long last = -1, waits = 0, line = 0;
  while (std::getline(in, row)) {
    ++line;
    if (!row.empty() && row.back() == '\r') row.pop_back();
    auto valid = [&](bool ok) {
      if (!ok) throw std::runtime_error("invalid replay row " + std::to_string(line));
    };
    if (line == 1) {
      valid(row == header);
      continue;
    }
    std::array<View, 6> f;
    View tail(row);
    for (int i = 0; i < 5; ++i) {
      auto comma = tail.find(',');
      valid(comma != View::npos);
      f[i] = tail.substr(0, comma);
      tail.remove_prefix(comma + 1);
    }
    f[5] = tail;
    auto number = [&](int i) {
      auto n = nonnegative(f[i]);
      valid(n && f[i].front() != '-');
      return *n;
    };
    if (f[0] == "input") {
      valid(last < 0 && run.inputs < 100000 && number(1) == run.inputs);
      const auto expected = number(2);
      if (run.inputs == 1) {
        run.period = expected - 100000;
        valid(run.period >= 150000 && run.period <= 2000000 && run.period % 1000 == 0);
      }
      valid(expected == 100000 + run.period * run.inputs);
      ++run.inputs;
      if (f[5] == "missing") {
        valid(f[3].empty() && f[4].empty());
        ++run.missing;
      } else {
        const auto elapsed = number(4);
        valid(number(3) - expected == elapsed);
        valid(f[5] == (elapsed > 100000 ? "late" : "ok"));
        run.late += elapsed > 100000;
        responses.push_back(elapsed);
      }
    } else if (f[0] == "scan") {
      valid(run.inputs >= 2 && !waits && number(1) == run.gaps + 1);
      const auto observed = number(3), gap = number(4);
      valid(f[2].empty() && f[5].empty() && gap > 0 && gap <= observed);
      valid(observed < 100000 + run.period * run.inputs);
      valid(last < 0 || observed - last == gap);
      last = observed;
      ++run.gaps;
      run.stalls += gap > 25000;
      intervals.push_back(gap);
    } else {
      valid(f[0] == "mock_wait" && last >= 0 && number(1) == waits);
      valid(f[2].empty() && f[3].empty() && f[5].empty());
      (void)number(4);
      ++waits;
    }
  }
  check(in.eof() && !in.bad(), "replay read failed");
  // Each scan has one simulated row wait. Either boundary may bisect a scan.
  check(run.gaps && waits >= run.gaps && waits <= run.gaps + 2, "incomplete trace");
  check(!responses.empty(), "no measured responses");
  const Distribution keys(std::move(responses)), scans(std::move(intervals));
  check(keys.sorted.back() < run.period, "response outside its assigned period");
  run.response = keys.ms(99);
  run.scan = scans.ms(99);
  run.maxResponse = keys.ms(100);
  run.maxScan = scans.ms(100);
  return run;
}

template <typename Read>
Experiment collect(Read read) {
  Experiment data{};
  for (std::size_t g = 0; g < data.size(); ++g) {
    for (std::size_t r = 0; r < data[g].size(); ++r) {
      const auto file = std::string(groups[g]) + "_" + std::to_string(r + 1) + ".csv";
      auto& run = data[g][r];
      try {
        run = read(file);
        check(run.period == data[0][0].period && run.inputs == data[0][0].inputs,
              "period or input count differs from v3_1.csv");
      } catch (const std::exception& e) {
        throw std::runtime_error(file + ": " + e.what());
      }
      if (baseline[g] >= 0) {
        const auto& base = data[baseline[g]][r];
        run.deltaResponse = run.response - base.response;
        run.deltaScan = run.scan - base.scan;
      }
    }
  }
  return data;
}

// Use the same statistic for the published CSV and for regression checks.
// Pair by round before taking the median, so run order stays meaningful.
Run summarize(const Group& group) {
  Run total;
  total.period = group.front().period;
  for (const auto& run : group) {
    total.inputs += run.inputs;
    total.missing += run.missing;
    total.late += run.late;
    total.gaps += run.gaps;
    total.stalls += run.stalls;
    total.maxResponse = std::max(total.maxResponse, run.maxResponse);
    total.maxScan = std::max(total.maxScan, run.maxScan);
  }
  auto median = [&](double Run::*field) {
    std::array<double, 5> v{};
    for (std::size_t i = 0; i < v.size(); ++i) v[i] = group[i].*field;
    std::sort(v.begin(), v.end());
    return v[2];
  };
  total.response = median(&Run::response);
  total.scan = median(&Run::scan);
  total.deltaResponse = median(&Run::deltaResponse);
  total.deltaScan = median(&Run::deltaScan);
  return total;
}

void report(const Experiment& data, std::ostream& out) {
  out << "group,round,inputs,period_ms,responses,scan_intervals,missing,late,gaps_over_25ms,"
         "response_p99_ms,scan_p99_ms,response_max_ms,scan_max_ms,worst_response_p99_ms,"
         "worst_scan_p99_ms,paired_baseline,paired_response_p99_delta_ms,paired_scan_p99_delta_ms\n"
      << std::fixed << std::setprecision(3);
  for (std::size_t g = 0; g < data.size(); ++g) {
    const auto& group = data[g];
    auto emit = [&](const Run& run, const std::string& round, bool summary) {
      out << groups[g] << ',' << round << ',' << run.inputs << ',' << run.period / 1000
          << ',' << run.inputs - run.missing << ',' << run.gaps << ',' << run.missing
          << ',' << run.late << ',' << run.stalls << ',' << run.response << ',' << run.scan
          << ',' << run.maxResponse << ',' << run.maxScan << ',';
      if (summary) {
        auto worst = [&](double Run::*field) {
          double value = 0;
          for (const auto& item : group) value = std::max(value, item.*field);
          return value;
        };
        out << worst(&Run::response) << ',' << worst(&Run::scan);
      } else out << ',';
      if (baseline[g] >= 0)
        out << ',' << groups[baseline[g]] << ',' << run.deltaResponse << ',' << run.deltaScan;
      else out << ",,,";
      out << '\n';
    };

    for (std::size_t i = 0; i < group.size(); ++i)
      emit(group[i], std::to_string(i + 1), false);
    emit(summarize(group), "summary", true);
  }
}

bool checkCi(const Experiment& data, const Run& normal, const Run& mixed,
             std::ostream& out) {
  // collect() has already checked that all 25 schedules match.
  const auto& first = data.front().front();
  check(first.inputs == 25 && first.period == 200000, "expected 25 inputs at 5 Hz per round");
  check(normal.inputs == 20 && normal.period == 500000, "normal_2hz.csv requires 20 inputs at 2 Hz");
  check(mixed.inputs == 100 && mixed.period == 200000, "mixed.csv requires 100 inputs at 5 Hz");
  bool passed = true;
  auto deadlines = [&](const std::string& file, const Run& run) {
    if (run.missing || run.late) {
      out << "FAIL " << file << " missing=" << run.missing << " late=" << run.late
          << " (limit 0 for both, deadline 100 ms)\n";
      passed = false;
    }
  };
  auto limit = [&](View group, View name, double ms, int maxMs) {
    // Samples are integral microseconds. Round away subtraction noise at exactly 10 ms.
    const bool ok = std::llround(ms * 1000) <= maxMs * 1000;
    out << (ok ? "PASS " : "FAIL ") << group << ' ' << name << '=' << ms
        << " ms (limit " << maxMs << " ms)\n";
    passed &= ok;
  };
  out << std::fixed << std::setprecision(3);
  // v3 is an immutable reference. Enforce every deadline on the candidate,
  // including the two independent runs, even if a percentile hides an outlier.
  deadlines("normal_2hz.csv", normal);
  deadlines("mixed.csv", mixed);
  for (std::size_t g = 1; g < data.size(); ++g) {
    const auto& group = data[g];
    for (std::size_t i = 0; i < group.size(); ++i)
      deadlines(std::string(groups[g]) + "_" + std::to_string(i + 1) + ".csv", group[i]);
    const auto total = summarize(group);
    limit(groups[g], "median_response_p99", total.response, 60);
    limit(groups[g], "median_scan_p99", total.scan, 15);
    if (baseline[g] >= 0 && View(groups[baseline[g]]) == "control")
      limit(groups[g], "median_paired_response_p99_delta", total.deltaResponse, 10);
  }
  out << (passed ? "PASS" : "FAIL") << " CI replay checks\n";
  return passed;
}

void selfTest() {
  std::ostringstream source;
  source << header << "\r\n";
  for (int i = 0; i <= 100; ++i) {
    const int t = 100000 + i * 200000, d = i == 99 ? 100001 : 100000;
    source << "input," << i << ',' << t << ',';
    if (i == 100) source << ",,missing\n";
    else source << t + d << ',' << d << (i == 99 ? ",late\n" : ",ok\n");
  }
  for (int i = 1; i <= 100; ++i)
    source << "scan," << i << ",," << i * 25000 + (i == 100) << ','
           << 25000 + (i == 100) << ",\n";
  for (int i = 0; i <= 100; ++i) source << "mock_wait," << i << ",,,1000,\n";
  const std::string fixture = source.str();
  auto read = [](const std::string& s) { std::istringstream in(s); return parse(in); };
  const Run run = read(fixture);
  check(run.inputs == 101 && run.response == 100 && run.scan == 25 &&
        run.late == 1 && run.missing == 1 && run.stalls == 1 &&
        run.maxResponse == 100.001 && run.maxScan == 25.001, "nearest rank and thresholds");
  auto reject = [](auto test) {
    try { test(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error("invalid experiment accepted");
  };
  for (auto token : {"kind,", "input,0", ",late", ",,missing", "scan,2", "25001,", "mock_wait,0"}) {
    auto bad = fixture;
    bad.at(bad.find(token)) = 'x';
    reject([&] { read(bad); });
  }
  reject([&] { read(fixture.substr(0, fixture.find("mock_wait"))); });
  reject([&] { collect([&](const std::string& f) {
    Run other = run;
    if (f == "full_5.csv") ++other.inputs;
    return other;
  }); });
  int files = 0;
  const auto data = collect([&](const std::string& f) {
    ++files;
    Run item = run;
    const int i = f[f.size() - 5] - '1';
    constexpr int base[] = {1, 1, 5, 6, 7}, after[] = {2, 3, 4, 8, 8};
    item.response = f.find("v3_") == 0 ? base[i] : after[i];
    return item;
  });
  std::ostringstream out;
  report(data, out);
  const auto text = out.str();
  check(files == 25 && std::count(text.begin(), text.end(), '\n') == 31 &&
        text.find("after,summary,505,200,500,500,5,5,5,4.000,25.000,100.001,25.001,"
                  "8.000,25.000,v3,1.000,0.000\n") != std::string::npos &&
        text.find(",control,0.000,0.000\n") != std::string::npos, "paired medians");

  // Boundary checks and independent failures. Two noisy rounds cannot fail
  // a five-round median, but a single lost or late event must never disappear.
  Run normal, mixed;
  normal.inputs = 20;
  normal.period = 500000;
  mixed.inputs = 100;
  mixed.period = 200000;
  auto candidate = collect([](const std::string& file) {
    Run sample;
    sample.inputs = 25;
    sample.period = 200000;
    sample.scan = 15;
    sample.response = file.find("control_") == 0 ? 50 : 60;
    return sample;
  });
  auto gate = [&] {
    std::ostringstream log;
    return checkCi(candidate, normal, mixed, log);
  };
  check(gate(), "inclusive CI limits");
  candidate[1][0].missing = 1;
  check(!gate(), "undetected missing input");
  candidate[1][0].missing = 0;
  candidate[3][4].late = 1;
  check(!gate(), "undetected late input");
  candidate[3][4].late = 0;
  normal.missing = 1;
  check(!gate(), "2 Hz miss");
  normal.missing = 0;
  mixed.late = 1;
  check(!gate(), "mixed workload deadline");
  mixed.late = 0;
  --mixed.inputs;
  reject(gate);
  ++mixed.inputs;
  auto sustained = [&](Group& group, double Run::*field) {
    const double saved = group[0].*field;
    for (int i = 0; i < 3; ++i) {
      group[i].*field = saved + 0.001;
      check(gate() == (i < 2), "five-round CI median");
    }
    for (auto& item : group) item.*field = saved;
  };
  sustained(candidate[1], &Run::response);
  sustained(candidate[2], &Run::scan);
  sustained(candidate[3], &Run::deltaResponse);
  sustained(candidate[4], &Run::deltaResponse);
}
}  // namespace

int main(int argc, char** argv) {
  const bool gate = argc == 3 && View(argv[1]) == "--check";
  if (!gate && (argc != 2 || View(argv[1]) == "--check")) {
    std::cerr << "Usage: team12_replay_report [--check] DIRECTORY | --self-test\n";
    return 2;
  }
  try {
    if (View(argv[1]) == "--self-test") selfTest();
    else {
      const std::filesystem::path dir(argv[gate ? 2 : 1]);
      auto load = [&](const std::string& file) {
        std::ifstream in(dir / file);
        check(in.is_open(), "cannot open replay");
        return parse(in);
      };
      const auto data = collect(load);
      if (gate) {
        auto standalone = [&](const std::string& file) {
          try { return load(file); }
          catch (const std::exception& e) { throw std::runtime_error(file + ": " + e.what()); }
        };
        const auto normal = standalone("normal_2hz.csv");
        const auto mixed = standalone("mixed.csv");
        const bool passed = checkCi(data, normal, mixed, std::cout);
        check(bool(std::cout.flush()), "check output write failed");
        return passed ? 0 : 3;
      }
      report(data, std::cout);
      check(bool(std::cout.flush()), "summary write failed");
    }
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
