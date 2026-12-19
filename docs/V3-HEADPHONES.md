# Headphone controls in v3.0.0

[Back to the v3.0.0 roadmap](ROADMAP.md)

The [control engine](HEADPHONE-CONTROLS.md) runs independently of motion.
Windows exposes a native panel and tray actions. The macOS and Linux
panels use a companion that also runs in a terminal. Device support must be confirmed per model.
All of the control groups below are in v3.0.0 scope.

## Feature map

This inventory covers the [reference feature list](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/README.md)
and details visible in the [macOS UI](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/Client/macos/ContentView.swift)
and [Windows/Linux UI](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/Client/CrossPlatformGUI.cpp).
The platforms expose different controls. Treat this as a list of possibilities
to validate, with no assumption of feature parity across models.

| ID | Target | What a user should be able to do | Ship when |
| --- | --- | --- | --- |
| H01 | 3.0.0 | Pick, refresh, connect or disconnect a paired Sony headset and optionally reconnect to the last one. | A failed control connection leaves motion streaming. No automatic pairing or switching to another headset. |
| H02 | 3.0.0 | See the detected control protocol generation (v1 or v2) and available features. | Probe advertised services, handle either generation and revalidate cached capabilities after firmware or device changes. |
| H03 | 3.0.0 | Read overall battery or individual left, right and case charge levels and charging states. | Missing buds, stale data and an unavailable case are distinct from 0%. |
| H04 | 3.0.0 | Inspect codec, firmware, model, connection state and local Bluetooth details. | Codec updates after a route change. Identifiers stay hidden in shared reports and the default view. |
| H05 | 3.0.0 | Watch settings change as headset buttons or a phone change them. | Refresh and unsolicited events agree. An external change never triggers an automatic write back. |
| H06 | 3.0.0 | See battery and tracker status in the Windows tray or macOS menu bar. | Quick controls use the same state as the main window. Add ambient, voice, EQ and pinning actions only as they qualify below. |
| H07 | 3.0.0 | Resize from a narrow status view to side-by-side tracking and headphone panels. | Both layouts work with keyboard navigation, large text and no control channel. |
| H08 | 3.0.0 | Pick a system-following appearance, dark theme or distinct high-contrast accent theme. Recognize earbuds versus over-ears at a glance. | Use original artwork or system symbols. Retain text labels and a generic fallback. |
| H09 | 3.0.0 | Switch among noise cancellation, ambient sound and off. Adjust ambient level and voice focus. | Honor device-specific levels and off semantics, including models with up to 20 steps. Confirm every change on the device. |
| H10 | 3.0.0 | Select an EQ preset and see the resulting curve. | List only supported presets and preserve the previous setting for undo. |
| H11 | 3.0.0 | Tune manual EQ with five bands and Clear Bass where present, or ten bands on a capable device such as WH-1000XM6. | Show actual frequencies and limits. Preview locally, coalesce rapid changes and verify applied values after reconnect. |
| H12 | 3.0.0 | Toggle DSEE audio enhancement. | Show unavailable, off and on separately. Recheck after codec changes. |
| H13 | 3.0.0 | Adjust automatic power-off, Speak-to-Chat and adaptive volume independently. | Hide unsupported choices. A persistent preference to disable Speak-to-Chat on connect requires explicit per-device opt-in and an easy off switch. |
| H14 | 3.0.0 | Inspect connected and paired sources, current playback, local computer and pin state. Refresh and copy redacted multipoint diagnostics. | Test with a phone and computer. Suppress peer names and addresses in reports. |
| H15 | 3.0.0 | Switch playback, pin it to this computer, switch and pin together, or release the pin. | Verify the actual playing source after each action. Recover from a busy or lost connection without repeating the action. |
| H16 | 3.0.0 | Enable or disable two-device operation. | Warn about possible interruption, require confirmation, then reconnect and read back the persisted setting. |
| H17 | 3.0.0 | Set legacy sound position or VPT surround modes on compatible v1 models. | Enforce mutual exclusion and require a tested legacy headset. Do not imply motion support on an XM4. |
| H18 | Distribution | Offer native desktop access on Windows, macOS and Linux, plus convenient package installation. | Validate each OS transport independently. Consider a Homebrew cask and Linux packaging after signed or otherwise verifiable releases are repeatable. |

## Implementation boundaries

1. **Separate the two connections.** Motion uses the existing Android Head
   Tracker HID or Sensor API path. Sony settings require a separate Bluetooth
   RFCOMM service. A model may expose either, both or neither. Match the
   selected physical headset locally before enabling controls. Never infer
   motion from the availability of audio controls.
2. **Keep control traffic off the sample thread.** Use a portable protocol
   parser and per-OS transport with a bounded queue, timeouts and cancellation.
   Serialize requests, tolerate notifications arriving before replies and
   ignore replies from an old session. Publish a snapshot to the UI.
   Keep existing OpenTrack and JSON packets unchanged.
3. **Make the preview read-only for settings.** Allow the handshake, queries
   and acknowledgements needed for status. Do not send setting changes on
   launch, profile import or reconnect. Test a mock transport with fragmented
   frames, missing replies, invalid lengths and a mid-query disconnect.
4. **Gate writes twice.** Check capabilities in the UI and command layer.
   Start with one reversible ambient change on one validated model. Show
   pending state until read-back, surface rejection and refresh on timeout.
   Never use firmware changes, device impersonation or an unverified target.

### First hardware trials

| Test | Reason | Pass condition |
| --- | --- | --- |
| WH-1000XM5 on Windows | Existing motion baseline | Compare one hour of motion with controls off and on. No new stalls or resets. Battery updates while OpenTrack runs. |
| ULT WEAR on macOS and Windows | Audio activation and reconnect | Test silence, playback and power cycling. Losing RFCOMM cannot stop motion recovery. |
| WF-1000XM6 or LinkBuds S | Split battery and mixed states | Put one bud away, then both. Show only valid values. Reconnect and repeat the axis check. |
| WH-1000XM4, if available | Legacy controls without assumed tracking | Report settings and sensor availability independently. Never offer tracker repair solely because a control link exists. |
| Two paired headsets and a phone | Wrong-target and multipoint risk | Disconnect the selected device mid-action. No command reaches the other headset and no setting replays on reconnect. |

Record model, firmware, OS, control generation, supported reads, verified
writes, failure recovery and motion results separately. A working battery
read on one device does not qualify EQ or multipoint on another.

## Licensing and attribution

The [pinned repository license](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/LICENSE)
is MIT. Its copyright line names several original contributors. It requires
preserving the copyright and permission notices in copies or substantial
portions. It does not prescribe a splash screen, promotional mention, sponsor
link or named README acknowledgment. Keep this project's [MIT license](../LICENSE)
intact.

| Route | Practical rule |
| --- | --- |
| **Recommended · independent implementation** | Work from functional requirements, public protocol facts and independently captured test data. Write original code, UI copy, tests and artwork. Under [US Copyright Office guidance](https://www.copyright.gov/register/tx-programs.html), functionality and original expression are distinct. Implementing the ideas independently generally does not trigger the other project's MIT notice. |
| **Reuse or adapt source** | Record origin, revision, files and licenses. Preserve existing headers and the full applicable MIT text, including its original copyright line, in a third-party notices file in source and every distributed package containing the work. Include notices in the app resources if distributed standalone. Translation to another language is not a reason to drop notices. |
| **Assets and dependencies** | Check each separately, including the [font license](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/Client/Fonts/FontLicense.txt), [Linux build helper](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/Client/linux/FindDBus.cmake), submodules and [fixture provenance](https://github.com/AmitRajput-Dev/SonyBridge/blob/d4d1cdb9e6dedaefba0db904a2038a6c0e302a76/Client/tests/conformance/PROVENANCE.md). Use system fonts and original illustrations. Do not assume the repository license grants rights to Sony product renders or branding. |

For the implementation and redistribution notices, see [third-party notices](../THIRD_PARTY_NOTICES.txt).
