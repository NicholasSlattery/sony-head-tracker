# AirPods on Linux — status and how to help

**Status: not implemented. Investigation stage, and it needs someone who owns
AirPods.** Nothing in the shipped app talks to AirPods; this document covers an
experimental capture tool (`tools/airpods-probe.cpp`) that exists to gather the
data an implementation would need.

The README says AirPods "can't work" on Windows. That is a Windows statement, and
this document is the Linux footnote to it: on Linux the blocker that makes it
impossible on Windows simply does not exist.

## Why Linux can do this and Windows cannot

AirPods do not implement the Android Head Tracker HID protocol that this app uses
for Sony headsets. Head tracking, ear detection and ANC all travel over **Apple's
proprietary accessory protocol (AAP)**, on a raw Bluetooth Classic L2CAP channel
at **PSM `0x1001`**.

On Windows, custom Bluetooth Classic L2CAP channels can only be opened by a
kernel-mode profile driver. This project will never ship a kernel driver, so on
Windows that is the end of the road.

On Linux, BlueZ exposes L2CAP as an ordinary socket:

```c
int fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET, BTPROTO_L2CAP);
connect(fd, ...);   /* sockaddr_l2 with l2_psm = 0x1001 */
```

No kernel driver, and no root: `0x1001` is a dynamic PSM and we connect rather
than bind, so `CAP_NET_BIND_SERVICE` does not apply. This has been verified on
real hardware — a non-Apple headset answers the connect with `ECONNREFUSED`,
which proves the socket path and address encoding are correct.

## What is known, and what is not

Known and reasonably solid — the connection sequence. Every packet is framed as a
4-byte header `04 00 04 00`, then a 2-byte little-endian opcode, then payload:

| Step | Bytes |
| ---- | ----- |
| Handshake | `00 00 04 00 01 00 02 00 00 00 00 00 00 00 00 00` |
| Handshake reply | starts `01 00 04 00` |
| Set specific features | `04 00 04 00 4D 00 D7 00 00 00 00 00 00 00` |
| Request notifications | `04 00 04 00 0F 00 FF FF FF FF FF` |
| Start head tracking | `04 00 04 00 17 00 00 00 10 00 10 00 08 A1 02 42 0B 08 0E 10 02 1A 05 01 40 9C 00 00` |

Head-tracking data arrives as opcode `0x17`, at least 70 bytes.

**Not known — the orientation format, which is the part that matters.** The only
public decode (LibrePods, found on AirPods Pro 2) reads three 16-bit values at
offsets 43/45/47 and derives:

```
pitch = (o2 + o3) / 2 / 32000 * 180
yaw   = (o2 - o3) / 2 / 32000 * 180
```

Three things about that are worth being blunt about:

1. **There is no roll axis.** Only yaw and pitch come out of it. This app emits
   yaw, pitch and roll; AirPods would be a two-axis device unless a better decode
   is found.
2. **The third value is read and discarded.** Its meaning is unknown.
3. **The scaling is a fit, not a derivation.** `/32000*180` and the neutral offset
   are magic numbers, and the neutral pose is established by averaging the first
   ten samples, so there is no absolute reference.

That is enough for a working head tracker after recentering, which this app does
anyway. It is not enough to call the format understood, and the offsets come from
one model — they may not hold for AirPods Pro, Max, or the 4th generation.

So the goal of the capture tool is not to confirm LibrePods' offsets. It is to
collect enough real data to derive the format independently.

## Running the capture tool (this is the part we need help with)

Build it — no extra dependencies, just a C++20 compiler:

```bash
make airpods-probe
```

Connect your AirPods first (playing audio through them is the surest way), then:

```bash
./build/airpods-probe --seconds 60
```

While it runs, **move your head deliberately**: slow turns left and right, then
slow nods up and down, then tilt your head side to side towards each shoulder,
each for about ten seconds, pausing between them. The pauses and the separation
matter more than the range — they are what makes each axis identifiable in the
capture.

It writes `airpods-capture.log`. Attach that file to the issue.

If no head-tracking packets arrive, that is still a useful result, and the log is
still worth attaching. Two things are worth trying first:

```bash
./build/airpods-probe --alt --seconds 60
```

and making sure spatial audio / head tracking is enabled for the AirPods (it may
need switching on once from an Apple device).

The tool never writes to the AirPods' configuration. It opens a channel, asks for
the head-tracking stream, and records what comes back.

## Analysing a capture

The analysis half needs no hardware, so anyone can run it on someone else's log:

```bash
./build/airpods-probe --analyse airpods-capture.log
```

It reads every 16-bit little-endian field at **every** byte offset and ranks them.
Two details make the ranking trustworthy:

- **Every offset, not every other one.** The known orientation fields sit at odd
  offsets (43/45/47), so a two-byte stride would miss them entirely.
- **Ranked by smoothness, not by variance.** A 16-bit read straddling two adjacent
  fields swings the whole `int16` range and therefore has *higher* variance than
  the real fields — on test data the misaligned offsets 42/44/46 outranked the
  genuine 43/45/47 on variance alone. Dividing spread by per-sample jitter fixes
  this: a real sensor moves smoothly between samples, a misaligned read jumps.
  Real fields separate from misaligned ones by roughly 20x on the resulting score.

A field that ranks high and whose movement lines up with a motion the tester was
performing at that moment is an orientation axis.

## If and when this becomes a feature

The app's pipeline is transport-agnostic: `MotionSample` in
`include/sony_head_tracker/types.hpp` carries no HID or Bluetooth state, so
recentering, smoothing, axis mapping and the UDP output all work unchanged on
samples from any source. An AirPods backend would sit beside the hidraw backend
and emit `MotionSample`s, with `angularVelocity` and `acceleration` left empty and
roll fixed at zero until a decode for it exists.

The capture tool deliberately shares no code with the app and is not installed by
`make install`.

## Credit and licensing

The packet constants and field offsets recorded here were reverse engineered by
[LibrePods](https://github.com/librepods-org/librepods) and by pabloaul's
[`rtbuddy` Wireshark dissector](https://github.com/pabloaul/apple-wireshark/tree/main/plugins/rtbuddy).

LibrePods is GPL-3.0 and this project is MIT. **No LibrePods code is copied.**
What is used here are the wire facts — byte sequences, opcode numbers, field
offsets — which describe an interface rather than an implementation; the code in
`tools/airpods-probe.cpp` is this project's own. Anyone extending this work should
keep that boundary.
