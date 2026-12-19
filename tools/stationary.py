"""Measure a stationary headset via a private, JSON-only local bridge."""
import argparse
import json
import math
import socket
import subprocess
import sys
import time
from pathlib import Path


def measure(exe, seconds, demo):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        sock.settimeout(0.5)
        args = [str(exe.resolve()), "bridge", "--private", "--no-opentrack",
                "--port", str(sock.getsockname()[1] - 1), "--seconds", str(seconds)]
        if demo:
            args += ["--demo", "--send-demo"]
        print("Synthetic motion" if demo else "Keep the headset still.", flush=True)
        with subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as proc:
            start = time.monotonic()
            first = last = None
            count = gaps = resets = 0
            yaw = peak = 0.0
            longest = 0.0
            next_report = 15
            try:
                while proc.poll() is None:
                    now = time.monotonic()
                    if now - start > seconds + 15 or (first is None and now - start > 15):
                        break
                    try:
                        sample = json.loads(sock.recv(8192))
                    except socket.timeout:
                        continue
                    now = time.monotonic()
                    if sample.get("version") != 2 or sample.get("device") is not None:
                        raise RuntimeError("Expected anonymized v2 telemetry")
                    angle = sample["yprDegrees"][0]
                    reset = sample["resetCounter"]
                    if last is None:
                        first = now
                    else:
                        longest = max(longest, now - last)
                        gaps += now - last > 0.5
                        resets += reset != previous_reset
                        yaw += math.remainder(angle - previous_yaw, 360.0)
                        peak = max(peak, abs(yaw))
                    last, previous_yaw, previous_reset = now, angle, reset
                    count += 1
                    if now - first >= next_report:
                        print(f"{next_report}s  samples={count} yaw={yaw:+.3f} deg "
                              f"resets={resets} gaps={gaps}", flush=True)
                        next_report += 15
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait()
            if count < 2:
                print("No usable signal. Check the sensor connection and other running bridges.")
                return 2
            duration = last - first
            print(f"{duration:.2f}s  samples={count} rate={(count-1)/duration:.2f}/s "
                  f"peak={peak:.3f} deg yaw={yaw:+.3f} deg "
                  f"longest_interval={longest:.3f}s resets={resets} gaps={gaps}")
            if gaps or resets or duration < seconds * 0.95 or proc.returncode:
                print("Inconclusive. Interrupted or incomplete interval.")
                return 3
            print(f"Mean yaw change {yaw*60/duration:+.4f} degrees per minute")
            return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path, help="Path to the v3 bridge executable")
    parser.add_argument("--seconds", type=int, default=600)
    parser.add_argument("--demo", action="store_true", help="Exercise with the Windows demo source")
    opts = parser.parse_args()
    if opts.seconds < 2:
        parser.error("Measure at least two seconds.")
    sys.exit(measure(opts.exe, opts.seconds, opts.demo))
