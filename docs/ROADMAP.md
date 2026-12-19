# Sony Head Tracker v3.0.0 roadmap

**Implementation plan · 18 December 2026 · baseline [v2.2.0](https://github.com/NicholasSlattery/sony-head-tracker/releases/tag/v2.2.0)**

[Issue decisions](#issue-decisions) · [40 quality-of-life ideas](V3-QUALITY-OF-LIFE.md) · [Headphone controls and licensing](V3-HEADPHONES.md) · [Release checklist](#release-checklist)

The v3.0.0 scope includes tracking reliability, profiles, desktop controls,
OSC, Linux, and the full Sony sound-control feature set. Code signing and
Bose support are outside this release. See [drift calibration](DRIFT.md) and [implementation and validation](V3-VALIDATION.md)
for tested behavior and remaining hardware checks.

| Area | v3.0.0 deliverable | Remaining validation |
| --- | --- | --- |
| Tracking | Relative orientation, reset handling, stillness guard, trace replay | Compare physical drift and restart behavior on XM5, XM6 and ULT WEAR. |
| Desktop | Windows dashboard, macOS menu bar, Linux GTK app | Check high DPI, reconnects, permissions, shortcuts and game sessions. |
| Audio | Sony controls including EQ, DSEE and multipoint | Confirm each supported command on hardware and test coexistence with tracking. |
| Integrations | OpenTrack, JSON, optional OSC | Verify the intended Virtuoso preset and game output chains. |
| Distribution | Windows ZIP, Mac universal package and Linux x64 preview | Check clean installs and the complete tag workflow before publishing. |

## Issue decisions

Reviewed all [GitHub issues](https://github.com/NicholasSlattery/sony-head-tracker/issues?q=is%3Aissue)
and 45 comments at the snapshot date. Eight issues were open and three closed.
These entries retain the original triage rationale. Community results and pending PRs still
need verification against the build that ships.

| Issue | What the report tells us | Proposed work and evidence needed |
| --- | --- | --- |
| [#10](https://github.com/NicholasSlattery/sony-head-tracker/issues/10) · Open | A nod turns into roll after restart. WF-1000XM6 and XM5 users report improvement on an earlier fork. | **Release blocker.** Review [#19](https://github.com/NicholasSlattery/sony-head-tracker/pull/19) for tests, then [#25](https://github.com/NicholasSlattery/sony-head-tracker/pull/25) for the fix. Only close after retesting the combined build. |
| [#20](https://github.com/NicholasSlattery/sony-head-tracker/issues/20) · Open | WH-1000XM5 on Windows reportedly drifts about 10° in ten minutes. The attached v2.2.0 HID diagnostics show YXZ, invert YZ, smoothing 0.01. | **Release blocker for measurement.** Replay with those settings and the defaults (YXZ, XZ, 0.18). Record signed yaw change and resets. |
| [#21](https://github.com/NicholasSlattery/sony-head-tracker/issues/21) · Open | The center moves in different directions every minute or two, even after trying the axis change. Other reports include XM5 and ULT WEAR. | **Release blocker for measurement.** Separate jumps from gradual drift. Compare still, slow-turn and held-pose recordings before changing correction. |
| [#12](https://github.com/NicholasSlattery/sony-head-tracker/issues/12) · Open | On Windows 11 25H2, ULT WEAR started tracking after audio played and continued after it stopped. | **Alpha.** Test a brief silent wake on the selected endpoint and measure whether ongoing playback is needed. Preserve [macOS activation](MACOS.md#ult-wear-and-silent-a2dp-activation). |
| [#24](https://github.com/NicholasSlattery/sony-head-tracker/issues/24) · Open | Windows sees the ULT WEAR Bluetooth service but exposes neither a verified HID collection nor a Sensor API source. Repair was already tried. An XM5 user reports similar symptoms. | **Alpha.** Compare enumeration before and after audio. Identify the missing OS device even if wake fails. Do not claim #12 fixes this case. |
| [#26](https://github.com/NicholasSlattery/sony-head-tracker/issues/26) · Open | A WF-1000XM6 user reports tracking on macOS 15.8.2 and wants APL Virtuoso to receive motion. | **Beta.** Ship an optional OSC output after a real receiver test. Record the Mac report as community evidence, separate from maintainer validation. |
| [#9](https://github.com/NicholasSlattery/sony-head-tracker/issues/9) · Open | A native fork has game reports, plus failures with missing HID, permissions and outdated firmware. | **Parallel beta.** Review [#22](https://github.com/NicholasSlattery/sony-head-tracker/pull/22) against `linux-support`, then integrate with current main. Require non-root everyday use. |
| [#13](https://github.com/NicholasSlattery/sony-head-tracker/issues/13) · Open | QC Ultra was requested. A QC35 II BLE service listing alone cannot establish motion support. | **Excluded from v3.0.0.** |
| [#23](https://github.com/NicholasSlattery/sony-head-tracker/issues/23) · Completed | LinkBuds S firmware 4.3.1 on Windows 11 25H2 worked after Repair with all axes correct. Already in the README. | **Retain.** Add this combination to the upgrade and reconnect checklist. Preserve the repair step in the result. |
| [#11](https://github.com/NicholasSlattery/sony-head-tracker/issues/11) · Completed | The native macOS app and CLI shipped in 2.2.0. X-Plane was the motivating use case. | **Retain.** Test permission denial, relaunch, wake and both outputs. Record X-Plane separately if tested. |
| [#15](https://github.com/NicholasSlattery/sony-head-tracker/issues/15) · Closed as not planned | Tracking worked locally but the user expected Forza Horizon 6 to respond to port 4242. | **Help only.** Explain tracker → OpenTrack input → game-compatible output. Require actual game evidence for compatibility claims. Keep the issue closed. |

## Engineering sequence

### 1. Protect the reference frame

- [ ] Check the closing link on #19 before merging. Keep #10 open through
  hardware verification. Run the Windows and macOS suites on the combined
  changes even if GitHub reports that both branches can merge cleanly.
- [ ] Capture isolated positive and negative turns, nods and tilts at neutral
  and at a rotated starting pose. Add a combined rotation, mid-motion recenter,
  reconnect, reset-counter change and wraparound. Include missing gyro data.
- [ ] Compare [the current filter](../src/orientation.cpp) with relative
  rotation before mapping. Reset center, smoothing and bias together on a new
  reference frame. Check vector signs, quaternion and Euler output together.
  The pure-axis tests in #19 alone cannot prove the restart bug is fixed.
- [ ] Proposed acceptance test with smoothing neutralized and drift correction
  disabled — a synthetic 30° single-axis move produces the expected signed
  angle within 0.1° and under 0.1° on both other axes. Test every supported
  mapping. Repeat by hand on WF-1000XM6 and an XM5 after three reconnects.

### 2. Separate drift from recentering

- [ ] Record three ten-minute stationary runs per available headset on 2.2.0
  and the candidate. Log timestamps, pre-filter pose, gyro availability,
  filtered pose, packet gaps, reset counter and manual recenter events locally.
  Export only with consent. Replay identical inputs through both filters.
- [ ] For each uninterrupted segment, unwrap yaw across ±180°, report signed
  degrees/minute, maximum excursion and reset count. Compare the existing
  bias estimator enabled and disabled. Include a slow sweep and a deliberate
  30° look held for 60 seconds so correction cannot silently steer it home.
- [ ] Gate any new default on better median absolute drift in affected traces,
  no worse maximum excursion, and under 1° of **added** error on the held and
  slow-motion tests. Otherwise keep correction experimental, ship the report
  and quick recenter, and leave unresolved drift issues open.

### 3. Make the next recovery step obvious

- [ ] Report each observed step independently — paired headset, advertised
  service, accessible sensor, first sample, changing pose and UDP send result.
  An idle head can produce identical valid samples. Ask for a nod to test motion.
- [ ] On Windows, try playback first as a diagnostic. Offer a bounded silent
  wake only when the endpoint can be matched to the selected headset. Rescan,
  show the result, stop on disconnect or exit, and leave system volume and
  default output alone. Test another active headset, phone multipoint, sleep
  and a missing endpoint. Measure battery impact before continuous keepalive.
- [ ] Explain which device Repair will touch and why elevation is needed.
  Show before/after results, allow cancellation and offer a redacted report
  after an unsuccessful repair. Never start an automatic UAC retry loop.

### 4. Add one interoperable output

The [Virtuoso manual, §3.3.5](https://apl-hud.com/wp-content/uploads/2024/10/APL-Virtuoso-Manual.pdf#page=11)
lists APL, IEM and Nxosc profiles. Start with **one verified profile**.

- [ ] Confirm address, argument types, order, units, signs and port against
  the installed receiver version. Add a byte-level OSC fixture and loopback
  receiver test. Expose the preset and port in CLI and GUI, disabled by default.
- [ ] Fan out the same centered pose to OSC, OpenTrack and JSON. Reject port
  collisions. Isolate send failures. Verify forward, left, up, tilt and
  recenter in Virtuoso on macOS and repeat packet tests on Windows.
  Publish a tested setup recipe without emulating another manufacturer's device.

### 5. Integrate Linux in reviewable steps

- [ ] Review hidraw discovery, descriptor parsing, BlueZ attachment and
  narrowly scoped udev permissions first. Test missing node separately from
  access denied. Keep ordinary operation unprivileged.
- [ ] Reconcile #22's optional leveling and output mapping with #25 in the
  shared filter. Run the same replay and [wire tests](PROTOCOL.md) on all OSes.
- [ ] Test CLI and GTK on a Debian-family system and an immutable gaming
  distro with Wayland. Check Steam/Proton setup, reconnect, shortcut conflicts
  and an hour in a game. Start with one supported build path. Evaluate
  Flatpak only after proving device access. AirPods need independent evidence.

## Release checklist

- [ ] Walk through Q01–Q10 on a clean setup and an upgrade. Record pass,
  fail or deferred for each platform. Test OSC with a real receiver before
  advertising compatibility. Label any Linux or headphone previews clearly.
- [ ] Pass Windows, macOS, shared core, C API and sanitizer tests. Compare
  packet rate, stalls and CPU with 2.2.0 during a one-hour session, including
  disconnect/reconnect and optional control-channel failure.
- [ ] Load a backup of a 2.2.0 config. Preserve mapping, smoothing, ports,
  UI mode where available and the original file for rollback. Verify defaults
  on a fresh install and recovery from invalid settings.
- [ ] Keep loopback 4242 at 48 bytes and 4243 at JSON schema v2, including
  the deprecated alias. Test custom base ports. The app's major version
  does not require a wire-format change.
- [ ] Publish model, firmware, OS, backend, activation steps, axes, observed
  drift and test duration. Mark untested cells explicitly. Separate motion
  support from headphone settings. Check diagnostics for identifiers.
- [ ] Update [version.h](../include/sony_head_tracker/version.h), changelog,
  setup and rollback instructions. Fix Windows quick start to say **download
  and extract the Windows ZIP**. Include the linked roadmap documents in
  both packages or point packaged READMEs to the tagged online copies. Test
  links, include any required notices, and verify hashes and
  attestations.
