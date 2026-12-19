# Local headphone companion protocol

Start `sony-headphones --json` as a long-running child. Communicate through
UTF-8 pipes, one line per command, one JSON object per response. No network.
Send only one command at a time. Wait asynchronously for each response and
disable edits until read-back completes. Writes are never automatic.

The first output line is `{"devices":["WH-1000XM5","WF-1000XM5"]}`.
An empty list is valid. Send `connect 1` to select the first device. The
index is one-based. Use `quit` to terminate and restart to refresh the list.
No output follows quit. On EOF discard the session. A connection failure
returns a disconnected status with a message. Display it and allow retry.

After connecting send `status` for a cached snapshot, `refresh` to re-read
settings or `sources` to re-read playback sources. Periodic status requests
are safe. Each response is an object like this, including after edits.

```json
{"connected":true,"summary":"WH-1000XM5 | 47% | AAC","message":"Connected","firmware":"2.4.1","noise":"nc","ambient":12,"ambientMax":20,"voice":false,"preset":1,"presets":[{"id":1,"name":"Bright"}],"bands":[0,1,2,1,0],"frequencies":[400,1000,2500,6300,16000],"min":-10,"max":10,"bass":2,"dsee":true,"speak":false,"adaptive":false,"power":0,"powerOptions":["Off"],"multipoint":false,"pin":false,"sources":[{"name":"Phone","playing":true,"connected":true}],"canSwitch":true,"vpt":0,"vptOptions":["Off"],"position":0,"positionOptions":["Off"]}
```

Only `connected`, `summary` and `message` are guaranteed. Hide missing fields.
All option lists use zero-based indices except presets, which use explicit
IDs, and sources, which use one-based indices. The following commands send
changes. A failed command returns current state with an explanatory message.

- `nc`, `off`, `ambient LEVEL VOICE` correspond to noise values nc, off and
  ambient. Use LEVEL 1 to ambientMax and VOICE 0 or 1 (0 if unavailable).
- `preset ID`, `eq BASS BAND...` (omit BASS if missing), `undo`. Bass uses
  -10 to 10. Send a complete EQ edit only on user confirmation.
- `dsee 0/1`, `speak 0/1`, `adaptive 0/1`, `power INDEX`.
- `pin 0/1`, `switch SOURCE_NUMBER`, `fix SOURCE_NUMBER` (switch and pin).
  Only offer switch when canSwitch is true, and fix also requires pin.
- `multipoint 0/1 confirm` requires explicit confirmation about interrupted audio.
- `vpt INDEX` or `position INDEX` for legacy effects.
- `diagnostics` adds a redacted string named `diagnostics` to the response.
  Display for review before copying. Never upload automatically.
