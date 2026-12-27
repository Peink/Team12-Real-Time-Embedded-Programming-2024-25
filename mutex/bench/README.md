# Wall-clock replay on Linux

The two targets compile **one** driver against either the original device
sources or their current replacements. They use the real scanner, keypad
state machine, dispatcher and Echo module. GPIO calls are in-memory fakes.
The echo input remains low. No physical GPIO, PIN, audio, camera or sensor
is required. The target does not send fingerprint commands.

From a checkout with the dependencies in the root README and the historical
commit available locally, use a fresh directory for each experiment.

```sh
git worktree add --detach ../r2-baseline 4343b47aeaa6c4d0e770aa4f6e7e4c0354d5b585
cmake -S mutex -B mutex/build/arm -DCMAKE_BUILD_TYPE=Release \
  -DTEAM12_BASELINE="$PWD/../r2-baseline/mutex"
cmake --build mutex/build/arm -j2 --target replay_before replay_after
mutex/build/arm/bench/replay_before A0.csv 50 200 0 1000
mutex/build/arm/bench/replay_before A.csv 50 200 1 1000
mutex/build/arm/bench/replay_after B.csv 50 200 1 1000
ctest --test-dir mutex/build/arm -V -R 'video_packet|finger_runtime'
```

Arguments are CSV path, count, period in milliseconds, scan tracing (0 or
1), and startup settling time in milliseconds. A0 disables scan logging but
retains the external observer. Inputs alternate between two synthetic digit
keys. Each closure lasts 100 ms, independently of scanner progress. Never
substitute a real lock for these fakes. Run the two revisions in alternating
order to reduce drift. Use 500 ms for 2 Hz, 200 ms for 5 Hz. For the full
5 Hz profile use 3000 inputs and 60000 ms settling per run, five paired
runs on the same hardware. For 2 Hz use 2000 inputs per run. CI runs a
shorter smoke profile and uploads the traces. Timing is observational,
not a scheduling guarantee.

Each input is matched once to its expected key in the interval from its
scheduled release to the next scheduled release. Unmatched or duplicate
responses are reported separately. The observer runs after the keyboard
callback and before Echo. Elapsed time therefore includes debounce and
dispatch but excludes the physical sound. Responses over 100 ms are late.
The deadline miss fraction is (missing + late) / scheduled. Report loss
alongside nearest-rank percentiles of completed samples. Scan intervals
measure the time between first-row requests. The mock also times first-row
waits requested for up to 1 ms. Inspect this distribution before comparing
platforms. A slow host timer can make a 100 ms closure too short for three
complete samples. A missing percentile is -1.
CPU is process CPU time divided by elapsed time. One fully occupied core
is 100 percent. It includes the fake GPIO and both workers. A constant-low
input deliberately exercises the old no-echo loop.

The packet test compares two builders in memory. The pseudo-terminal test
compares the same three command frames and exercises verification, busy
admission, interrupted operations and failures. Neither test measures camera
throughput, UART wire speed, biometric accuracy or user response time.

For a hardware acceptance report record compiler, flags, kernel, CPU
governor, Pi model, thermal throttling, sensor calibration and video load.
Use independent electrical probes for contact release and buzzer onset.
Track per-thread CPU, queue peaks, RSS, frame drops, disconnect recovery,
and the worst run as well as the median. Repeat the mixed workload for two
hours. Keep separate logs for simulated and physical tests. Real database
erasure must never be part of the replay.
