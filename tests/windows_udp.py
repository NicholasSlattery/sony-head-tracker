"""Exercise the real Windows CLI using only loopback ports and generated poses."""
import json
import math
from pathlib import Path
import socket
import struct
import subprocess
import sys

exe = str(Path(sys.argv[1] if len(sys.argv)>1 else "sony-head-tracker.exe").resolve())

def run(*args, expected=0):
    result = subprocess.run([exe, "bridge", "--demo", "--seconds", "1", *args],
                            capture_output=True, timeout=12)
    assert result.returncode == expected, (result.returncode, result.stderr)

def read(sock):
    sock.settimeout(.15)
    try:
        return sock.recv(8192)
    except socket.timeout:
        return None

def sockets():
    for _ in range(100):
        items = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(3)]
        try:
            items[0].bind(("127.0.0.1", 0))
            base = items[0].getsockname()[1]
            if base < 65534:
                items[1].bind(("127.0.0.1", base+1))
                items[2].bind(("127.0.0.1", base+2))
                return base, items
        except OSError:
            pass
        for s in items:
            s.close()
    raise RuntimeError("Could not reserve adjacent loopback ports")

for mode in ("preview", "all", "osc", "gain"):
    base, receivers = sockets()
    args = ["--port", str(base), "--osc", str(base+2)]
    if mode != "preview":
        args.append("--send-demo")
    if mode == "gain":
        args.extend(["--gain", "2", "--dead-zone", "0.5"])
    if mode == "osc":
        args.extend(["--no-json", "--no-opentrack"])
    try:
        run(*args)
        a,b,c = map(read, receivers)
        if mode == "preview":
            assert a is b is c is None
        elif mode == "osc":
            assert a is b is None and len(c)==28
        else:
            for i in range(8):
                assert c[:16] == b"/ypr" + bytes(4) + b",fff" + bytes(4)
                pose = struct.unpack("<6d",a)
                osc = struct.unpack(">3f",c[16:])
                data = json.loads(b)
                assert pose[:3] == (0,0,0) and data["version"] == 2
                for x,y,z in zip(pose[3:],osc,data["yprDegrees"]):
                    expected = math.copysign(max(0,abs(y)-.5)*2,y) if mode=="gain" else y
                    assert math.isclose(x,expected,abs_tol=.0001) and math.isclose(y,z,abs_tol=.001)
                a,b,c = map(read,receivers)
            assert any(osc)
    finally:
        for s in receivers:
            s.close()
run("--osc","4242",expected=1)
run("--osc","4243",expected=1)
run("--osc","65536",expected=1)
run("--axis-map","XXX",expected=1)
run("--smoothing","nan",expected=1)
run("--gain","inf",expected=1)
run("--yaw-drift","5.01",expected=1)
run("--yaw-drift","-5.01",expected=1)
run("--yaw-drift","nan",expected=1)
run("--yaw-drift","-1.5")
print("PASS: demo isolation, OSC-only routing, matching real datagrams and invalid ports")
