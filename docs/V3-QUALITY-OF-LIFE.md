# v3.0.0 quality-of-life checklist

[Back to the v3.0.0 roadmap](ROADMAP.md)

All 40 items target v3.0.0. This is an acceptance checklist, not a list of
hardware test results. See [platform coverage](V3-VALIDATION.md) for the
differences between Windows, macOS and Linux. Sizes estimate the complexity
of each idea from small (S) to large (L).

## First ten for v3

| ID | Size | User story | Acceptance check |
| --- | --- | --- | --- |
| Q01 | S | Download the right build | Windows instructions identify the x64 ZIP, extraction and runtime requirements. Mac instructions identify the universal ZIP and permissions. Both work from a fresh download. |
| Q02 | M | See where setup stalled | Show the first failed step from [discovery to output](ROADMAP.md#3-make-the-next-recovery-step-obvious) with one next action. Never call successful UDP sends proof that a game received them. |
| Q03 | M | Check my axes in under a minute | Guide a turn, nod and tilt with live axis bars. Flag coupling or reversal, offer retry, and save changes only after a preview. |
| Q04 | S | Center after taking my hand off the mouse | Offer an optional three-second countdown with cancel. Capture the first fresh pose after zero and show confirmation. |
| Q05 | M | Recenter without leaving a game | Make the shortcut editable, retain Ctrl+Alt+C on Windows and surface registration failures. Provide a fallback when global shortcuts are unavailable. |
| Q06 | M | Pause while looking away | Add toggle and hold-to-pause. Keep reading the sensor. Label paused output clearly, offer resume or recenter-and-resume, and test the receiver's timeout behavior. |
| Q07 | M | Reach essential controls from the tray or menu bar | Show live, paused or disconnected status, recenter, reconnect, open and quit. Explain close-to-tray on first use. Quit releases the headset. |
| Q08 | M | Verify OpenTrack setup without launching a game | Show the configured input port, link the bundled profile and guide the user through checking the moving preview in OpenTrack before choosing a game output. |
| Q09 | M | Know whether my center is drifting | Offer [lay-flat calibration](DRIFT.md), adjustable signed compensation and a timed stillness test with direction, degrees/minute, packet gaps and reference resets. Discard interrupted intervals and explain inconclusive results. |
| Q10 | S | File a useful report safely | Preview and copy the existing redacted diagnostics. Add OS-specific fields to the [compatibility form](../.github/ISSUE_TEMPLATE/compatibility_report.yml), plus audio state, firmware and steps tried. Never post automatically. |

## Setup and recovery

- [ ] **Q11 · M** Remember a preferred headset locally. If two trackers are available, ask before switching and show which device will be repaired.
- [ ] **Q12 · S** Show the next reconnect attempt as a countdown beside Retry now. Cancel it when the sensor returns.
- [ ] **Q13 · M** Detect another running bridge and offer to focus its window. Explain CLI conflicts without terminating a working session.
- [ ] **Q14 · M** Show a side-by-side before/after Repair result with a path back to diagnostics if the sensor is still missing.
- [ ] **Q15 · S** Add a short multipoint checklist for audio-only connections. Let the user retry after pausing the other source.
- [ ] **Q16 · M** Offer launch at login and start minimized independently. Provide a visible way to reverse both settings.
- [ ] **Q17 · S** Restore a stranded window to the current display when the saved monitor disappears or DPI changes.
- [ ] **Q18 · M** Make macOS permission recovery actionable with a settings shortcut, explicit recheck and relaunch guidance.

## In a game or at the mixing desk

- [ ] **Q19 · M** Save named Racing, Flight and Studio profiles. Duplicate, rename and compare with defaults. Import v2 settings as the starting profile.
- [ ] **Q20 · M** Add a profile selector to the CLI and tray. Show which settings will change before switching during a session.
- [ ] **Q21 · L** Allow opt-in profile switching for locally selected applications. Resolve conflicts when two are open and restore the previous profile on exit.
- [ ] **Q22 · M** Support controller buttons for recenter and pause with a binding test and a way to clear accidental bindings.
- [ ] **Q23 · S** Offer optional, distinct cues for recenter, disconnect and resume. Leave audio cues off for studio use.
- [ ] **Q24 · M** Add a compact always-on-top status window with packet age and connection state. Hide it with one shortcut.
- [ ] **Q25 · M** Preview raw versus smoothed motion on the same graph. Explain the current smoothing direction and let users undo the tuning session.
- [ ] **Q26 · M** Add per-output enable switches so a studio session can send only OSC. Preserve both existing outputs on upgrade.
- [ ] **Q27 · M** Edit the base port in the Windows UI. Show the derived JSON port, reject invalid pairs and detect conflicts with enabled OSC settings.
- [ ] **Q28 · M** Add a clearly labeled demo source for setup without hardware. Keep output off until explicitly enabled and stop the demo before switching to live motion.
- [ ] **Q29 · S** Provide a troubleshooting card for double filtering and double recentering across the bridge and OpenTrack.
- [ ] **Q30 · L** Add optional dead zones and gain curves per output with a live preview and a unity reset. Keep the Studio preset one-to-one and preserve unmodified telemetry.

## Accessibility, maintenance and support

- [ ] **Q31 · M** Make all controls keyboard reachable with visible focus and screen-reader names. Announce state changes without reading each sample.
- [ ] **Q32 · M** Pair color with text or symbols, use distinct graph line styles and test high contrast, reduced motion and 200% scaling.
- [ ] **Q33 · M** Pause graph rendering when hidden. Verify packet throughput and reconnect timing are unchanged while minimized.
- [ ] **Q34 · S** Add a local session summary with duration, gaps, resets and recenter count. Distinguish missing latency data from zero latency.
- [ ] **Q35 · M** Offer a bounded, opt-in trace around a failure. Show retained fields and duration, omit identifiers and let the user delete it before export.
- [ ] **Q36 · M** Preview configuration imports, highlight invalid fields and offer one-step rollback after import or reset.
- [ ] **Q37 · S** Show app version and an explicit Check releases link. Open the official download page without background polling or silent installation.
- [ ] **Q38 · M** Add an offline compatibility lookup by model, OS and firmware. Show the last successful test and any required audio or repair step.
- [ ] **Q39 · M** Package a loopback receiver self-test that checks a known pose on a temporary port without competing with the user's running receiver.
- [ ] **Q40 · M** Add a support mode that suppresses device names in screenshots and optionally omits the device name from JSON using the existing nullable field.

## Beta validation

During beta, ask testers to record time to first moving pose, number of
administrator prompts, unexpected recenters per hour and time to recover from
a power cycle. Capture the same four measures on 2.2.0 with the same headset.
Keep reports voluntary and local until shared.
