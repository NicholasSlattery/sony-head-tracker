# Measuring and correcting yaw drift

Use **Calibration → Drift calibration** on Windows, **Drift** on macOS or
**Settings → Yaw drift** in the Linux desktop app. The default manual rate
is zero. Start with no correction when testing a different headset.

1. Start tracking and let the sensor settle for at least 30 seconds. For a
   useful comparison, leave it running for two minutes before the first test.
   A test started during warm-up can show a reading without offering to load it.
2. Lay the headphones flat on a stable surface. Leave them untouched. Keep
   audio and the Bluetooth connection in the same state throughout.
3. Try ten seconds to check stability. Use one minute or ten minutes to
   measure slow drift. The Windows app also offers 30 seconds. Retry if the
   app reports movement, an inconsistent trend or a reference change.
4. If the rate repeats, load the measurement or enter the **observed**
   direction and magnitude. A yaw reading rising from 0° to +1.2° over a
   minute means +1.2°/min. The app subtracts the correction. Do not reverse
   the sign yourself. The sign is defined by the mapped yaw reading.
5. Preview the strength. At 50%, the example subtracts 0.6°/min. At 100%
   it subtracts 1.2°/min. Apply explicitly and recenter while facing forward.
   Windows saves the adjustment with the selected profile. On Mac and Linux
   it applies across profiles. Reset to zero removes the correction.
6. Check the result in your normal wearing position. If the view now drifts
   in the opposite direction, reduce the strength or reset. Compare the live
   view or receiver while holding still. The calibration estimate accounts
   for the manual adjustment already in use, so repeated tests do not add
   that adjustment twice.

Manual compensation uses elapsed sample time and changes all orientation
outputs together. Recenter and sensor reference changes clear accumulated
offset. A gap longer than half a second adds no correction for the missing
time. The on-device gyroscope and audio settings are unchanged.

For the CLI use `bridge --yaw-drift 0.6`. The argument is the final signed
rate after applying strength, from −5 to +5 degrees per minute. Set it to 0
to disable. The Windows profile setting is used with `--profile NAME` unless
overridden by this flag.

## When to recenter instead

A **one-time shift** during startup needs a different response from steady
drift. Let the sensor settle, then recenter. In a single [XM5 test](V3-VALIDATION.md)
the first 30 seconds accounted for almost all the observed yaw change.
Extrapolating those first seconds would have introduced substantial drift in
the opposite direction. Nothing from that test is built into the default rate.

The stability checks are heuristics. A steady, deliberate turn can look like
drift. A tabletop test can differ from how the headset behaves when worn.
Manual compensation cannot repair reference jumps, varying drift or pitch
and roll errors. Keep the rate at zero if there is no repeatable trend.
