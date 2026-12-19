# Contributing

Thanks for your interest in improving Sony Head Tracker! It's a small
project with a hardware-independent core, so most changes are easy to make and to
test without a headset.

## Ground rules

- Be respectful — see the [Code of Conduct](CODE_OF_CONDUCT.md).
- This project **never** spoofs another device, changes Bluetooth identities, or
  modifies headset firmware. Windows recovery is limited to read-only diagnostics
  and Microsoft's inbox drivers; macOS recovery is limited to the same previously
  verified paired headset through public IOBluetooth APIs. PRs that cross that
  line won't be merged.

## Building

### macOS

The macOS port requires full Xcode and CMake 3.25 or later:

```bash
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Debug
cmake --build build/macos --parallel
ctest --test-dir build/macos --output-on-failure
./script/build_and_run.sh
```

The committed Xcode project is generated from `macos/project.yml`. Run
`(cd macos && xcodegen generate)` after changing that specification. Hardware
setup, permissions, CLI commands, and validation are in
[`docs/MACOS.md`](docs/MACOS.md).

### Windows

You need a C++20-capable MSVC and a current Windows 11 SDK (install **Desktop
development with C++** in the Visual Studio Installer).

```bat
build.cmd
```

or, from a *x64 Native Tools Command Prompt for VS*:

```bat
cl /std:c++latest /EHsc /permissive- /utf-8 /O2 /W4 /DUNICODE /D_UNICODE /I include src\*.cpp app.res /Fe:sony-head-tracker.exe
```

The build must be **warning-clean at `/W4`**. CI compiles and unit-tests every push
on `windows-latest`; please make sure your change builds and passes there too.

### Linux

You need g++ 13 or later, or clang 16 or later (`std::format`). The `Makefile`
needs nothing else:

```bash
make                 # build/sony-head-tracker
make test            # Linux parser and UDP tests
make gui             # run the GTK GUI against the built CLI
```

The GUI additionally needs Python 3, PyGObject, GTK 4 and libadwaita 1.4 or
later.

CI builds and tests Linux with CMake on Ubuntu 24.04. `ctest` also runs the core
suite that `make test` leaves out, so run this before opening a PR:

```bash
cmake -S . -B build/linux -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux --parallel
ctest --test-dir build/linux --output-on-failure
python3 -m py_compile gui/sony_head_tracker_gui.py
```

With the BlueZ and GIO development packages and `pkg-config` installed
(`libbluetooth-dev libglib2.0-dev pkg-config` on Ubuntu), CMake also builds the
optional `sony-headphones` controls helper and its tests, as CI does. Without
them it skips that target and says so. The `Makefile` never builds it.

Keep both builds warning-clean at `-Wall -Wextra`, the flags they already pass.
Reading `/dev/hidraw*` needs the udev rule in [`extras/`](extras) or root. See
[`docs/LINUX.md`](docs/LINUX.md) for that, distribution dependencies, packaging
and OpenTrack/Proton setup.

## Project layout

Headers live in [`include/sony_head_tracker/`](include/sony_head_tracker) and
implementations in [`src/`](src), inside the `sony` namespace:

- **Pure core (no Windows):** `types` (incl. the normalized `MotionSample`),
  `math`, `hid_descriptor`, `orientation`, `protocol`. These compile into both the
  executable and the test binary.
- **Platform layer (Windows):** `logger`, `hid_backend`, `sensor_api_backend`,
  `bluetooth` (repair), `output_udp`, `gui`, `main`. These include
  `windows_prelude.hpp`, which owns the Windows/HID/Sensor/Bluetooth headers and
  the `#pragma comment(lib, ...)` link directives.
- **Platform layer (Linux):** `hid_backend_linux` (hidraw enumeration and
  reading), `hid_report_parser` (stands in for Windows `HidP_*` and macOS IOKit
  element parsing), `logger_linux`, `platform_compat` and `main_linux`, in
  [`src/linux/`](src/linux), plus the POSIX UDP transport shared with macOS.
  The GTK GUI is separate, in [`gui/`](gui), and drives the CLI rather than
  linking against it. The optional headphone controls helper's Linux transport
  is [`src/controls/linux.cpp`](src/controls/linux.cpp).

Keep hardware access in the platform layer and tracking maths in the pure core:
every backend should emit a `MotionSample`, and anything that can be tested without
a headset belongs in a pure unit rather than behind a Windows API.

## Tests

`build-tests.cmd` builds and runs the pure-core unit tests (no headset, no Windows
APIs) in [`tests/`](tests) — quaternion/Euler maths, signed bitfield decoding,
recenter/smoothing/axis mapping, JSON serialisation, and malformed-input handling.
Add a test alongside any change to the core, and run `build-tests.cmd` before you
open a PR. On macOS and Linux, `ctest` runs the same core suite plus each
platform's own tests (see the build sections above); `make test` on Linux runs
only the Linux parser and UDP tests.

## Style

- Match the surrounding code: C++20, RAII wrappers for Win32 handles, no raw
  `new`/`delete` for ownership, `std::format` for strings.
- Prefer narrow, well-named helpers over inline Win32 boilerplate.
- Don't reformat unrelated lines — keep diffs focused.
- If you change the UDP/JSON output, update [`docs/PROTOCOL.md`](docs/PROTOCOL.md)
  and bump the JSON `version` when the change is not backward-compatible.

## Testing your change

Because this talks to real Bluetooth hardware, describe in your PR how you
verified the change. Useful evidence:

- `sony-head-tracker.exe probe` output showing the descriptor.
- `sony-head-tracker.exe dump --seconds 5` for raw report changes.
- On Linux and macOS the same `probe` and `dump` subcommands exist, as
  `sony-head-tracker` and `sony-head-tracker-macos` in your build directory.
- A short screen capture of the GUI for visual changes.
- On Linux, say which distribution and kernel you tested on, and whether the
  headset attached as a `/dev/hidraw*` node without needing root.

## Pull requests

1. Fork and create a topic branch.
2. Keep the change focused; one logical change per PR.
3. Fill in the PR template, including how you tested.
4. Add a line to the **Unreleased** section of [CHANGELOG.md](CHANGELOG.md).

## Reporting bugs

Open an issue using the bug report template. Bluetooth/HID behaviour varies a
lot across firmware and OS builds, so please include your OS version (on Linux,
your distribution and `uname -r`), your Sony headset model and firmware version,
and the relevant `probe`/log output.
