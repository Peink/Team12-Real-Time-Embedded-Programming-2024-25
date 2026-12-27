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

## Board instrumentation

Rebuild all device modules before testing. This guide distinguishes a replay
with fake GPIO from a later physical bench test. The device build requires
libgpiod 1.x. Confirm GPIO chip labels and line ownership, camera formats,
serial device, kernel, CPU governor, power supply and cooling on the target.
Keep private inputs outside the checkout. Use an isolated rig with no live
lock actuator or reader database attached. Do not exercise erase operations.

### Paired release comparison without peripherals

Build the **same** replay driver against the tagged baseline and the candidate.

```sh
git worktree add --detach ../r3-baseline d1968bdf3b1a852ad176dd473cd1603000e83958
cmake -S mutex -B mutex/build/arm -DCMAKE_BUILD_TYPE=Release \
  -DTEAM12_V3="$PWD/../r3-baseline/mutex"
cmake --build mutex/build/arm -j2 --target replay_v3 replay_after team12_trace_report team12_monitor
bin=mutex/build/arm
"$bin"/bench/replay_v3 v3.csv 25 200 1 1000
"$bin"/bench/replay_after after.csv 25 200 1 1000
TEAM12_TIMING_CSV=runtime.csv "$bin"/bench/replay_after instrumented.csv 25 200 1 1000
"$bin"/team12_trace_report runtime.csv > stages.csv
TEAM12_REPLAY_CPU=first "$bin"/bench/replay_after affinity.csv 25 200 1 1000
```

Use a fresh output directory per run. A 5 Hz smoke run lasts about five
seconds. For the full comparison follow the repetition counts above.
To measure instrumentation cost, compare the same revision with external
scan tracing fixed and only the internal recorder switched on or off.
Use P99.9 only with enough observations. Include loss and late counts.

The optional replay-only scanner affinity can be an allowed CPU index or
`first`. With no override the OS chooses. On an isolated Linux test bench
with existing permission, `TEAM12_REPLAY_POLICY=rr` or `fifo` requests the
lowest priority in that class and caps uninterrupted real-time CPU use at
50 ms. Use an external timeout. Invalid configuration or scheduling failure
invalidates the run. Do not elevate the application. CI exercises default
and affinity modes. These variables cannot change the production lock.

### Timing sources and counters

- `TEAM12_TIMING_CSV` enables a preallocated 1,048,576-slot recorder.
  Without this variable no recorder is allocated. Request a new file in a
  private directory. Stop normally with SIGTERM or SIGINT for an export
  after all producers join. No key values, PINs, frames or features are logged.
  An existing file cannot be overwritten. Keep timing data private.
- Each sample contains stage, anonymous event ID, monotonic start and end in
  microseconds, queue depth and a loss field. Zero ID is uncorrelated.
  Scan intervals use consecutive scan starts. Debounce starts at the first
  observed fully idle scan completion. Queue ends at dispatch. Callback
  includes the synchronous chain. Drive ends at the GPIO call return.
  The report joins feedback requests and drive calls by event ID, counts
  coalesced and suppressed requests separately and rejects incomplete or
  truncated traces. The last summary field counts recorder drops.
- For an independent analyzer, supply CSV with header `release_us,buzzer_us`
  and one row per isolated release in increasing time order. Leave the
  second column empty for a missing edge. Both timestamps must use the same
  external clock. Run `team12_trace_report` on this file separately.
  Allow the 500 ms ordinary feedback pulse to finish before the next
  isolated input. A logic edge measures electrical drive, not audible sound.
  Use an independent probe for acoustics. Do not subtract timestamps from
  unrelated clocks.
- Run `team12_monitor PID 7201 1000 > system.csv` against a process already
  running for a two-hour trial. Repeat for the vision process. Output
  includes CPU percentage per process and thread (one core is 100%),
  process RSS in KiB, thermal zone 0 in millidegrees and CPU 0 frequency in
  kHz. Verify the zone type. Missing counters and first CPU samples are NA.
  Record Pi throttling flags before and after each run. Process exit or PID
  reuse invalidates an unfinished run. The monitor is a separate process.
