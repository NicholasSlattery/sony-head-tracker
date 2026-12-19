# Headphone controls

[Feature plan](V3-HEADPHONES.md) · [Third-party notices](../THIRD_PARTY_NOTICES.txt)

The Headphones page adds Sony headset controls alongside tracking, including
battery, codec, firmware, noise control, equalizer, DSEE, power and voice
settings, multipoint sources and legacy surround. It is optional. Head
tracking keeps its own HID or Sensor API connection. A failed or lost
control link never stops motion streaming.

## Getting started

On Windows, open **Headphones** in the sidebar, choose the paired headset
and select **Connect**. The page shows controls supported by that headset.
The tray opens the same page and shares its control connection. Use
**Diagnostics → Preview report** for a redacted report covering motion
and audio. Verify the model and current values before changing
anything. Keep auto-reconnect and the Speak-to-Chat override off for a read-only
trial. The tray offers shortcuts for controls the connected headset reports.

On Linux, select **Headphone controls** in the GTK menu. On macOS, open
**Headphones** in the sidebar. Both use the optional companion over
[local pipes](COMPANION.md). Choose **Detect** or **Find Headphones**, then
connect to the intended headset. For terminal access on either system, run
`sony-headphones` and select a connected device. Use `status`, `refresh`, `sources` or `diagnostics` to inspect it.
`help` lists commands and `quit` closes the control connection. Sound commands
can change persistent settings. Switching sources or changing multipoint can
interrupt playback. The companion does not store preferences between sessions.

## Feature coverage

| ID | What works | Where |
| --- | --- | --- |
| H01 | Pick a paired headset, refresh the list, connect or disconnect. You can turn on automatic reconnect to the last headset you connected by hand. It only reconnects while Windows already has that headset connected. It never pairs or switches to another headset, and a manual disconnect stops it. | Overview |
| H02 | An SDP query for both Sony control service UUIDs picks v1 or v2. If SDP fails, both are tried. Capabilities count as present only when the headset answers. The capability cache is keyed by headset and firmware, so a firmware change triggers a full probe. | Overview › Details |
| H03 | Overall battery, or left, right and case. "Not reporting" (docked, case closed), "not reported by this headset", "waiting" and stale readings (over 2 min) are all shown differently from 0%. | Overview › Battery |
| H04 | Model, firmware, codec, protocol, advertised services, features and local adapter vendor. Addresses and names stay hidden until you turn on "Show identifiers". Codec is polled and also updated by notification. | Overview › Details |
| H05 | Notifications and refresh replies go through the same parser, so they always agree. A change made on the headset or phone updates the window and never causes a write back. | All pages |
| H09 | Noise cancelling, ambient sound or off. Ambient level runs 1–20 and voice focus only appears in ambient mode. Each change shows a pending state and is then read back from the headset. | Sound |
| H10 | Preset list with undo. A preset the headset refuses is removed from the list for that session. | Equalizer |
| H11 | Five bands plus Clear Bass (−10…+10), or ten bands on a WH-1000XM6 (−6…+6). Real frequency labels, a local curve preview, coalesced sends (about 400 ms) and verified read-back. | Equalizer |
| H12 | DSEE shows as unavailable, off or on. It is read again whenever the codec changes. | Sound |
| H13 | Auto power-off, Speak-to-Chat and adaptive volume, each hidden when the headset doesn't support it. "Turn Speak-to-Chat off whenever this headset connects" is an opt-in, stored per device. | Settings |
| H14 | Paired and connected sources, which one is playing, which one is this PC (matched by the local adapter address) and the pin state. Refresh and copy redacted diagnostics. | Sources |
| H15 | Play from the selected source, play from this PC, play here and pin, pin the current source, release the pin. Each action is sent once and never repeated. The playing source is read back to confirm it. | Sources |
| H16 | Two-device operation, behind a confirmation dialog. After the write it reads the setting back, and if the link drops it reconnects once to read it. | Sources |
| H17 | VPT surround and sound position on v1 headsets that report them. The two are mutually exclusive, and the page warns that they have nothing to do with motion support. | Legacy |

H06–H08 cover the desktop controls, layout and themes. The Windows
dashboard offers light, system, dark and contrast modes. For H18, see the [validation matrix](V3-VALIDATION.md).

## Integration

```cpp
#include "sony_head_tracker/headphones.hpp"

auto& controls = sony::headphones::sharedController();
std::wstring line = sony::headphonesSummary();
// "WH-1000XM5 | 80% | LDAC | Noise cancelling" or "Headphones: not connected"
sony::shutdownHeadphones();                 // optional, before exit
```

* `build.cmd` already compiles `src\*.cpp`, so every `src\headphones_*.cpp`
  file is included. Import libraries come from `windows_prelude.hpp`.
* The dashboard and the tray share the same controller. The legacy native
  sound window is disabled in the dashboard.
* The first call to `headphonesSummary()` starts the worker thread. That
  thread only enumerates devices. It connects only when you ask, or when
  you have turned on automatic reconnect.
* Settings are stored in `HKCU\Software\SonyHeadTracker\Headphones`:
  `autoReconnect`, `lastAddress`, `s2cOffOnConnect.<address>` and
  `caps.<address>`.

## Architecture

| File | Role |
| --- | --- |
| `headphones_protocol.{hpp,cpp}` | Portable: framing, stream decoder, command builders for both generations, and the pure `applyPayload` parser. |
| `headphones_session.{hpp,cpp}` | Portable: `Transport`/`Platform` interfaces, `ProtocolSession` (serialized request/reply, ACKs, notifications before replies, timeouts) and `Controller` (worker thread, bounded coalescing queue, capability gating, read-back, snapshots). |
| `headphones_windows.cpp` | Winsock RFCOMM transport, SDP probe, paired-device and adapter enumeration, registry settings, shared controller, `headphonesSummary()`. |
| `headphones_ui.cpp` | Legacy Win32 window, disabled in the dashboard. Owner-drawn controls include `#0d121b` background, `#171f2c` panels, mint `#58e0ba` accent. |
| `headphones_emulator.{hpp,cpp}` | Simulated headset and platform used by the tests and for UI previews. |

Safety rules the code enforces:

1. **Read-only by default.** Connecting sends only the handshake, queries
   and ACKs. The single exception is the per-device Speak-to-Chat opt-in.
2. **Writes are gated twice.** The UI checks capabilities, and the worker
   checks them again before sending. Every write shows pending, then
   confirmed, mismatch, rejected or unconfirmed.
3. **No replay.** Each connection gets a new session id. Jobs queued for an
   older session are dropped, so nothing replays after a reconnect.
4. **No retry of source actions.** A busy or lost link is reported, never
   resent.
5. **v1 battery uses `10 xx`.** The v2 opcode `0x22` is power-off on v1, and
   a test guards this.

## Protocol reference

Frame: `3e ESC(type seq len32be payload sum8) 3c`. ESC maps `3c/3d/3e` to
`3d 2c/2d/2e`. Types: `0c` table 1, `0e` table 2 (v2 multipoint), `01` ACK.
The host ACKs each headset data frame with `seq ^ 1`.

| Feature | v1 query → reply | v2 query → reply | Write |
| --- | --- | --- | --- |
| Init | `00 00` → `01 …` | `00 00` → `01 t vvvv t1 t2` (t2 = 00 means table 2) | – |
| Firmware | `04 02` → `05 02 len ascii` | same | – |
| Codec | `18 00` → `19 00 c` | `12 02` → `13 02 c` | – |
| Battery | `10 00/01/02` → `11 …` | `22 00/09/01/0a` → `23 …` (notify `25`) | – |
| Noise | `66 02` → `67 02 e t v a voice lvl` | `66 17` (XM6 `19`) → `67 17 01 on amb voice lvl` | `68 …` |
| EQ | `56 01` → `57 01 p 06 bass b1..b5` | `56 00` / `56 04` (10-band) | `58 …` |
| DSEE | `e6 02` → `e7 02 x on` | `e6 01` → `e7 01 on` | `e8 …` |
| Auto power-off | `f6 04` → `f7 04 x c0 c1` | `26 05` → `27 05 c0 c1` | `f8 04 01 …` / `28 05 …` |
| Speak-to-Chat | `f6 05` → `f7 05 01 on` | `f6 0c` → `f7 0c off?` | `f8 …` |
| Adaptive volume | – | `f6 0a` → `f7 0a off?` | `f8 0a …` |
| Sources (T2) | – | `06 00`, `36 00/02`, `36 01` | `38 01 v`, `3c 01 addr` |
| Two-device | – | `d0 slot 01` (name search), `d6 slot` | `d8 slot 00 v` then `98 00 06 01` |
| VPT / position | `46 01/02` → `47 01/02 p` | – | `48 01/02 p` |

Notifications use the reply opcode + 2 and share the reply layout.

## Testing

Build in a scratch folder so the repo stays clean:

```bat
cl /nologo /std:c++latest /EHsc /permissive- /utf-8 /W4 /I include /I tests ^
   tests\test_main.cpp tests\test_headphones_protocol.cpp tests\test_headphones_session.cpp ^
   src\headphones_protocol.cpp src\headphones_session.cpp src\headphones_emulator.cpp ^
   /Fo%TEMP%\hp\ /Fe:%TEMP%\hp\hp-tests.exe
```

There are 34 tests. They cover escaping, fragmented and garbage streams, bad
checksums and lengths, every parser, a notification arriving before its
reply, missing replies, a disconnect mid-query, read-only connect, confirmed
writes, preset rejection and undo, EQ coalescing, ten-band EQ, dual battery,
switch-and-pin, the two-device toggle, no replay after reconnect,
auto-reconnect to the same headset only, capability gating, v1 legacy
exclusion and redacted diagnostics.

## Known limits

* Read access was verified on a Windows WH-1000XM5 with firmware 2.4.1. Run the hardware
  trials in [V3-HEADPHONES.md](V3-HEADPHONES.md) before you advertise any
  write.
* Auto power-off shows every known option, because no per-model capability
  query is known. A code the app doesn't recognize is shown as such, not
  guessed. The ambient maximum is 20.
* Changing a setting on a WH-1000XM6 uses inquired type `0x17`, while
  reading uses `0x19`.
* Connecting to an out-of-range headset can block in SDP for several
  seconds. That happens on the worker thread, and Disconnect cancels a
  pending RFCOMM connect.
* Combo-box arrows follow the system theme where Windows exposes dark common
  controls.
* The Linux BlueZ and macOS IOBluetooth transports in `src/controls` are
  experimental. See [validation](V3-VALIDATION.md) for the actual test scope.
