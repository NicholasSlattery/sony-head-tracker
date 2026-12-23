# Sony Head Tracker

Use the motion sensors already inside compatible Sony headphones and earbuds as
a real-time head tracker on Windows, macOS or Linux.

[![Build](https://github.com/NicholasSlattery/sony-head-tracker/actions/workflows/build.yml/badge.svg)](https://github.com/NicholasSlattery/sony-head-tracker/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/NicholasSlattery/sony-head-tracker)](https://github.com/NicholasSlattery/sony-head-tracker/releases/latest)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Platform: Windows 11](https://img.shields.io/badge/platform-Windows%2011-0078D6.svg)](#build)
[![Platform: macOS 14+](https://img.shields.io/badge/platform-macOS%2014%2B-000000.svg)](docs/MACOS.md)
[![Platform: Linux](https://img.shields.io/badge/platform-Linux-FCC624.svg)](docs/LINUX.md)
[![Language: C++20](https://img.shields.io/badge/C%2B%2B-20-00599C.svg)](#build)
[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20me%20a%20coffee-support-yellow?style=for-the-badge)](https://buymeacoffee.com/nicholasslattery)
> **Unofficial** open-source bridge. Not affiliated with or endorsed by
> Sony.

https://github.com/user-attachments/assets/851e4ff7-3134-45e9-90b4-a0fa42258730

Sony Head Tracker connects to the Android Head Tracker sensor exposed by
supported Sony Bluetooth devices, reads live orientation and gyroscope data, and
sends yaw, pitch, and roll to [OpenTrack](https://github.com/opentrack/opentrack)
or your own applications.

No webcam, infrared tracker, additional hardware, firmware modification, or
custom kernel driver is required.

Originally developed and tested for the Sony WH-1000XM5, the project now supports
any compatible Sony headset that exposes the standard
[Android Head Tracker HID protocol](https://source.android.com/docs/core/interaction/sensors/head-tracker-hid-protocol).

If you arrived searching for **Sony WH-1000XM5 head tracking on Windows**, how to
**use WH-1000XM5 with OpenTrack**, or an **XM5 head tracker for Assetto Corsa** or
other sims, you are in the right place: the WH-1000XM5 is the reference device,
and the same bridge now works across the wider Sony range.

## v3.0.0 development build

The new Windows dashboard combines live orientation, guided setup, saved
profiles and drift measurement. The macOS app adds a menu bar controller,
and the [Linux preview](docs/LINUX.md) includes a GTK desktop app.
[Headphone controls](docs/HEADPHONE-CONTROLS.md) use a separate Bluetooth
connection. Available settings depend on model and firmware. The motion sensor
can work even when the control service is unavailable, and vice versa.

The latest public download may still be v2.2.0. Build this checkout to try v3
before it is released. See [validation and limitations](docs/V3-VALIDATION.md).

![Windows Home screen showing the Repair Tracker button for a connected headset with a Code 10 sensor](docs/windows-dashboard.png)

**Try demo** lets you explore the [3D direction preview](docs/POSE.md) without
a sensor. **Front** follows your movements like a mirror. **Above** puts
straight ahead at the top of the compass. Select the expand icon to see
a larger preview.

## What you can do with it

- Use compatible Sony headphones for head tracking in racing and flight
  simulators.
- Send live yaw, pitch, and roll to OpenTrack.
- Read orientation, quaternion, and gyroscope data through a local JSON stream.
- Inspect sensor activity through the included native diagnostics interfaces.
- Test additional Sony models with the read-only compatibility probe.

## Featured in

- [PC Gamer — This free software aims to turn Sony headphones into a head tracker for '200+ PC games'](https://www.pcgamer.com/hardware/gaming-headsets/this-free-software-aims-to-turn-sony-headphones-into-a-head-tracker-for-200-pc-games/)
- [Tom's Hardware — You can now use your Sony headphones as a free real-time head tracker for race and flight simulators on PC](https://www.tomshardware.com/video-games/pc-gaming/you-can-now-use-your-sony-headphones-as-a-real-time-head-tracker-for-race-and-flight-simulators-on-pc-several-hundred-games-already-supported-enthusiast-creates-open-source-app-that-translates-live-sensor-data-into-in-game-camera-controls)
- [TechLinked — Sony Headphones Become Head Trackers](https://youtu.be/ITmMIqiJwOg?si=M28zLj3hcO0RshHZ&t=405)
- [GSMArena — Developer turns Sony's headphones into real-time head tracker for PC simulators](https://www.gsmarena.com/developer_turns_sonys_headphones_into_realtime_head_tracker_for_pc_simulators-news-73610.php)
- [Hackaday — Flight Sim Tracking From Spatial Audio](https://hackaday.com/2026/07/06/flight-sim-tracking-from-spatial-audio/)
- [Techspot — A free app lets Sony headphones do head tracking for racing and flight sims](https://www.techspot.com/news/113019-free-app-sony-headphones-do-head-tracking-racing.html)
- [SoundGuys — This free app turns Sony WH-1000XM5 into head trackers for PC gaming](https://www.soundguys.com/sony-headphones-windows-head-tracking-159435/)


## Quick start

### Windows 11

1. Download and extract the Windows x64 ZIP from the
   [latest release](https://github.com/NicholasSlattery/sony-head-tracker/releases/latest)
   or [build locally](#build).
2. [Pair the headphones](#pair-the-headphones), then run `sony-head-tracker.exe`.
3. If Bluetooth audio works but motion is missing, select **Repair Tracker**
   on **Home** and approve the Windows permission prompt. The app stays open
   while Windows restores the sensor. If you cancel, you can retry on Home.
   More checks and silent wake are under **Connection**.
4. Turn, nod and tilt to check all three angles. **Try demo** previews
   simulated motion without sending UDP until you enable **Send demo**.
5. For games: in OpenTrack, select **UDP over network** as the input and use
   port `4242`, then press **Start**. See [OpenTrack](#opentrack).
6. For your own code: read one JSON object per sample from port `4243`. See
   [`docs/PROTOCOL.md`](docs/PROTOCOL.md).
7. Press **Recenter** (or Ctrl+Alt+C) while facing forward.

The Windows executable is Authenticode-signed through Azure Artifact Signing.
To verify a download in PowerShell:

```powershell
Get-AuthenticodeSignature .\sony-head-tracker.exe | Format-List Status, SignerCertificate
```

A `Valid` status confirms the signature and its timestamp.

### macOS 14 or later

The macOS port includes a native SwiftUI application and a command-line bridge.
It discovers devices by the Android Head Tracker HID descriptor instead of by
model name, VID/PID, report ID, or report length.

Choose **one** of the following ways to run Sony Head Tracker. You do not need
to build or run more than one. Downloading the prebuilt package requires no
developer tools; building from source (Options 2 and 3) requires full Xcode
selected with `xcode-select`, and the command-line option additionally requires
CMake 3.25 or later.

#### Option 1 — Download the prebuilt package (no Xcode required)

1. Download `sony-head-tracker-vX.Y.Z-macos-universal.zip` from the
   [latest release](https://github.com/NicholasSlattery/sony-head-tracker/releases/latest).
   It contains the SwiftUI app and the CLI bridge as universal (Apple Silicon +
   Intel) binaries for macOS 14 or later.
2. Unzip it and move `SonyHeadTracker.app` wherever you like.
3. The app is ad-hoc signed but not notarized, so Gatekeeper flags the first
   launch: right-click (Control-click) the app and choose **Open**. If macOS
   does not offer **Open**, go to **System Settings > Privacy & Security**,
   scroll to the blocked-app notice, and click **Open Anyway**.
4. Allow Sony Head Tracker under **System Settings > Privacy & Security >
   Input Monitoring**, then quit and reopen it.

#### Option 2 — Build the native macOS application

The application does not require a separate CMake build. From the repository
root, run:

```bash
./script/build_and_run.sh
```

The script builds the committed Xcode project and opens `SonyHeadTracker.app`.
It does not inspect or use signing identities unless you explicitly opt in with
`SHT_ENABLE_STABLE_SIGNING=1`; see the macOS guide for the Input Monitoring
continuity workflow.

#### Option 3 — Command-line bridge

Use this option when you want a Terminal-only bridge without the SwiftUI
application:

```bash
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release
cmake --build build/macos --target sony-head-tracker-macos --parallel
./build/macos/sony-head-tracker-macos bridge
```

Do not run the application and CLI bridge at the same time; they would compete
for the same tracker and send duplicate data to the same loopback UDP ports.

XcodeGen is **not** required for a normal build. Regenerate the committed Xcode
project only after changing `macos/project.yml`:

```bash
cd macos
xcodegen generate
```

On first use, allow Sony Head Tracker under **System Settings > Privacy &
Security > Input Monitoring**, then quit and reopen the application or CLI.
See the complete setup, device-support status, ULT WEAR audio activation note,
and troubleshooting steps in
[`docs/MACOS.md`](docs/MACOS.md).

> **Hardware status:** changing orientation reports have been received from a
> physical WH-1000XM5 on Windows and a physical ULT WEAR on macOS. Behaviour
> varies with Sony firmware and the platform Bluetooth stack. This project never
> spoofs another headset, changes Bluetooth identities, or modifies firmware.

### Linux preview

1. Install it. On Arch, CachyOS or Manjaro, run `makepkg -si` in
   [`packaging/aur/`](packaging/aur/). On any distribution, install the
   [runtime packages](docs/LINUX.md#install-the-runtime), then run
   `make && sudo make install PREFIX=/usr`. The release download and the other
   options are in the [Linux guide](docs/LINUX.md#installing).
2. Pair your compatible Sony headphones over Bluetooth, connect them to this
   computer, then reconnect them once so the udev rule applies.
3. Open **Sony Head Tracker** from your app menu and press **Start**. **Set up a
   game** wires OpenTrack for Steam/Proton titles.

## Contents

- [Quick start](#quick-start)
- [macOS guide](docs/MACOS.md)
- [Compatibility](#compatibility)
- [Where the data goes (ports)](#where-the-data-goes-ports)
- [Gyroscope and accelerometer](#gyroscope-and-accelerometer)
- [Default orientation](#default-orientation-yxz-x-and-z-inverted)
- [Build](#build)
- [Pair the headphones](#pair-the-headphones)
- [Usage](#usage)
- [The GUI](#the-gui)
- [OpenTrack](#opentrack)
- [When the sensor won't show up](#when-the-sensor-wont-show-up)
- [Protocol and security notes](#protocol-and-security-notes)
- [Contributing](#contributing)
- [License](#license)

## Compatibility

Compatibility is determined by the protocol exposed by the headset, not simply by
the Sony model name. A device is compatible when it exposes an Android Head
Tracker HID sensor with the expected `#AndroidHeadTracker#` descriptor (usage
`0x0020:0x00E1`).

The underlying engine is protocol-based, although the project is currently
focused on testing and supporting Sony headphones. In practice that means
compatible Sony headphones, with experimental support for other devices using
the same protocol.

**You can check any device in seconds, with zero risk.** Pair the headphones,
then run:

```text
Windows: sony-head-tracker.exe probe
macOS:   ./build/macos/sony-head-tracker-macos probe
```

`probe` is read-only. It never writes to the device, changes drivers, or touches
firmware. If it finds a verified Android head tracker it prints the descriptor
and exits `0`. If not, it lists what it saw and exits `2`.

Reports for both working and non-working devices are welcome. Please
[open an issue](https://github.com/NicholasSlattery/sony-head-tracker/issues/new/choose)
with the `probe` output and your platform, OS, and firmware versions, and the table
below will be updated.

### Confirmed

| Device | Reported by |
| ------ | ----------- |
| Sony WH-1000XM5 | maintainer, tested |
| Sony WF-1000XM5 | community confirmed |
| Sony WH-1000XM6 | community confirmed |
| Sony WF-1000XM6 | community confirmed |
| Sony ULT WEAR (WH-ULT900N) | community confirmed |
| Sony LinkBuds S (WF-LS900N) | community confirmed |

The table above records project-wide compatibility, primarily from the existing
Windows implementation. The macOS backend uses the same descriptor-defined
Android Head Tracker protocol and is not restricted to ULT WEAR. **ULT WEAR is
the current macOS hardware-validated model; XM5/XM6 and other entries still need
macOS community confirmation.** See [`docs/MACOS.md`](docs/MACOS.md) for the
platform-specific test status.

### Candidate

Sony lists these models as supporting head tracking, but they still require
community testing with this Windows implementation. Please do not assume they are
already validated.

- Sony LinkBuds Open (WF-L910)
- Sony LinkBuds Fit (WF-LS910N)
- Sony LinkBuds (WF-L900)

A candidate model may still need the latest firmware before the sensor appears.
Install Sony's **Sound Connect** app, connect the headphones, and update before
probing.

### Not compatible

| Device | Status | Reported by |
| ------ | ------ | ----------- |
| Sony WH-1000XM4 | Does not work | community confirmed |
| Sony WH-1000XM3 | Not expected to work | not on Sony's head-tracking list |
| Apple AirPods (all models, including AirPods Pro) | Not possible on Windows | see [Why AirPods can't work](#why-airpods-cant-work-yet) |

Models that are not on Sony's head-tracking list almost certainly carry no usable
sensor. Bose QuietComfort Ultra models do head-tracked spatial audio and might one
day expose a compatible protocol, but that is unverified and out of scope for now.

### Why AirPods can't work (yet)

AirPods have the motion sensors, but Apple does not implement the Android Head
Tracker HID protocol. Head tracking (and ANC control, ear detection, and so on)
travels over **Apple's proprietary accessory protocol (AAP)** on a raw Bluetooth
Classic L2CAP channel (PSM `0x1001`). On Windows that leaves one hard blocker:

**Windows has no user-mode API for that channel.** Desktop Windows exposes
RFCOMM sockets to applications, but custom Bluetooth Classic L2CAP channels can
only be opened by a **kernel-mode profile driver**
([Microsoft's docs](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/creating-a-l2cap-client-connection-to-a-remote-device)).
That is how [MagicPods](https://magicpods.app/magicaap/) does it on Windows: it
ships a custom driver. This project's hard rule is that it **never installs a
custom kernel driver**, so that path is out of scope here.

The payload itself is not unknown. The AAP head-orientation packets are
covered by [pabloaul's `rtbuddy` Wireshark dissector](https://github.com/pabloaul/apple-wireshark/tree/main/plugins/rtbuddy),
linked from the [LibrePods](https://github.com/librepods-org/librepods) README,
so the only thing standing in the way on Windows is the L2CAP access.

What this bridge does instead: it **recognises paired AirPods** and tells you
exactly this, in `probe`, in `bridge`, and in the GUI, instead of failing
silently.

## Where the data goes (ports)

In `bridge` mode (and while the GUI is open) head-tracking data is streamed over
**UDP to loopback (`127.0.0.1`)** on two adjacent ports:

| Port | Format | Consumer |
| ---- | ------ | -------- |
| **`4242`** (`--port`) | Six little-endian `double`s `(x, y, z, yaw, pitch, roll)` | OpenTrack "UDP over network" |
| **`4243`** (`--port` + 1) | UTF-8 JSON object (see below) | Your own apps and scripts |

Change the base port with `--port N`. The JSON port is always `N + 1`. The bridge
prints both destinations on startup, and the GUI shows them along the bottom edge.
Translation axes `(x, y, z)` are always zero, because this protocol reports
orientation only.

The JSON datagram (one per sample, `version: 2`):

```jsonc
{
  "version": 2,
  "device": "WH-1000XM5",                  // connected headset's Bluetooth name, or null
  "rotationVector":  [x, y, z],            // axis-angle, radians
  "quaternion":      [w, x, y, z],         // recentered orientation
  "yprDegrees":      [yaw, pitch, roll],   // degrees
  "gyroscope":       [x, y, z],            // rad/s, or null if unavailable
  "accelerometer":   [x, y, z],            // m/s^2, or null if the device doesn't report it
  "angularVelocity": [x, y, z],            // deprecated alias of "gyroscope"
  "resetCounter":    0,
  "packetsPerSecond": 25.0,
  "receiveLatencyMs": -1.0                 // -1 when the device provides no timestamp
}
```

> **Security:** UDP output is loopback-only by default and has **no
> authentication**. Do not bind or forward it to an untrusted network.

A full wire-format reference lives in [`docs/PROTOCOL.md`](docs/PROTOCOL.md).

## Gyroscope and accelerometer

Both inertial streams are exposed in full, in addition to orientation:

- **Gyroscope**: angular velocity in **rad/s**, emitted as the JSON `gyroscope`
  array (and shown live in the GUI). This is the connected headset's on-board gyro
  as carried by the Android Head Tracker protocol.
- **Accelerometer**: linear acceleration in **m/s^2**, emitted as the JSON
  `accelerometer` array **when the device reports it**.

  The Android Head Tracker HID profile that supported Sony firmware advertises
  defines only orientation and gyro fields, so on current firmware
  `accelerometer` is typically `null`. The bridge nonetheless parses the standard
  HID sensor-page acceleration usages (`0x0453` to `0x0455`, plus the vector form
  `0x0452`) from every input report, so if your firmware exposes them they are
  surfaced automatically, with no code change needed. Gyro is likewise parsed from
  both the head-tracker custom field (`0x0545`) and the standard sensor-page
  usages.

## Default orientation: YXZ, X and Z inverted

The default axis convention is **YXZ order with the X and Z axes inverted**, the
mapping that produces correct head tracking on the WH-1000XM5. It is fully
overridable:

- **CLI:** `--axis-map XYZ` (any permutation) and `--invert X` (any axes). The
  `--invert` flag is a complete override: `--invert xz` reproduces the default,
  `--invert z` inverts Z only, and `--invert none` clears all inversions.
- **GUI:** the axis-order dropdown (defaults to YXZ) and the Invert X/Y/Z
  checkboxes (Invert X and Z start checked).

The same axis convention is applied to the gyroscope and accelerometer vectors so
all streams share one coordinate frame.

## Build

### macOS

The macOS CLI and tests require full Xcode with a C++20 compiler and CMake 3.25
or later. The SwiftUI Xcode project is committed; XcodeGen is required only when
regenerating it from `macos/project.yml`.

```bash
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release
cmake --build build/macos --parallel
ctest --test-dir build/macos --output-on-failure

# Optional after project.yml changes: (cd macos && xcodegen generate)
./script/build_and_run.sh
```

The app targets macOS 14 or later. Detailed permissions, CLI usage, build
variants, device recovery, and ULT WEAR's silent A2DP keepalive are documented in
[`docs/MACOS.md`](docs/MACOS.md).

### Windows

Requires a C++20-capable MSVC and a current Windows 11 SDK (install **Desktop
development with C++** in the Visual Studio Installer).

```bat
build.cmd
```

`build.cmd` locates MSVC and downloads the pinned WebView2 SDK on the first
build. [The bootstrap script](tools/webview.ps1) verifies its SHA-256 digest.
The static loader and dashboard resources are linked into the executable.
The dashboard needs the Microsoft Edge WebView2 Runtime. Run
`sony-head-tracker.exe classic` for native diagnostics without the web UI.

The code is split into a hardware-independent core under
[`include/sony_head_tracker/`](include/sony_head_tracker) +
[`src/`](src) (quaternion maths, HID descriptor decoding, the orientation
filter, and protocol serialisation — all Windows-free) and a platform layer (HID
and Sensor API backends, Bluetooth repair, UDP output, and the GUI). Every backend
produces a normalized `MotionSample`, so recenter, smoothing, axis mapping, Euler
conversion, and serialisation are all unit-testable without a headset — see
[`tests/`](tests) and run them with `build-tests.cmd`. A small resource bundle
([`app.rc`](app.rc): icon, version info, and the Common Controls manifest) is
embedded at build time; the icon is generated by
[`tools/make-icon.ps1`](tools/make-icon.ps1) and committed as `app.ico`. Tagged releases package each platform after the CI tests pass.
See [`.github/workflows/build.yml`](.github/workflows/build.yml).

### Linux

`make && make test` builds the CLI and runs the tests with nothing but g++ 13+
or clang 16+. The optional `sony-headphones` controls helper also needs the
BlueZ and GIO development packages. See [Building](docs/LINUX.md#building) in
the Linux guide.

## Pair the headphones

The following pairing, command, GUI, and repair sections describe Windows. For
macOS, use [`docs/MACOS.md`](docs/MACOS.md).

1. Update the headset with Sony's app and enable its spatial-audio or
   head-tracking feature if available, then put the headset in pairing mode.
2. In Windows 11: **Settings > Bluetooth & devices > Add device > Bluetooth**,
   and pair your Sony headset.
3. Run `sony-head-tracker.exe probe`. A usable collection shows usage
   `0x0020:0x00E1` and a feature description beginning with `#AndroidHeadTracker#`.

## Usage

```text
sony-head-tracker.exe                 (dashboard)
sony-head-tracker.exe classic         (native diagnostics)
sony-head-tracker.exe probe [--include-disabled]
sony-head-tracker.exe dump [--seconds N]
sony-head-tracker.exe repair
sony-head-tracker.exe bluetooth-probe [--all-le] [--name FILTER]
sony-head-tracker.exe bluetooth-rebind [--name FILTER]   (default: auto-detect)
sony-head-tracker.exe bluetooth-generic-hid        (run from an elevated prompt)
sony-head-tracker.exe bridge [--port 4242] [--seconds N]
                             [--axis-map YXZ] [--invert XZ] [--smoothing 0.18]
                             [--profile NAME] [--osc-port N] [--no-json] [--no-opentrack]
                             [--gain N] [--dead-zone N] [--private] [--demo --send-demo]
sony-head-tracker.exe help | version
```

- **`bridge`** is the main headless mode. It prints which headset it is tracking,
  reconnects automatically, and streams to the ports described in
  [Where the data goes](#where-the-data-goes-ports).
- **`probe`** prints discovered HID collections and Sensor API custom sensors,
  names the headset a verified tracker belongs to, and explains why nothing was
  found (including the AirPods case).
- **`bluetooth-rebind`** (and `repair`) auto-detect the headset by checking which
  paired device's SDP record carries the Android Head Tracker descriptor, so no
  other Bluetooth device's services are ever touched. Pass `--name "<device
  name>"` to select one explicitly.
- **`dump`** prints untouched HID input reports (`--seconds N` for a bounded run).
- **`diagnostics`** prints a redacted support bundle (app/Windows version, backend,
  model, HID usage, descriptor, settings, and recent log) with Bluetooth addresses,
  your Windows username, computer name, and device names removed — safe to paste
  into an issue. The GUI has the same thing under **Diagnostics → Preview report**.
- **`repair`** is the one-click recovery (see below).

## The GUI

| Page | What to do |
| --- | --- |
| Home | Repair a missing tracker, see live angles, recenter, pause, change profile or response speed and open compact mode. |
| Headphones | Connect the separate Sony audio controls to see battery, noise control, EQ and supported settings. Changes may persist on the headset. |
| Calibration | Measure stationary drift, adjust compensation and check the direction of each axis. |
| Profiles | Manage profiles, tune movement, link an application and review imports. |
| Outputs | Select OpenTrack, JSON or OSC, configure ports and save an OpenTrack profile. |
| Connection | Choose a sensor, check Bluetooth services, wake a silent tracker and look up models. |
| Diagnostics | Compare filtered and unsmoothed yaw, inspect signal health, record a CSV trace or preview a redacted support report. |
| Settings | Customize shortcuts, controller buttons, login behavior, appearance, privacy and audio cues. |

Windows defaults to **Ctrl+Alt+C** for recenter, **Ctrl+Alt+P** for pause and
**Ctrl+Alt+H** to show or hide. **Hide to tray** keeps tracking active.
Click the tray icon to reopen the dashboard, or use the shortcut. Check the
hidden icons under the arrow by the clock. Right-click the icon for quick
actions and Quit. Pause stops datagrams while the sensor stays live. Receiver timeout
behavior varies.

To check drift, use **Calibration → Drift calibration**. Let the sensor settle,
lay the headphones flat and use the 10-second check or a longer measurement.
Review the direction and strength before applying a correction. A one-time
shift usually calls for recentering. See [measuring drift](docs/DRIFT.md).

The dashboard imports the old config into Personal on first launch. It keeps
profiles and local preferences in `%LOCALAPPDATA%\SonyHeadTracker\desktop.json`
and a one-time `config-v2.backup.json` if upgrading. Privacy mode suppresses
names in the motion dashboard and its JSON output. The separate headphone
picker still identifies the selected device.

## OpenTrack

Choose **UDP over network** as the input, set its port to `4242`, start
`sony-head-tracker.exe bridge --port 4242` (or just leave the GUI open), then press
**Start** in OpenTrack. The application uses yaw, pitch, and roll in degrees.

## When the sensor won't show up

Windows sometimes pairs the headset but never creates the head-tracker HID node,
or parks it with Device Manager **Code 10**. When this happens after a power cycle, keep the headset connected to Bluetooth
and open **Home**.

1. Select **Repair Tracker** on Home or from the tray, then allow the Windows
   prompt. The helper checks the same connected headset again. It can restore
   the Bluetooth HID service and request Microsoft's inbox driver for a matching
   failed head tracker. The dashboard checks for motion again automatically.
   If you have several trackers connected, disconnect the others first.
   The separate command-line recovery tool, `sony-head-tracker.exe repair`,
   closes and reopens the dashboard.
2. If `bluetooth-probe` finds the Android descriptor but `probe` doesn't, run
   `bluetooth-rebind`, wait for reconnection, and probe again.
3. If Device Manager shows the **HID Custom Sensor** with Code 10, open an
   **elevated** prompt and run `bluetooth-generic-hid` once.

Other tips:

- Close Sony utilities, spatial-audio tools, and anything else that may hold the
  device with exclusive access, then **Refresh**.
- If reports stay still, confirm Full Power, All Events, and a nonzero supported
  interval were accepted in the log. The tested WH-1000XM5 advertises 40 ms and
  produces about 25 packets per second.

## Protocol and security notes

The implementation follows the official Android Head Tracker HID protocol: it
accepts compatible version strings, reads report IDs and lengths from `HIDP_CAPS`,
accesses fields through `HidP_*`, and honours each value capability's logical and
physical ranges and HID unit exponent.

UDP output is loopback-only by default and has **no authentication**. Do not bind
or forward it to an untrusted network.

## Support development

Sony Head Tracker is free and open source.

If this project saved you from buying a TrackIR, Tobii, webcam tracker, phone-tracking app, or other head-tracking hardware, consider supporting development:

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20me%20a%20coffee-support-yellow?style=for-the-badge)](https://buymeacoffee.com/nicholasslattery)

Support helps fund:

- testing more Sony headphones and earbuds
- OpenTrack setup improvements
- compatibility fixes for more devices
- continued free and open-source development

There is no paid version required. Donations are optional and help keep the project easier to install, test, and maintain.

## Contributing

See the [v3.0.0 roadmap](docs/ROADMAP.md) for issue priorities,
hardware tests, and ideas for future releases.

Contributions are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for build, style,
and PR guidance, and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) for community
expectations. Notable changes are tracked in [CHANGELOG.md](CHANGELOG.md).

## Acknowledgements

Thanks to [melcodesdev](https://github.com/NicholasSlattery/sony-head-tracker/pull/22) for the Linux port, [Dkx](https://github.com/NicholasSlattery/sony-head-tracker/pull/19) for axis regression tests and [GuikiPT](https://github.com/NicholasSlattery/sony-head-tracker/pull/25) for the reference-frame fix. See [third-party notices](THIRD_PARTY_NOTICES.txt) for redistribution terms.

Huge thanks to [Hank0101Chen](https://github.com/Hank0101Chen) for contributing
the native macOS support — the IOHID backend, the SwiftUI application, the
command-line bridge, and the macOS hardware validation.

## License

[MIT](LICENSE).
