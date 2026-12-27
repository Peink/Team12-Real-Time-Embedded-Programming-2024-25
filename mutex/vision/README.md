# Local face preview and one-to-one verification

The standalone C++17 viewer starts in detection mode. It performs a local
one-to-one comparison only when launched with an explicit reference,
SFace model and threshold. No gallery search, enrollment, deletion, door
control or automatic restart of verification is available. The viewer never
writes images or face templates. The separate alarm capture application
retains its existing policy.

## Build

Install the development packages in the root README. Use OpenCV 4.5.4+
with objdetect and DNN. Qt 5.15 Widgets, libzmq and cppzmq are required
only for the preview. To build only the offline tool add
`-DTEAM12_FACE_VIEW=OFF`. Configure from the repository root.

```sh
cmake -S mutex -B mutex/build/face -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_DEVICE=OFF -DTEAM12_BUILD_VISION=ON -DTEAM12_FETCH_MODELS=ON
cmake --build mutex/build/face -j2
ctest --test-dir mutex/build/face -R '^face_' --output-on-failure
```

The explicit fetch option downloads pinned [YuNet](https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet)
and [SFace](https://github.com/opencv/opencv_zoo/tree/main/models/face_recognition_sface)
weights from OpenCV Zoo and verifies SHA-256 against the upstream LFS
pointers. Review each model's license before distribution. To build without
network access omit the fetch option and set `TEAM12_MODEL_DIR` to a
directory with the corresponding verified files. The full test suite requires both weights. No weights, images or templates belong in Git.

| OpenCV | Detector filename |
|---|---|
| 4.5.4 through 4.7 | face_detection_yunet_2022mar.onnx |
| 4.8 and newer 4.x | face_detection_yunet_2023mar.onnx |

Both use `face_recognition_sface_2021dec.onnx`. Set the following paths
for the examples, adjusting the detector name to the installed version.

```sh
bin=mutex/build/face/vision
yn="$bin/models/face_detection_yunet_2022mar.onnx"
sf="$bin/models/face_recognition_sface_2021dec.onnx"
```

## Detection preview

Run `"$bin/team12_face_view" "$yn"` on the camera publisher's host.
Only the loopback subscriber at `tcp://127.0.0.1:5557` is used. The viewer
never opens a camera. Both the compact and legacy RGB888 packets use the
local receipt time for age. With `TEAM12_VIDEO_FORMAT=timed` on the publisher,
the age starts at successful V4L2 dequeue on that same host and boot.
Exposure time is outside this measurement. The display identifies the
timing source and shows the original frame, its own boxes, count, frame
sequence, processing time, observed preview FPS and current sampling limit.

The receiver and worker each retain one pending item. Frames aged 500 ms or
more are discarded. The display clears stale results on its 25 ms refresh.
The normal limit is 5 Hz on one OpenCV thread. Two consecutive processing
times of at least 180 ms lower the limit to 2.5 Hz. Five consecutive times
at or below 140 ms restore 5 Hz. At shutdown the process prints aggregate
counts of malformed packets, pending frames replaced, results replaced,
expiry by stage and frames displayed. Processing p50, p95 and p99 cover
the most recent 256 inference attempts or fewer. Separate p95 counters cover
YuNet, successful comparison processing, timed dequeue to receiver, and
delivery to the UI by clock source. Missing timing samples are reported
as -1. UI delivery excludes physical display refresh. These counters cannot see
packets dropped upstream or conflated inside ZeroMQ. The 50 ms receive
timeout allows idle shutdown. An active inference finishes before exit.

Run the following self-test only on an isolated host with port 5557 free.
It binds its own publisher first and fails if the port is occupied. The
test exercises synthetic colored images, both older formats, timed packets,
sequence rollover, stale input and shutdown.

```sh
QT_QPA_PLATFORM=offscreen "$bin/team12_face_view" "$yn" --self-test
```

### Input priority in local timed mode

The publisher flags local timed frames for one second after a valid key
waits more than 100 ms in the dispatch queue or that queue overflows.
The worker discards pending and in-flight results, pauses inference on
flagged frames and clears previous votes. The GUI clears old status.
Newer, unflagged frames can restart processing within the original session
deadline. This is one-way advice and does not stop video delivery.
`pressure_frames` counts received fresh hints. A dropped packet may hide a
hint and multiple hints may refer to one event. Compact and legacy video
carry no such signal. The two additional metadata bytes in timed v2
carry a flag and an error check, with no key or participant information.

## Optional live comparison

Use a consenting participant's local reference on a private display.
Keep the file outside the checkout. Command arguments, including the
reference path, may be visible in the shell history and process list.
Choose a finite cosine threshold greater than zero and at most one.
There is no default. Use the calibration procedure below before interpreting
results. No scores, participant names or per-frame decisions are logged.

```sh
"$bin/team12_face_view" "$yn" --verify "$sf" "$reference" "$threshold" \
  --session-seconds 60
```

A session lasts 60 seconds by default. An explicit limit must be an integer
from 1 to 300 seconds. On expiry the UI returns to detection, clears the
vote history and releases the reference and matcher. The worker checks the
deadline even without incoming frames. Restart explicitly to begin a new
session. A missing, unreadable or unusable reference stops startup.

The reference and each probe must contain exactly one face, fully inside
the frame, at least 80 pixels on each side, with five usable landmarks.
The 96 × 96 grayscale crop must have mean brightness in [40, 215] and
Laplacian variance of at least 40. These are starting heuristics for image
quality. The UI explains which check failed. A rejected image, no face,
multiple faces, a gap of at least 500 ms, a repeated or restarted frame
sequence, or a change between timed and untimed packets clears accumulated
evidence. The legacy 16-bit sequence may wrap normally.

A new track starts when overlap with the prior face box falls below
0.30 intersection over union, or when similarity to the first probe in
the track falls below the selected threshold. Tracking is heuristic.
A result needs five usable samples in one track. A match requires at
least three of those five scores at or above the threshold. Each new
sample replaces the oldest vote. The match is an on-screen experiment.
The system does not test liveness or resist presentation attacks. Do not
use this result for access control.

## Calibrate and evaluate locally

Use separate participants for calibration and held-out evaluation. For each
participant use independent capture sessions for reference and probe.
Create the TSV manifests described below. The following commands use the
same per-image quality checks as live verification.

```sh
"$bin/team12_face_verify" calibrate "$yn" "$sf" "$calibration" > "$private_dir/roc.tsv"
"$bin/team12_face_verify" evaluate-quality "$yn" "$sf" "$threshold" "$held_out"
```

The calibration table sweeps thresholds 0.01 through 1.00 in steps of
0.01. It contains aggregate false-positive, true-positive and false-reject
rates, both scored denominators and acquisition failures. Standard error
reports the approximate equal error rate interpolated between grid points,
or NA if the grid misses the crossover. Both classes need
at least one scored pair. Select a threshold on the calibration set and
freeze it before evaluating the holdout. These are pair-level rates.
Measure whole-session outcomes independently before drawing conclusions
about the five-sample rule.

The original `compare` and `evaluate` commands preserve their single-face
checks and finite [-1, 1] threshold range. They omit the new crop quality
filters for compatibility.

```sh
"$bin/team12_face_verify" compare "$yn" "$sf" "$threshold" "$reference" "$probe"
"$bin/team12_face_verify" evaluate "$yn" "$sf" "$threshold" "$manifest"
```

The manifest is UTF-8 TSV with exactly three tab-separated columns.
Relative paths are resolved next to the manifest. Use unrelated identities
for calibration and held-out evaluation and different sessions for enrollment
and probes. Never use adjacent frames as independent subjects.

```text
label	left	right
same	reference/a.png	probe/a.png
different	reference/a.png	probe/b.png
```

Each image must yield exactly one usable face. The program aligns the
landmarks and compares SFace features in memory. A score equal to the
threshold counts as a match. There is no persistence of embeddings. Reports
separate acquisition failures from scored impostor and genuine trials.
False accepts divide by scored different-person pairs, false rejects by
scored same-person pairs. Zero denominators produce NA. Report subject
counts, independent sessions, capture conditions and uncertainty alongside
these ratios. Presentation attacks and liveness are outside this experiment.

| Exit | Meaning |
|---|---|
| 0 | Match or batch with at least one score |
| 1 | Pair did not match |
| 2 | Invalid arguments or invalid manifest |
| 3 | Acquisition failed, no scored pairs or calibration missing a class |
| 4 | Model or execution error |

## Interpreting the tests

Tests cover the quality reasons, expiry, track changes, five-sample voting,
threshold boundaries, overload recovery and ROC counts. With both models,
CI exercises the SFace path with supplied landmarks on synthetic texture
and a Qt loopback with YuNet on solid colors. It checks that blank images
do not become successful comparisons. Biometric accuracy still requires
independent consented samples. The paced workload repeats a synthetic moving
rectangle while
another process runs the real keyboard code with simulated GPIO. A readiness
file after model warm-up gates replay. The load continues until the paired
replay signals completion. Its CPU time is separate from the replay process.
The reported inference rate uses the measured interval including pacing. Its
latency excludes Qt rendering, video transport and a physical camera.
With `--with-sface` after the workload marker, a separate synthetic
texture with supplied landmarks drives SFace each iteration, independent
of the rectangle detection. Compare control, detection and dual-model
CSVs on the same runner. For a board
test also record full camera FPS, frame age, dropped detections, temperature,
CPU and keyboard deadlines under the same video feed.
