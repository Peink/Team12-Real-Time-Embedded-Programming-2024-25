# Smart Lock System  
ENG5220: Real Time Embedded Programming (2024-25) Group 12 Project

**Team 12**:  
[Peining Liu (2615219L)](https://github.com/Peink), [Hao Zhang (3028132Z)](https://github.com/Hao2777-dot),  
[Mengyang He (3030975H)](https://github.com/MengyangHe666), [Hao Sun (2955851S)](https://github.com/HaoSun-666),  
[Chengyi Lyu (2960858L)](https://github.com/UOGLyucy)


  <img 
    src="https://github.com/user-attachments/assets/1f0445d5-08b7-437e-8585-058f80ac4d8c" 
    alt="Github" 
    width="20"
  />
**GitHub**: [Team12-Real-Time-Embedded-Programming-2024-25](https://github.com/Peink/Team12-Real-Time-Embedded-Programming-2024-25)  


  <img 
    src="https://github.com/user-attachments/assets/0add5f06-649c-413e-aa76-046fde2687fd" 
    alt="Instagram" 
    width="20"
  />
**Instagram**:[uogrtep.t12.2025](https://www.instagram.com/uogrtep.t12.2025/) 


---

## 🚀 Project Overview  
A multi-factor authentication smart lock system combining **Live video streaming**, **fingerprint scanning**, and **password verification** for enhanced security. Integrated with remote monitoring, data logging, and real-time alarms, this system is designed for versatile applications in home, office, and industrial environments.  

**Developed using:** C++, Raspberry Pi GPIO, LAN-based communication，[OpenCV](https://opencv.org), etc.

---

## 🌟 Key Features
 
### 🔒 Authentication Methods  
- **Live video streaming**  
  - Infrared distance camera module for accurate detection and monite remote environment.
- **Fingerprint Lock**  
  - Fingerprint sensor module for biometric verification.  
- **Password Lock**  
  - Matrix button input for numeric key matching.  

### 📡 Remote Monitoring and Local Control
- Real-time data collection and time-stamped logging.  
- Remote alarm system (buzzer integration, screen display, and the LAN updates).  
- Optional local release and timed relock with an external single-line lock driver.

### 🛠️ Hardware Design  
- Custom 3D-printed enclosure for durability and compactness.  
- Integration of sensors, actuators, and embedded modules.  

---

### 🖥️ Sensors, Hardware & Software  
- **Sensors**: Infrared camera, fingerprint sensor, matrix buttons.  
- **Actuators** include a buzzer and an optional external energize-to-release lock driver.
- **Software**: Real-time embedded programming for multi-factor authentication and data handling.  

---
## 📌 System Architecture

### **Hardware Components**
- **Raspberry Pi 5** – Central processing unit
- **Infrared Sensors** – Detect distence and monite remote environment
- **Buzzer** – Alerts strangers who stay longtime
- **Camera Module** – Provides live surveillance
- **LAN Interface** – Transmits real-time alerts to connected client applications or website

### **Software Components**
- **Multithreading System**: Manages events in real-time


## ✨ Practicality & Innovation  

### ✅ Practicality  
- **Multi-factor authentication** for robust security.  
- Remote monitoring and alarm system for real-time alerts.  
- Versatile deployment in diverse environments.  
- Data recording for audit and analysis.  

### 💡 Innovation  
- **Real-time remote detection** and logging capabilities.  
- Hybrid authentication combining biometrics, passwords, and hardware control.  
- Open-source design for customization and scalability.  
---
## 🛠️ How It Works
1. Sensors collect data (like facical, fingerprint,etc) via GPIO.
2. Judge the data is compare with the datas already inside the system, if it's match open lock.
3. Event handlers perform multiple tasks:
   - **Display alert messages on screen**
   - **Trigger a buzzer alarm**
   - **Start live video surveillance (if enabled)**
4. The system operates autonomously with minimal latency
---

## 📦 System Architecture
![image](https://github.com/Peink/Team12-Real-Time-Embedded-Programming-2024-25/blob/b53808e9a5147778e73d4eec3dc0ec9753393fea/Project%20Ducument/pic/%E5%9B%BE%E7%89%871.png)

The executable links four shared libraries whose nodes derive from
`mutexNode`. The fingerprint library also links a serial transport library.

- `keyboard` — Key detection and password handling module  
- `Echo` — Ultrasonic sensor and buzzer management module  
- `finger` — Fingerprint recognition module  
- `camera` — Camera capture and monitoring module  

---

## 🔁 Event & Callback System

Callbacks are used both in the main runtime framework and within each module.

Each module registers its internal events via the `eventInterface`. These events are monitored using the `hasEvent` method. When an event is detected (e.g., GPIO input, serial data reception, ultrasonic distance measurement), a corresponding callback is triggered to handle the logic.

For example:
- A GPIO pin detects a key press
- A fingerprint is recognized
- An object is detected nearby via ultrasonic

Once data is captured, the `eventLoop` method of `mutexNode` is called, which sequentially invokes the `hasEventCallback` interface of each module to handle events accordingly.

### 🔄 Cross-Module Interaction

- The `keyboard` module detects a button press and triggers a fingerprint check via the `finger` module.
- When the ultrasonic sensor detects that an object is too close, it forwards the event through `eventLoop` to the `camera` module.
- The `camera` module then notifies the Qt-based UI to save the current frame for security monitoring.
- The data from `camera`  communicates with `aiView` compiled by QT through the "Publish-Subscribe" model of the zmq multithreaded network library, generating `aiView_Data`, to show video stream or capture image in certain cage.
---

## Build and test

The device software and automated tests use C++17. Run the commands below
from the repository root after cloning. The Qt viewer is a separate program.

### Portable tests

A C++17 compiler and CMake 3.16+ are enough to exercise event dispatch,
startup order, simulated fingerprint replies, keypad state transitions,
matrix debounce, speech scheduling, capture timing and replay checks.
Linux also runs storage fault tests in a temporary directory
using a linker with GNU `--wrap` support. Tests use synthetic PINs only.

```sh
cmake -S mutex -B mutex/build/tests -DBUILD_DEVICE=OFF -DBUILD_TESTING=ON
cmake --build mutex/build/tests
(cd mutex/build/tests && ctest --output-on-failure)
```

On Linux, `make -C mutex test` runs the same steps.

### Linux device build

Use a Linux distribution with libgpiod **1.x**, OpenCV 4, ZeroMQ and the
cppzmq headers. The kernel interfaces are Linux-specific. The `arm` target
keeps the original command name and uses the native compiler. Build on a
Raspberry Pi for an ARM binary. An x86-64 build checks compilation and
linking but cannot validate the Pi peripherals.

```sh
sudo apt-get update
sudo make -C mutex depends
make -C mutex arm
(cd mutex/build/arm && ctest --output-on-failure)
make -C mutex install PREFIX="$PWD/mutex/build/stage"
```

Only the package installation needs elevated permissions. The final command
stages the executable in `bin/` and the five shared libraries under
`lib*/team12-mutex/` within the selected prefix. Linux tests add a binary
serial loopback using a pseudo-terminal, simulated GPIO scans, warning pulses
and keypad event routing. The tests never call the fingerprint hardware.
Neither building nor testing starts the lock. Use `JOBS=1` on a
memory-constrained board, or `BUILD_TYPE=Debug`
for a debug build. `make -C mutex clean` removes the arm and test build
directories. It leaves staged or installed files intact.

### Qt viewer on Linux

With the Qt 5 development packages installed by the dependency step, build
in a separate directory to regenerate Qt sources and the Makefile.

```sh
mkdir -p aiView/build
(cd aiView/build && qmake ../aiView.pro && make -j2)
```

The viewer executable is `aiView/build/aiView`. Set `TEAM12_VIDEO_HOST`
to the device address before a bench test. Video uses port 5557 and capture
requests use 5558. Use Qt 5.15. Test the viewer without an external camera
using `QT_QPA_PLATFORM=offscreen aiView/build/aiView --self-test`.

### v4.0.0 local authorization and timed relock

Physical lock output is **off by default**. Rebuild the program and its
modules together. Only the local PIN and fingerprint verifiers feed the
access controller. The camera, face preview, mobile viewer and notification
socket have no authority to release the lock. The v3.2.1 verification result
messages continue to report the individual factor outcome. A successful
voice prompt or a successful factor alone does not confirm a release.

| Setting | Behavior |
| --- | --- |
| `TEAM12_LOCK_MODE` | `off` preserves the original behavior. `simulate` uses an in-memory lock output. `gpio` uses the configured libgpiod 1.x output. |
| `TEAM12_LOCK_POLICY` | `either` (default), `pin`, `finger` or `both`. For `both`, enter the correct PIN, then start and complete a fresh fingerprint check within 15 seconds. |
| `TEAM12_LOCK_HOLD_MS` | 100–10000 ms from the grant. The simulation defaults to 3000 ms. The GPIO backend requires an explicit value. |
| `TEAM12_LOCK_LINE` and `TEAM12_LOCK_ACTIVE` | Required in GPIO mode. Use the verified line offset and `high` or `low` for the external driver's release command. There is no default assignment. |
| `TEAM12_ACCESS_CSV` | Optional new path for a private trace of grants and output writes. Normal shutdown saves up to 60,000 rows. An overflow invalidates the trace. |

Rejection, cancellation, administrative operations, expired factors and
invalid scans clear pending authorization. Enrolling or erasing fingerprints
and changing the PIN still use the original management PIN checks. These
operations never grant access. The policy combines factors at the device
level and does not establish that two factors belong to the same person.

A single worker controls the output. Repeated successes during the release
interval are discarded. A grant delayed more than 100 ms before dispatch
is dropped. Shutdown attempts to restore the inactive level before waiting
for the sensor workers. A write error blocks further grants until restart.
Inspect the actual output and mechanism after a fault.

Only use an isolated test setup with a compatible external driver that
returns to its inactive state without a release signal. The GPIO pin is
not a motor power source. Verify the chip mapping, power interface,
inactive bias, independent hardware timeout and emergency egress before
connecting a lock. Software timers cannot enforce a hard cutoff after
process failure. Linux may release control of the line on process exit.
See the [Raspberry Pi GPIO guidance](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#gpio)
and [Linux line lifetime](https://docs.kernel.org/userspace-api/gpio/gpio-v2-get-line-ioctl.html).

Use the [bench procedure and offline analyzer](mutex/bench/ACCESS.md) for
the 100-cycle hardware-free test and separate physical measurements.
The main program in simulation mode still starts the other device modules.
For a completely hardware-free test, run the portable CTest targets.

### v3.2.1 mobile alarm history and Web Push

Rebuild the lock and its modules together. Existing v3.2.0 viewer credentials
and certificates still work. Update the [mobile dependencies](mobile/README.md)
and use `serve --alerts` for local photos, history and in-page alerts.
Plain `serve` keeps live-only operation. For optional background notifications
use `serve --push-contact mailto:admin@example.org` with a real operator
contact, then opt in on the phone. The browser's push service requires
internet access. Photos and video stay on the LAN.

The Pi keeps up to 100 events for seven days. A proximity capture or three
failed PIN or fingerprint checks of the same type within 60 seconds create
one record. Only the repeated failures trigger Web Push. These events
describe verification outcomes and cannot establish that the door opened.
The lock sends four possible result codes over a nonblocking local socket.
Keep both processes under the same user. See the [upgrade and privacy
instructions](mobile/README.md) for custom state paths and retention.

### v3.2.0 mobile live view

Open the door camera in a phone browser on the same private Wi-Fi.
The optional [LAN viewer and setup guide](mobile/README.md) covers pairing,
HTTPS, fullscreen viewing, JPEG downloads and the browser tests.
Run it on the Pi alongside the existing lock. Keep the video publisher on
loopback. Only the new HTTPS listener needs to be reachable by the phone.
The viewer is read-only, has its own password, and never opens the camera
or handles the lock PIN. The existing Qt and OpenCV viewers still work
independently. The C++ build has no new dependency.

### v3.1.1 upgrade

**Upgrade aiView before the device.** The RGB video formats are unchanged.
An older viewer can display video from the updated publisher but cannot
interpret its new automatic capture command. The updated viewer still
accepts the original `start_capture` command for one second after receipt.
That command contains no frame number and can only select the next image.

The new 30-byte command on 5558 identifies the event, the target frame
and the remaining part of the publisher's one-second window. The viewer
uses its own monotonic clock, so the two machines need no shared clock.
Network transit time is outside this estimate. The receiver can match
the most recently received frame if the video arrives first. When the
target is lost, the viewer skips the capture. It keeps the matched image
separate from the preview and stops the burst after ten pictures or
expiry, whichever comes first. Manual saves still use the displayed frame.

Speech keeps at most four pending clips. Step prompts expire after two
seconds. Results and errors expire after ten seconds. A newer result for
the same operation replaces an older pending one, and repeated errors
cannot continuously preempt results. The current clip finishes normally.
The erase warning remains a separate GPIO signal.

CI now checks recorded deadlines and latency after the mixed workload.
See [replay checks](mutex/bench/INTEGRATION.md#ci-replay-checks) for the
limits, inputs and exit codes.

### Board profiling and migration

Rebuild the executable, all five libraries and viewers together. The event
layout now carries an optional trace ID. See [the measurement guide](mutex/bench/README.md#board-instrumentation)
for the v3.0.0 comparison, software replay, isolated board checks and analysis.

The publisher and both viewers default to loopback. To use a remote aiView
on an isolated test LAN, explicitly set `TEAM12_VIDEO_BIND` to the publisher's
local unicast IPv4 address and `TEAM12_VIDEO_HOST` to that address in aiView.
Do not expose the unauthenticated video stream to an untrusted network.
Keep loopback binding for same-host OpenCV. The local test format
`TEAM12_VIDEO_FORMAT=timed` adds a dequeue timestamp and 64-bit frame number.
Keep the default compact format or select legacy for existing consumers.
Timed loopback mode also sends an advisory load signal to the optional
vision worker after keypad queue overflow or a wait over 100 ms. See the
[software validation and Pi test plan](mutex/bench/INTEGRATION.md).

### Runtime changes and measurements

The scanner checks both keypad axes on a nominal 12 ms cadence. The
dispatcher consumes copied events and invalidates a pending session on
overflow, GPIO failure or a delay over 100 ms. Normal key pulses can coalesce.
An alarm preempts feedback. A touch during an erase warning cancels it.
Speech uses a bounded background player and never acknowledges an erase.
SIGINT and SIGTERM stop producers before tearing down the callback registry.

Set `TEAM12_ECHO_NEAR_US` from the installed pulse-echo sensor's calibration.
The provisional 600 microseconds is **uncalibrated**. Ten consecutive valid
near samples at one trigger per second activate the alarm. A timeout breaks
the streak and cannot clear an active alarm. Check the actual sensor model
before use. Missing or malformed `fingerNum.txt` disables enrollment. Only
use an empty file for a known empty reader. Uncertain results, serial faults
and unsolicited responses require inspection before restarting the session.

The camera defaults to a single 640 x 480 RGB image and a 2-byte sequence
number. Set `TEAM12_VIDEO_FORMAT=legacy` to include the former padding for
older receivers. The updated viewer accepts all three lengths. Set
`TEAM12_CAMERA_DEVICE` to the V4L2 path. `TEAM12_CAMERA_FORMAT=auto`
tries single-plane 640x480 MJPEG then YUYV. Select `mjpeg` or `yuyv` to
require one format. A missing camera or two seconds without usable frames
triggers interruptible retries with a 250 ms to 4 s backoff.
Capture requests older than one second expire. PUB counters describe local
sends only. Verify delivery and saved images separately. Rebuild all libraries and the viewer.

See [the C++17 benchmark protocol](mutex/bench/README.md) for replay options,
per-event data, serial measurements and the limits of hardware-free tests.

### Optional OpenCV features

See [local face preview, opt-in live 1:1 comparison and offline calibration](mutex/vision/README.md).
Live mode requires a local reference, an explicit threshold and five quality
frames from one track. It expires automatically. It cannot establish liveness
or authorize physical access.
These C++17 tools are disabled by default and run separately. Neither tool
has a control connection to the lock. No identity data or weights are bundled.

### Hardware checks before running

Use a test rig with the correct GPIO wiring, camera at `/dev/video0` and
fingerprint reader at `/dev/ttyUSB0`. Check the paths for `audio/`,
`password.txt` and `fingerNum.txt` under `TEAM12_DATA_DIR`
(default `HOME_PREFIX` in `mutex/include/runtime_paths.hpp`). Check
`TEAM12_GPIO_CHIP` (default `gpiochip0`) against the actual GPIO lines
and `TEAM12_FINGER_DEVICE` (default `/dev/ttyUSB0`) against the actual reader.
Provision the device separately. Installation
does not copy credentials or initialize the fingerprint sensor.
Only on a prepared bench, `make -C mutex run` starts the local build.
The portable tests and Linux build do not certify the system for access control.

### Keypad and fingerprint management

| Physical row | Left | Center left | Center right | Right |
|---|---|---|---|---|
| Top | 1 | 2 | 3 | Change PIN (12) |
| Second | 4 | 5 | 6 | Enroll (13) |
| Third | 7 | 8 | 9 | Erase **all** (14) |
| Bottom | Confirm (10) | 0 | Cancel (11) | Verify fingerprint (15) |

Numbers in parentheses are internal key codes. Press and release the
corresponding function key once. Enter exactly six digits and press Confirm.
Leading zeroes count. An incomplete or overlong entry cannot be accepted.
Cancel, a conflicting key combination or 30 seconds of inactivity discards
the current entry. Fingerprint verification is independent and clears any
unfinished keypad operation. Enrollment requires the current PIN.

**Erasing is irreversible.** Press Erase, enter the current PIN, then press
Confirm. This only requests a warning. Wait for three short buzzer pulses,
release all keys, then press and release Erase again within ten seconds of
the last pulse to clear the entire sensor database. Any other recognized
key cancels the erase authorization. The normal Confirm key cannot erase.
If the buzzer cannot complete the warning, including when a distance alarm
interrupts it, the request is cancelled. The code checks GPIO write results
and cannot tell whether a disconnected buzzer actually sounded.

The repository's empty `password.txt` is a placeholder. Provision a regular,
non-symlink file at `$TEAM12_DATA_DIR/password.txt` **outside the checkout** on the
test device before startup. Use exactly six ASCII digits, with at most one
LF or CRLF ending. Do not commit real credentials. Keep the directory private
and writable by the process, and the PIN file readable only by its owner.
This release retains the legacy plaintext format. Missing, unreadable or
malformed configuration disables PIN verification and fingerprint management.
After correcting configuration, restart the process.

To change the PIN, press Change PIN and confirm the current PIN, then enter
and confirm the new PIN twice. The application writes a private temporary file
in the same directory, flushes it, renames it, syncs the directory and reads
back the result. A pre-rename error leaves the original file in place.
An uncertain post-rename result disables PIN operations until the file is
checked and the process restarted. Use a local filesystem supporting directory
sync and a single writer. Build all modules together before bench testing.

## ⌚️ The Project Plan

**04.21.2025-The project work schedule (after feedback)**

<div align="center">
<img alt="LOGO" src="https://github.com/Peink/Team12-Real-Time-Embedded-Programming-2024-25/blob/94cf7f30b96a363e7807d969abe0b878aa140fb1/Project%20Ducument/pic/project%20work.PNG"/>
</div>   

**It is subject to the actual process and will be updated later**

<div align="center">
<img alt="LOGO" src="https://github.com/Peink/Team12-Real-Time-Embedded-Programming-2024-25/blob/Project-Document/Project%20Ducument/pic/Project%20Development%20Timeline.jpg"/>
</div>   


##  Possible future expansion

- Self-starting script
- Bluetooth module and mobile app
- Coding Optimization and improve logic 


##  📞 Contact & Social Media
📧 Email: rtep.t12.2025@gmail.com 

💼 Instagram: [uogrtep.t12.2025](https://www.instagram.com/uogrtep.t12.2025/) 


🌟 **Thank you for your interest!**
