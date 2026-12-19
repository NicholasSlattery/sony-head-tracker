"""End-to-end desktop pipe checks. Only run against companion-test-server."""
import json
import subprocess
import sys
from pathlib import Path

exe = Path(sys.argv[1])
if exe.name != "companion-test-server":
    raise ValueError("This test requires the simulated Bluetooth platform")
commands = [
    "connect 0", "connect 1", "status", "ambient 8 1", "eq 2 0 1 2 1 0",
    "multipoint 0", "diagnostics", "quit",
]
result = subprocess.run([exe, "--json"], input="\r\n".join(commands) + "\r\n",
                        capture_output=True, text=True, timeout=20, check=True)
devices, failed, connected, status, ambient, eq, reject, report = map(
    json.loads, result.stdout.splitlines())
assert devices == {"devices": ['WH-1000XM5 "test"']}
assert not failed["connected"] and connected["connected"]
assert status["noise"] == "nc" and "vpt" not in status
assert ambient["noise"] == "ambient" and ambient["ambient"] == 8 and ambient["voice"]
assert eq["bass"] == 2 and eq["bands"] == [0, 1, 2, 1, 0]
assert reject["multipoint"] and "Invalid" in reject["message"]
assert "diagnostics" in report and "Pixel" not in report["diagnostics"]
assert "AC:80:0A:11:22:33" not in result.stdout
