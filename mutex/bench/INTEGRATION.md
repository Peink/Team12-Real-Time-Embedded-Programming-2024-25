# Reproducing the software experiment

Use the CI workflow on Ubuntu 24.04 x86-64 and ARM64, or follow the
[build guide](../../README.md#build-and-test), [replay guide](README.md)
and [model setup](../vision/README.md). Enable tests, use Release builds,
and rebuild both applications and all device libraries together. No
physical reader, camera, face samples or GPIO privileges are required.
The pinned control is v3.0.0 at d1968bdf3b1a852ad176dd473cd1603000e83958.
Each architecture runs in its own environment. Do not compare absolute
times across runners as if they came from one machine.

| Group | Runtime | Extra process |
| --- | --- | --- |
| v3 | Tagged baseline | None |
| after | Candidate | None |
| control | Candidate, second series | None |
| vision | Candidate | Warm YuNet forward pass on a moving shape |
| full | Candidate | YuNet plus SFace on a known synthetic texture |

Each condition gets five runs of 25 simulated closures held for 100 ms
at 5 Hz. The first pair alternates order. The second series rotates the
three conditions. Each model worker warms up, signals readiness, targets
5 Hz and remains alive until its paired run has finished. The second
model runs independently of YuNet detections to guarantee nonzero work.
A 25-sample P99 is that run's maximum. Report misses and late responses
alongside the timing percentiles. Do not extrapolate to worst-case bounds.

Additional checks include a 2 Hz run, scanner affinity, requested RR/FIFO
when allowed, instrumentation, untraced controls and a 100-input replay
alongside repeated pseudoterminal, simulated camera and buzzer tests. The
last test samples the replay process separately. Those concurrent jobs
generate intermittent load, not a single connected device. Offscreen Qt
loopback validates display, stale-data removal and recovery separately.
Inspect CI logs for scheduling permissions, actual model rates, CPU use
and unexpected events. Retrieve `replay-ubuntu-24.04` or
`replay-ubuntu-24.04-arm` from the matching Actions run for raw CSV files.

### Five-round replay summary

Run `team12_replay_report --self-test`, then
`team12_replay_report measurements > summary.csv`. The report opens only
`v3_N.csv`, `after_N.csv`, `control_N.csv`, `vision_N.csv` and `full_N.csv`
for N = 1 through 5. Keep matching round numbers across conditions. The tool
ignores extra files such as no-trace runs. Use successful, traced keypad
replays with the same period and input count (at least two) for all 25 files.

Each numbered row reports nearest-rank P99 and maximum in milliseconds for
the release-to-observer interval and the gap between scan starts. Missing
responses have no latency. Late responses (>100 ms) remain in the distribution.
`gaps_over_25ms` counts gaps strictly over 25 ms. A `summary` row sums counts,
reports median round P99 in each P99 column, and shows both the worst round
P99 and the maximum individual measurement. Paired differences subtract the
same round of v3 from after, and control from vision or full. Summary deltas
are medians of those five differences. Positive deltas indicate slower timing.

Exit 2 indicates incorrect usage. Exit 1 indicates a failed self-test, an
input problem or an output error. The entire dataset is checked before any
output. Keep the original replay exit codes and logs. These CSVs lack a final
record count or unexpected-event counter, so a valid-looking partial file
or a failed producer cannot always be detected from the CSV alone.

### CI replay checks

Use `team12_replay_report --check measurements` to enforce the v3.1.1
software checks. The default report command still writes the same CSV
and allows analysis of failed runs. Use one directory per architecture.

The check requires the 25 paired files above with 25 inputs each at 5 Hz,
`normal_2hz.csv` with 20 inputs at 2 Hz and `mixed.csv` with 100 inputs
at 5 Hz. The v3 group is a historical reference only.

| Check | Applied to | Passing value |
| --- | --- | --- |
| Missing responses and responses over 100 ms | Every candidate round, normal and mixed | Zero of each |
| Median of five response P99 values | after, control, vision and full separately | ≤ 60 ms |
| Median of five scan interval P99 values | Same four groups | ≤ 15 ms |
| Median of five differences in response P99 | vision minus control, full minus control, paired by round | ≤ 10 ms |

Five rounds tolerate two noisy percentile measurements. A single miss or
response over 100 ms still fails the check. Exit 0 means all checks passed,
1 means invalid input or an I/O error, 2 means incorrect usage and 3 means
a regression. The workflow retains the CSVs and the check log on regression.
These measurements cover simulated input to the software observer. Verify
electrical feedback independently on the board.

## Later acceptance on an isolated Raspberry Pi 5

Record Git SHA, OS, kernel, scheduling policy, board revision, power and
cooling, governor, libgpiod 1.x, OpenCV version, verified model hashes,
camera format and capture FPS. Secure the test directory and do not use
production credentials, fingerprint storage or an attached lock actuator.
Check all paths and calibrate the distance threshold before enabling sensors.
Preserve the original card or disk image for rollback.

1. Compare a cold start, idle, 2 Hz and 5 Hz inputs, then serial traffic,
   video streaming, detection and complete comparison. Alternate the two
   builds on the same board. Use 60 s settling and five rounds of 2,000
   inputs at 2 Hz and 3,000 inputs at 5 Hz. Keep external probe traces
   independent of internal timestamps. Measure isolated feedback separately.
2. Check stuck-high and missing echoes, a calibrated near/far transition,
   and alarm priority during simulated warnings. Check camera loss and
   recovery 20 times in each of three rounds. Verify receipt and storage
   independently of successful sends. Never test an actual database erase.
3. Exercise the simultaneous workload for at least two hours. Record CPU,
   queue peak, RSS, frequency, temperature, throttling flags, drop counters,
   disconnects, worst delays and process exits. Compare steady-state RSS
   windows after warm-up. Repeat inversions or regressions on the same rig.
4. For biometric studies use consented samples in independent sessions
   and separate identities for calibration and evaluation. Freeze the
   threshold before evaluation. Record light, distance, angle, glasses,
   subject counts, pair counts, session outcomes and uncertainty. Retain
   only aggregate results for sharing. Synthetic CI cannot evaluate accuracy.

Suggested targets for a future board report are scan p99 at most 15 ms,
software response p99 at most 60 ms, isolated release-to-drive p99 at
most 100 ms, no normal-load misses, at most 0.1% late responses, and
paired p99 increase at most 10 ms with vision. Examine camera recovery
over 5 s, sustained throttling and RSS growth above 5%. These are test
objectives, not certified limits. If a run fails, preserve the traces,
disable the optional viewer, and recheck against the tagged build.
