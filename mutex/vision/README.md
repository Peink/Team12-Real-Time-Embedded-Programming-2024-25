# Local face detection and offline pair verification

Both applications use C++17. They are separate from the smart lock and
never produce a door, enrollment or deletion event. The preview runs only
when launched. It neither records faces nor performs identity matching.
The existing camera publisher and alarm capture policy are unchanged.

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
directory with the corresponding verified files. Model tests require
both weights. No weights, images or templates belong in Git.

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

## Preview

Run `"$bin/team12_face_view" "$yn"` on the same host as the video publisher.
This subscriber consumes the latest packet on loopback port 5557. It
does not open a second camera. It accepts either wire length, pairs every
box with its source image and expires the result after 500 ms. The display
reports faces, sequence, time since local receipt and recent preview FPS.
That duration excludes capture and transport. Detection is capped at 5 Hz
and uses one OpenCV thread. Old frames can be dropped. Stop the preview
to remove its load. The lock does not depend on it.

Use `QT_QPA_PLATFORM=offscreen "$bin/team12_face_view" "$yn" --self-test`
only on an isolated host with a free port 5557. The test binds a synthetic
loopback publisher before subscribing. It never falls back to a live stream.

## Compare locally

Use only consented images, kept outside the checkout. Declare the claimed
reference explicitly. No gallery search or automatic enrollment is provided.
Select a finite cosine threshold in [-1, 1] on a separate calibration set
and freeze it before the evaluation. There is no default acceptance threshold.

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
| 3 | Acquisition failed or batch with no scores |
| 4 | Model or execution error |

## Interpreting the tests

CI validates the two model forward paths using synthetic inputs, including
landmark alignment on a deterministic texture. It checks that blank images
do not become successful comparisons. This checks integration, not biometric
accuracy. The paced workload repeats a synthetic moving rectangle while
another process runs the real keyboard code with simulated GPIO. A readiness
file after model warm-up gates replay. The load continues until the paired
replay signals completion. Its CPU time is separate from the replay process.
The reported inference rate uses the measured interval including pacing. Its
latency excludes Qt rendering, video transport and a physical camera.
Compare the paired control and vision CSVs on the same runner. For a board
test also record full camera FPS, frame age, dropped detections, temperature,
CPU and keyboard deadlines under the same video feed.
