# Sony Head Tracker 3.0.0 development build

[Roadmap](ROADMAP.md) · [Experience checklist](V3-QUALITY-OF-LIFE.md) · [Headphone controls](HEADPHONE-CONTROLS.md)

The version identifies the development build. These results do not establish
release readiness. Code signing and Bose support are outside this work.

## What is implemented

| Area | Available in this checkout | Validation still needed |
| --- | --- | --- |
| Q01–Q10 | Windows setup, axis check, timed recenter, global shortcuts, pause, tray, OpenTrack profile, stillness test and diagnostics. The macOS app includes a menu bar, onboarding and permission checks. | Clean install, upgrade, actual axis directions, game timeouts and system shortcut conflicts. |
| Q11–Q18 | Preferred tracker, retry countdown, instance guard, repair comparison, multipoint guidance, launch options, off-screen recovery and macOS permission recovery. | Multiple trackers and monitors, Windows elevation, Mac permission denial and restart. |
| Q19–Q25 | Windows profiles, app matching, CLI and tray selection, controller input, optional sounds, compact mode and raw yaw comparison. Mac profiles include response and routing with shared axis mapping. | Switch in a running game, test hot-plugging a controller, and compare minimized performance. |
| Q26–Q30 | Per-stream routing, optional OSC, demo, receiver guidance and a linear OpenTrack response with gain and dead zone. JSON and OSC preserve measured motion. | Receiver compatibility including APL Virtuoso. Separate nonlinear curves per destination are outside the current implementation. |
| Q31–Q40 | Keyboard navigation, theme and graph options, session summary, bounded CSV, profile preview and undo, manual release link, compatibility search, loopback check and privacy controls. | Screen reader, high contrast, 200% scaling, reduced motion and sustained throughput tests. The offline compatibility list only includes details present in the project reports. |
| H01–H05, H09–H17 | Capability discovery, telemetry, noise control, EQ, DSEE, speech and power settings, multipoint and legacy effects. | Real-device writes, cross-model read-back, reconnect and simultaneous motion testing. |
| H06–H08, H18 | Windows tray shortcuts, integrated headphone controls, 3D headset direction, light, system, dark and contrast themes. Mac and Linux panels use a separate companion over local pipes. | Mac and Linux panels need hardware checks. Package recipes need clean-machine checks. |

## Local evidence

- **Windows x64**. MSVC built the application and passed 104 tests including
  34 simulated-headset tests. The CLI loopback test checked demo isolation,
  byte layouts, routing, response and invalid ports. A WebView2 smoke run
  navigated all eight pages, connected the Headphones page to the emulator,
  started demo motion, paused and recentered. Setting −1.5°/min at 50% produced −0.75°/min in the profile and Reset returned it to zero.
- **Tray and 3D preview**. A Windows smoke test hid the WebView2 dashboard
  using the sidebar button, found its tray icon through Windows and checked
  that simulated samples kept arriving. It exercised the selection callback,
  shortcut handler, lost-icon recovery and a missing-icon fallback. Explorer
  restart was simulated by removing the test icon and sending TaskbarCreated.
  The six model choices and camera math have automated tests. Physical
  direction and performance on other adapters still need verification.
- **WH-1000XM5, firmware 2.4.1 on Windows**. A query-only session read AAC,
  47% battery, noise control, EQ, DSEE, power and speech settings. The
  control link took about two seconds to establish. The guard admitted 27
  query or acknowledgement frames and blocked zero. No sound settings were
  changed. Adaptive volume did not respond. Source selection and pinning
  were unavailable. Multipoint state still needs independent confirmation.
- **Motion on that headset**. Bluetooth advertised a 170-byte Android Head
  Tracker descriptor. Windows showed the Bluetooth HID service but no child
  sensor. A two-second silent stereo stream completed without exposing a
  tracker. Enabling the XM5 HID service recreated a Code 10 child. Binding
  the inbox HID driver to that failed tracker restored live motion in an earlier
  session. Code 10 returned after a later power cycle. The redesigned dashboard
  recognized the connected XM5 and showed the failed sensor on Home. The
  test harness simulated a canceled permission prompt and verified the retry
  path. A successful elevated repair from the new button is still unverified.
- **One flat XM5 run before adding manual compensation**. The retained log
  covers 255 seconds of a planned ten-minute run, with 6,357 samples, no
  reference resets and no gaps over 500 ms. Yaw increased by 4.576° in
  the first 30 seconds. Between 30 and 255 seconds it changed by another
  0.182°, about +0.049°/min. This incomplete run suggests an initial
  settling period. It cannot identify a cause or establish a per-device
  rate. No correction was applied to the user's configuration.
- **Linux x64 under WSL Ubuntu**. Three CTest targets passed, including the
  Linux parser, UDP checks and the desktop companion protocol against an emulator. The Makefile suite passed 8/8. A GTK smoke run under WSL
  exercised the drift dialogue, positive and unstable trends, strength, and
  constructing headphone controls from a simulated device. Physical Bluetooth,
  a full desktop interaction pass, udev rules and distro packages still
  require native Linux checks.
- **macOS**. Project references and C bridge declarations were reviewed.
  SwiftUI, IOBluetooth, Objective-C++, the C API tests, sanitizers and universal
  archive need a Mac with Xcode. No macOS binary was produced locally.

## Repeatable checks

On Windows from the repository root, close other instances before the physical
test. Leave the headset still, with the same orientation and audio conditions
for each comparison.

```powershell
.\build.cmd
.\build-tests.cmd
python tests/windows_udp.py
node tests/pose.cjs
python tools/stationary.py .\sony-head-tracker.exe --seconds 600
```

The last command receives only local JSON on an ephemeral port. It checks
that the device label is null. It reports signed yaw change, peak excursion,
sample rate and interruptions. A reset, gap over 500 ms or incomplete run
invalidates the interval. The tool cannot distinguish someone touching the
headset from actual drift. Add `--demo --seconds 5` for a Windows smoke test
without hardware. Simulated motion is unsuitable for measuring drift.

In **Diagnostics**, record and export a motion CSV for offline comparison. The
in-memory buffer holds 15,000 samples, about ten minutes at 25 Hz. Exported
motion can reveal how someone moved. Review it before sharing.

```sh
cmake -S . -B build/replay
cmake --build build/replay --target replay
build/replay/replay trace.csv
build/replay/replay trace.csv --issue20
```

For a multi-configuration generator, use the executable under the selected
configuration directory. Replay compares bias correction on and off. The
second invocation selects YXZ with Y and Z inverted and smoothing 0.01.
A synthetic trace verified both paths and segmentation at a reset. A slow
turn and hold regression test guards against treating deliberate turns as
stationary bias. These tests alone cannot resolve issues #20 or #21.

## Upgrade and rollback

Back up `%LOCALAPPDATA%\SonyHeadTracker` before testing. On first launch the
Windows dashboard imports the existing configuration as Personal, creates
`config-v2.backup.json` when applicable, and stores the new profiles in
`desktop.json`. Quit from the tray before switching versions. To roll back,
disable launch at login, restore the original `config.json` from the backup
and start the earlier executable. Headphone settings changed on the device
can persist across application versions.
