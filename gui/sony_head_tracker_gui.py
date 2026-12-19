#!/usr/bin/env python3
"""
Sony Head Tracker - GTK4 / libadwaita desktop front end.

A friendly, clickable wrapper around the `sony-head-tracker` CLI for people who
don't want a terminal. It runs the CLI's `probe` and `bridge` commands, reads the
JSON telemetry the bridge emits on UDP, and shows a live attitude indicator plus
yaw/pitch/roll. It does not link the C++ code, so it stays decoupled from the build.

Requires: python-gobject, gtk4, libadwaita. Run with `make gui` or directly.
"""
from __future__ import annotations

import json
import math
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

import gi


def _report_without_gtk(msg: str):
    """Last-resort error path for when GTK itself is unusable, so this cannot use
    any GTK call. The desktop entry is Terminal=false, so stderr alone is unseen."""
    print(msg, file=sys.stderr)
    for argv in (["zenity", "--error", "--no-wrap", "--text", msg],
                 ["kdialog", "--error", msg],
                 ["notify-send", "Sony Head Tracker", msg]):
        if shutil.which(argv[0]):
            subprocess.run(argv, check=False)
            break
    raise SystemExit(1)


# The GTK and libadwaita typelibs are packaged separately from the libraries on
# Debian and Ubuntu (gir1.2-gtk-4.0, gir1.2-adw-1), so a missing one is common and
# would otherwise be an unreadable traceback that no menu launcher ever displays.
try:
    gi.require_version("Gtk", "4.0")
    gi.require_version("Adw", "1")
    from gi.repository import Adw, Gio, GLib, Gtk, Gdk  # noqa: E402
except (ImportError, ValueError) as exc:
    _report_without_gtk(
        "Sony Head Tracker could not load GTK 4 and libadwaita.\n"
        f"({exc})\n\n"
        "Install the GObject introspection data for them:\n"
        "  Debian and Ubuntu: sudo apt install python3-gi gir1.2-gtk-4.0 gir1.2-adw-1\n"
        "  Fedora:            sudo dnf install python3-gobject gtk4 libadwaita\n"
        "  Arch:              sudo pacman -S python-gobject gtk4 libadwaita\n\n"
        "The command line bridge does not need any of this:\n"
        "    sony-head-tracker bridge")

# "Adw 1" pins the API series, not the release, so an older libadwaita imports
# fine and then dies with a bare AttributeError deep in the UI. Several current
# LTS releases still ship 1.1 or 1.2 (Ubuntu 22.04, Debian 12 and derivatives,
# openSUSE Leap 15.5), so check up front and say something useful instead.
APP_ID = "io.github.sonyheadtracker"


def _fatal_startup(msg: str):
    """Report a startup blocker so the user actually sees it. The desktop entry is
    Terminal=false, so writing to stderr alone means someone launching from the
    application menu gets no window and no message at all."""
    print(msg, file=sys.stderr)
    try:
        if Gtk.init_check():
            app = Gtk.Application(application_id=APP_ID + ".Error",
                                  flags=Gio.ApplicationFlags.NON_UNIQUE)

            def show(a):
                w = Gtk.Window(application=a, title="Sony Head Tracker",
                               default_width=470, resizable=False)
                label = Gtk.Label(label=msg, wrap=True, selectable=True, xalign=0)
                for side in ("top", "bottom", "start", "end"):
                    getattr(label, "set_margin_" + side)(24)
                w.set_child(label)
                w.present()

            app.connect("activate", show)
            app.run(None)
            raise SystemExit(1)
    except SystemExit:
        raise
    except Exception:  # noqa: BLE001
        pass
    for argv in (["zenity", "--error", "--no-wrap", "--text", msg],
                 ["kdialog", "--error", msg],
                 ["notify-send", "Sony Head Tracker", msg]):
        if shutil.which(argv[0]):
            subprocess.run(argv, check=False)
            break
    raise SystemExit(1)


_ADW = (Adw.get_major_version(), Adw.get_minor_version())
if _ADW < (1, 4):
    # Deliberately does NOT suggest the AppImage. It cannot bundle glibc, and every
    # release shipping libadwaita < 1.4 also ships a glibc older than the one these
    # binaries are built against, so that advice would send the user in a circle.
    _fatal_startup(
        f"The Sony Head Tracker desktop app needs libadwaita 1.4 or newer.\n"
        f"This system has {_ADW[0]}.{_ADW[1]}.{Adw.get_micro_version()}.\n\n"
        "The command line bridge does not need libadwaita and works here:\n"
        "    sony-head-tracker bridge\n\n"
        "For the desktop app, use a release that ships libadwaita 1.4 or newer:\n"
        "Ubuntu 24.04+, Debian 13+, Fedora 39+, openSUSE Tumbleweed, or a rolling\n"
        "distribution such as Arch, CachyOS or EndeavourOS.")

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
CONFIG_PATH = Path(GLib.get_user_config_dir()) / "sony-head-tracker" / "gui.json"


def _data_dir() -> Path:
    """Directory holding scripts/ and extras/. When installed system-wide the GUI
    script sits at the data root (e.g. /usr/share/sony-head-tracker/) with those
    beside it; in a repo checkout gui/ is one level below that root."""
    if (SCRIPT_DIR / "scripts").is_dir():
        return SCRIPT_DIR
    return REPO_ROOT


DATA_DIR = _data_dir()
SCRIPTS_DIR = DATA_DIR / "scripts"
EXTRAS_DIR = DATA_DIR / "extras"

KEYS = ("yaw", "pitch", "roll")

DEFAULTS = {
    "port": 4242,
    "osc": 0,
    "gain": 1.0,
    "dead_zone": 0.0,
    "open_track": True,
    "private": False,
    "axis_map": "YXZ",
    "invert_x": True,
    "invert_y": False,
    "invert_z": True,
    "smoothing": 0.18,
    # Final Euler-space correction the bridge applies live (identity by default, so
    # it changes nothing until Calibrate runs). out_sign flips Yaw/Pitch/Roll;
    # out_src reassigns which base axis feeds each output. Sent over the control
    # socket, so changing it never restarts the stream.
    "out_src": [0, 1, 2],
    "out_sign": [1, 1, 1],
    "auto_start": False,     # start tracking automatically once the headset is ready
    # Manual yaw drift correction (FilterConfig::yawDriftDegreesPerMinute). Never set
    # automatically: only the explicit Apply / Reset buttons in Yaw drift change it.
    # yaw_drift is the APPLIED value (measured rate x strength), in degrees/minute of
    # observed drift; positive cancels yaw that creeps upward.
    "yaw_drift": 0.0,
    "yaw_drift_measured": 0.0,   # observed rate the applied value was derived from
    "yaw_drift_strength": 100,   # percent of the measured rate that is applied
}

YAW_DRIFT_LIMIT = 5.0  # deg/min, matches the bridge's accepted range


def clamp_yaw_drift(value) -> float:
    try:
        v = float(value)
    except (TypeError, ValueError):
        return 0.0
    if not math.isfinite(v):
        return 0.0
    return max(-YAW_DRIFT_LIMIT, min(YAW_DRIFT_LIMIT, v))


def describe_drift(rate: float) -> str:
    if abs(rate) < 0.005:
        return "none"
    direction = "yaw increasing (+)" if rate > 0 else "yaw decreasing (\u2212)"
    return f"{abs(rate):.3f}\u00b0/min, {direction}"


def find_tracker_binary() -> str | None:
    for cand in (
        os.environ.get("SONY_HEAD_TRACKER_BIN"),
        str(REPO_ROOT / "build" / "sony-head-tracker"),
        shutil.which("sony-head-tracker"),
    ):
        if cand and Path(cand).is_file() and os.access(cand, os.X_OK):
            return cand
    return None


def load_config() -> dict:
    cfg = dict(DEFAULTS)
    try:
        cfg.update(json.loads(CONFIG_PATH.read_text()))
    except Exception:
        pass
    return cfg


def save_config(cfg: dict) -> None:
    try:
        CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
        CONFIG_PATH.write_text(json.dumps(cfg, indent=2))
    except Exception:
        pass


def steam_roots() -> list[Path]:
    roots: list[Path] = []
    for r in ("~/.local/share/Steam", "~/.steam/steam", "~/.steam/root",
              "~/.var/app/com.valvesoftware.Steam/data/Steam"):
        p = Path(r).expanduser()
        if (p / "steamapps").is_dir():
            rp = p.resolve()
            if rp not in roots:
                roots.append(rp)
    return roots


def steam_libraries() -> list[Path]:
    libs: list[Path] = []
    for root in steam_roots():
        if root not in libs:
            libs.append(root)
        vdf = root / "steamapps" / "libraryfolders.vdf"
        try:
            for m in re.finditer(r'"path"\s+"([^"]+)"', vdf.read_text()):
                p = Path(m.group(1))
                if (p / "steamapps").is_dir() and p not in libs:
                    libs.append(p)
        except Exception:
            pass
    return libs


_TOOL_APPIDS = {"228980"}  # Steamworks Common Redistributables (not a game)


def list_proton_games() -> list[tuple[str, str]]:
    """Return (appid, name) for installed Steam games that run under Proton (have a
    compatdata prefix), so the user can pick one instead of typing an AppID."""
    games: dict[str, str] = {}
    for lib in steam_libraries():
        sa = lib / "steamapps"
        try:
            manifests = list(sa.glob("appmanifest_*.acf"))
        except Exception:
            continue
        for acf in manifests:
            try:
                text = acf.read_text(errors="ignore")
            except Exception:
                continue
            aid = re.search(r'"appid"\s+"(\d+)"', text)
            nm = re.search(r'"name"\s+"([^"]+)"', text)
            if not aid or not nm:
                continue
            appid, name = aid.group(1), nm.group(1)
            if appid in _TOOL_APPIDS or appid in games:
                continue
            if "Proton" in name or "Steam Linux Runtime" in name:
                continue
            if (sa / "compatdata" / appid / "pfx").is_dir():
                games[appid] = name
    return sorted(games.items(), key=lambda g: g[1].lower())


def add_escape_to_close(window):
    """Close `window` when Escape is pressed (Adw.Window doesn't do this itself)."""
    ctrl = Gtk.EventControllerKey()

    def on_key(_c, keyval, _keycode, _state):
        if keyval == Gdk.KEY_Escape:
            window.close()
            return True
        return False

    ctrl.connect("key-pressed", on_key)
    window.add_controller(ctrl)


RULE_NAME = "70-sony-head-tracker.rules"
RULE_DEST = "/etc/udev/rules.d/" + RULE_NAME
_EOF = "SONY_HEAD_TRACKER_EOF"


def read_rule_text() -> str:
    """The udev rule's contents, read as the user. Never let root read this path:
    inside an AppImage it lives on a squashfuse mount root cannot see."""
    try:
        return (EXTRAS_DIR / RULE_NAME).read_text()
    except Exception:  # noqa: BLE001
        # Minimal equivalent, so the app still works if extras/ is missing.
        return (
            "# Sony head tracker: let the logged-in user read /dev/hidraw*.\n"
            'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="0005:054C:*", TAG+="uaccess"\n'
            'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="0003:054C:*", TAG+="uaccess"\n'
            'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="0005:054C:*", GROUP="input", MODE="0660"\n'
            'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="0003:054C:*", GROUP="input", MODE="0660"\n'
        )


def grant_script(rule_text: str) -> str:
    """The privileged shell program. The rule travels in a quoted heredoc, so no
    path is interpolated into a root shell (that also fixes paths containing a
    quote) and root never has to read a file the user owns. udevadm failures use
    '||' markers so a reload problem is not reported as 'the rule failed'."""
    return (
        "set -e\numask 022\nmkdir -p /etc/udev/rules.d\n"
        f"cat > {RULE_DEST} <<'{_EOF}'\n{rule_text.rstrip()}\n{_EOF}\n"
        f"chmod 0644 {RULE_DEST}\n"
        "echo SHT-RULE-INSTALLED\n"
        "udevadm control --reload-rules || echo SHT-RELOAD-FAILED\n"
        "udevadm trigger --subsystem-match=hidraw --action=add || echo SHT-TRIGGER-FAILED\n"
    )


def manual_grant_command(rule_text: str) -> str:
    """A copy-paste equivalent that always works, in any layout (source checkout,
    system install, AppImage) because it embeds the rule instead of a path."""
    return (
        f"sudo tee {RULE_DEST} > /dev/null <<'{_EOF}'\n{rule_text.rstrip()}\n{_EOF}\n"
        "sudo udevadm control --reload-rules\n"
        "sudo udevadm trigger --subsystem-match=hidraw --action=add"
    )


def classify_pkexec_failure(rc: int, err: str) -> tuple[str, str]:
    """Map a pkexec failure to (banner title, detailed explanation)."""
    e = err or ""
    if rc == -2:
        return ("This app could not ask for your password.",
                "pkexec is missing. Install it: 'sudo apt install policykit-1' on Debian and Ubuntu, "
                "'sudo dnf install polkit' on Fedora, 'sudo pacman -S polkit' on Arch. "
                "Or just run the command below in a terminal.")
    if rc == -1:
        return ("The password request timed out.",
                "No answer came back. If you started this app from a terminal, the prompt may be "
                "waiting in that terminal window. Otherwise use the command below.")
    if rc == 126 or "dismissed" in e.lower():
        return ("The password request was cancelled.",
                "Nothing was changed. Press Grant device access to try again, or use the command below.")
    if "No authentication agent found" in e:
        return ("This desktop session has no password agent running.",
                "polkit needs an authentication agent (polkit-gnome, polkit-kde-agent-1, lxpolkit). "
                "Minimal window managers often do not start one. The command below avoids polkit entirely.")
    if "Not authorized" in e:
        return ("polkit refused the request for this account.",
                "Your user may not be an administrator. On Debian and Ubuntu that is the 'sudo' group, "
                "on Fedora and Arch it is 'wheel'. The command below uses sudo instead.")
    if "must be setuid root" in e:
        return ("pkexec is installed but not set up correctly on this system.",
                "Its setuid bit is missing, which is a distro packaging problem. Use the command below.")
    first = (e.strip().splitlines() or [""])[0][:300]
    return (f"Could not grant access (exit code {rc}).",
            (first or "No error output was produced.") + "\n\nThe command below does the same thing manually.")


def parse_tracker(probe_out: str) -> dict | None:
    """Pull the verified tracker's node and ids out of `probe` output."""
    node, vid, pid, best = None, None, None, None
    for line in (probe_out or "").splitlines():
        m = re.match(r"^HID (/dev/hidraw\d+)", line.strip())
        if m:
            node, vid, pid = m.group(1), None, None
        m = re.search(r"VID/PID ([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})", line)
        if m and node:
            vid, pid = m.group(1), m.group(2)
        if "verified Android tracker: yes" in line and node:
            best = {"path": node, "vid": vid or "", "pid": pid or ""}
    return best


def hidraw_parent_name(dev_path: str) -> str | None:
    """The parent HID kernel name (BBBB:VVVV:PPPP.NNNN) a udev rule matches on."""
    try:
        node = os.path.basename(dev_path)
        return os.path.basename(os.path.realpath(f"/sys/class/hidraw/{node}/device"))
    except Exception:  # noqa: BLE001
        return None


def rule_patterns(rule_text: str) -> set[str]:
    return set(re.findall(r'KERNELS=="([^"]+)"', rule_text or ""))


def rule_covers(parent: str, patterns: set[str]) -> bool:
    import fnmatch
    return any(fnmatch.fnmatchcase(parent.upper(), p.upper()) for p in patterns)


def extra_rule_stanza(parent: str) -> str | None:
    """Build rule lines matching THIS headset, for a device the bundled rule misses."""
    m = re.match(r"^([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4}):", parent or "")
    if not m:
        return None
    bus, vid = m.group(1), m.group(2)
    return (f"\n# Added for a headset that the default rules did not match ({parent}).\n"
            f'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="{bus}:{vid}:*", TAG+="uaccess"\n'
            f'KERNEL=="hidraw*", SUBSYSTEM=="hidraw", KERNELS=="{bus}:{vid}:*", GROUP="input", MODE="0660"\n')


def in_input_group() -> bool:
    try:
        import grp
        return grp.getgrnam("input").gr_gid in os.getgroups()
    except Exception:  # noqa: BLE001
        return False


def session_is_active() -> bool | None:
    """Whether logind considers this session active (uaccess grants nothing if not)."""
    sid = os.environ.get("XDG_SESSION_ID")
    if not sid or not shutil.which("loginctl"):
        return None
    try:
        r = subprocess.run(["loginctl", "show-session", sid, "-p", "Active", "--value"],
                           capture_output=True, text=True, timeout=5)
        out = (r.stdout or "").strip().lower()
        return True if out == "yes" else (False if out == "no" else None)
    except Exception:  # noqa: BLE001
        return None


def shortest_angle_lerp(current: float, target: float, t: float) -> float:
    """Interpolate degrees along the shortest path (handles the +/-180 wrap)."""
    delta = (target - current + 180.0) % 360.0 - 180.0
    return current + delta * t


class AttitudeIndicator(Gtk.DrawingArea):
    """An artificial-horizon widget: roll rotates the horizon, pitch slides it,
    yaw is shown as a heading. Fixed centre reticle. Cairo-drawn, no assets."""

    def __init__(self):
        super().__init__()
        self.set_content_width(360)
        self.set_content_height(300)
        self.set_hexpand(True)
        self.set_vexpand(True)
        self.yaw = 0.0
        self.pitch = 0.0
        self.roll = 0.0
        self.active = False
        self.set_draw_func(self._draw)

    def _draw(self, area, cr, width, height, *_):
        radius = 18
        self._rounded_rect(cr, 0, 0, width, height, radius)
        cr.clip()

        if not self.active:
            cr.set_source_rgb(0.13, 0.14, 0.17)
            cr.paint()
            cr.set_source_rgba(1, 1, 1, 0.35)
            cr.select_font_face("sans-serif", 0, 0)
            cr.set_font_size(15)
            text = "Not tracking"
            ext = cr.text_extents(text)
            cr.move_to(width / 2 - ext.width / 2, height / 2)
            cr.show_text(text)
            return

        cx, cy = width / 2, height / 2
        pitch_px_per_deg = height / 70.0

        cr.save()
        cr.translate(cx, cy)
        # Display-only: tilt the horizon the intuitive way for a head tilt. This
        # does not affect the values sent to the game; it is purely the on-screen
        # artificial-horizon feedback.
        cr.rotate(math.radians(self.roll))
        cr.translate(0, self.pitch * pitch_px_per_deg)

        big = max(width, height) * 2.4
        # Sky
        sky = self._gradient(0, -big, 0, 0, (0.15, 0.45, 0.75), (0.42, 0.68, 0.92))
        cr.set_source(sky)
        cr.rectangle(-big, -big, 2 * big, big)
        cr.fill()
        # Ground
        ground = self._gradient(0, 0, 0, big, (0.36, 0.26, 0.15), (0.20, 0.13, 0.07))
        cr.set_source(ground)
        cr.rectangle(-big, 0, 2 * big, big)
        cr.fill()
        # Horizon line
        cr.set_source_rgb(1, 1, 1)
        cr.set_line_width(2)
        cr.move_to(-big, 0)
        cr.line_to(big, 0)
        cr.stroke()
        # Pitch ladder
        cr.set_line_width(1.4)
        cr.select_font_face("sans-serif", 0, 0)
        cr.set_font_size(11)
        for deg in range(-60, 61, 10):
            if deg == 0:
                continue
            y = -deg * pitch_px_per_deg
            half = 34 if deg % 20 == 0 else 20
            cr.set_source_rgba(1, 1, 1, 0.85)
            cr.move_to(-half, y)
            cr.line_to(half, y)
            cr.stroke()
            if deg % 20 == 0:
                label = str(abs(deg))
                cr.move_to(half + 6, y + 4)
                cr.show_text(label)
                cr.move_to(-half - 6 - cr.text_extents(label).width, y + 4)
                cr.show_text(label)

        # Landmarks (trees) on the horizon: they scroll horizontally as you yaw, so
        # left/right head movement is obvious. Placed at fixed world angles.
        fov = 90.0
        px_per_deg = width / fov
        for ang in range(0, 360, 15):
            d = ((ang - self.yaw + 180) % 360) - 180
            if abs(d) > fov / 2 + 6:
                continue
            x = d * px_per_deg
            h = 15 + 5 * ((ang // 15) % 3)
            cr.set_source_rgb(0.30, 0.21, 0.12)
            cr.rectangle(x - 1.3, -h * 0.30, 2.6, h * 0.30)
            cr.fill()
            cr.set_source_rgb(0.16, 0.47, 0.22)
            cr.move_to(x, -h)
            cr.line_to(x - h * 0.42, -h * 0.26)
            cr.line_to(x + h * 0.42, -h * 0.26)
            cr.close_path()
            cr.fill()
        cr.restore()

        # Fixed centre reticle (amber)
        cr.set_source_rgb(0.96, 0.72, 0.24)
        cr.set_line_width(3)
        cr.move_to(cx - 46, cy)
        cr.line_to(cx - 16, cy)
        cr.move_to(cx + 16, cy)
        cr.line_to(cx + 46, cy)
        cr.move_to(cx, cy - 16)
        cr.line_to(cx, cy - 4)
        cr.stroke()
        cr.arc(cx, cy, 3.5, 0, 2 * math.pi)
        cr.fill()

        # Roll arc + pointer at top
        cr.set_source_rgba(1, 1, 1, 0.9)
        cr.set_line_width(2)
        arc_r = min(width, height) / 2 - 14
        cr.arc(cx, cy, arc_r, math.radians(-125), math.radians(-55))
        cr.stroke()
        for tick in (-60, -45, -30, -15, 0, 15, 30, 45, 60):
            a = math.radians(-90 + tick)
            r1 = arc_r
            r2 = arc_r - (10 if tick == 0 else 6)
            cr.move_to(cx + r1 * math.cos(a), cy + r1 * math.sin(a))
            cr.line_to(cx + r2 * math.cos(a), cy + r2 * math.sin(a))
            cr.stroke()
        # roll pointer (rotates with roll; same display-only sign as the horizon)
        a = math.radians(-90 - self.roll)
        cr.set_source_rgb(0.96, 0.72, 0.24)
        pr = arc_r - 12
        cr.move_to(cx + pr * math.cos(a), cy + pr * math.sin(a))
        cr.line_to(cx + (pr - 9) * math.cos(a - 0.05), cy + (pr - 9) * math.sin(a - 0.05))
        cr.line_to(cx + (pr - 9) * math.cos(a + 0.05), cy + (pr - 9) * math.sin(a + 0.05))
        cr.close_path()
        cr.fill()

        # Heading (yaw) chip, top-centre
        heading = f"{(self.yaw + 360) % 360:05.1f}°"
        cr.select_font_face("monospace", 0, 1)
        cr.set_font_size(14)
        ext = cr.text_extents(heading)
        pad = 8
        bw, bh = ext.width + 2 * pad, 22
        bx, by = cx - bw / 2, 8
        cr.set_source_rgba(0, 0, 0, 0.45)
        self._rounded_rect(cr, bx, by, bw, bh, 8)
        cr.fill()
        cr.set_source_rgb(1, 1, 1)
        cr.move_to(cx - ext.width / 2, by + bh - 6)
        cr.show_text(heading)

    @staticmethod
    def _gradient(x0, y0, x1, y1, c0, c1):
        import cairo

        g = cairo.LinearGradient(x0, y0, x1, y1)
        g.add_color_stop_rgb(0, *c0)
        g.add_color_stop_rgb(1, *c1)
        return g

    @staticmethod
    def _rounded_rect(cr, x, y, w, h, r):
        cr.new_sub_path()
        cr.arc(x + w - r, y + r, r, -math.pi / 2, 0)
        cr.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
        cr.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
        cr.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
        cr.close_path()


class TrackerWindow(Adw.ApplicationWindow):
    def __init__(self, app):
        super().__init__(application=app, title="Sony Head Tracker")
        self.set_default_size(440, 640)
        self.cfg = load_config()
        self.binary = find_tracker_binary()
        self.proc: subprocess.Popen | None = None
        self.sock: socket.socket | None = None
        self.tick_id = 0
        self.target = {"yaw": 0.0, "pitch": 0.0, "roll": 0.0, "pps": 0.0, "device": None}
        self.last_packet_time = 0.0
        self._probing = False
        self._ready = False
        self._auto_started = False  # so auto-start fires once, not on every rescan
        self._apply_id = 0  # debounce timer for live settings changes
        self._last_hid_nudge = 0.0  # rate-limit the auto Bluetooth HID connect
        self._hid_nudging = False
        self._granting = False      # re-entrancy guard for the password prompt
        self._slow_id = 0
        self._banner_sticky = False  # keep a grant failure on screen past the rescan
        self._tracker = None         # {path, vid, pid} of the verified tracker
        self._grant_help = None

        self._build_ui()
        # Never leave an orphaned bridge process or a bound UDP port behind.
        self.connect("close-request", self._on_close_request)
        # Escape dismisses a shown banner notification (without closing the app).
        esc = Gtk.EventControllerKey()
        esc.connect("key-pressed", self._on_main_key)
        self.add_controller(esc)
        self._refresh_device()
        # Keep an eye out for the headset appearing/disappearing while idle, so the
        # user never has to click anything to re-detect it.
        GLib.timeout_add_seconds(4, self._auto_rescan)

    def _auto_rescan(self):
        if not self.proc and not self._probing:
            self._refresh_device()
        return True

    # ---- UI construction ---------------------------------------------------
    def _build_ui(self):
        toolbar = Adw.ToolbarView()
        header = Adw.HeaderBar()
        menu_btn = Gtk.MenuButton(icon_name="open-menu-symbolic")
        menu = Gio.Menu()
        menu.append("Headphone controls", "app.headphones")
        menu.append("Reconnect head tracker", "app.reconnect_hid")
        menu.append("Grant device access", "app.grant")
        menu.append("Install OpenTrack", "app.install_opentrack")
        menu.append("About", "app.about")
        menu_btn.set_menu_model(menu)
        header.pack_end(menu_btn)
        settings_btn = Gtk.Button(icon_name="emblem-system-symbolic", tooltip_text="Settings")
        settings_btn.connect("clicked", self._open_settings)
        header.pack_end(settings_btn)
        toolbar.add_top_bar(header)

        content = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        content.set_margin_top(14)
        content.set_margin_bottom(18)
        content.set_margin_start(16)
        content.set_margin_end(16)

        self.banner = Adw.Banner(revealed=False)
        self.banner.connect("button-clicked", self._on_banner_action)
        content.append(self.banner)

        # Status pill row
        self.status_icon = Gtk.Image(icon_name="content-loading-symbolic")
        self.status_label = Gtk.Label(label="Checking...", xalign=0)
        self.status_label.add_css_class("title-4")
        pill = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        pill.append(self.status_icon)
        pill.append(self.status_label)
        content.append(pill)

        # Attitude indicator card
        self.attitude = AttitudeIndicator()
        card = Gtk.Frame()
        card.add_css_class("card")
        card.set_child(self.attitude)
        content.append(card)

        # Numeric YPR readouts
        grid = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10, homogeneous=True)
        self.val_labels = {}
        for key, name in (("yaw", "Yaw"), ("pitch", "Pitch"), ("roll", "Roll")):
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            box.add_css_class("card")
            box.set_margin_top(2)
            v = Gtk.Label(label="0.0°")
            v.add_css_class("title-1")
            v.set_margin_top(8)
            n = Gtk.Label(label=name)
            n.add_css_class("dim-label")
            n.set_margin_bottom(8)
            box.append(v)
            box.append(n)
            self.val_labels[key] = v
            grid.append(box)
        content.append(grid)

        self.pps_label = Gtk.Label(label="")
        self.pps_label.add_css_class("dim-label")
        content.append(self.pps_label)

        content.append(Gtk.Box(vexpand=True))  # spacer

        # Action buttons
        self.start_btn = Gtk.Button(label="Start tracking")
        self.start_btn.add_css_class("suggested-action")
        self.start_btn.add_css_class("pill")
        self.start_btn.set_size_request(-1, 44)
        self.start_btn.connect("clicked", self._toggle_tracking)
        content.append(self.start_btn)

        self.recenter_btn = Gtk.Button(label="Recenter view")
        self.recenter_btn.add_css_class("pill")
        self.recenter_btn.set_tooltip_text("Make your current head position the new forward (0, 0)")
        self.recenter_btn.connect("clicked", self._on_recenter)
        content.append(self.recenter_btn)

        # Pause keeps the sensor running but stops sending output (roadmap Q06).
        self.paused = False
        self.pause_btn = Gtk.Button(label="Pause output")
        self.pause_btn.add_css_class("pill")
        self.pause_btn.set_tooltip_text("Freeze the view while you look away; the headset keeps tracking")
        self.pause_btn.connect("clicked", self._on_pause)
        content.append(self.pause_btn)

        self.cal_btn = Gtk.Button(label="Calibrate axes")
        self.cal_btn.add_css_class("pill")
        self.cal_btn.set_tooltip_text("Guided setup so your head movements map correctly")
        self.cal_btn.connect("clicked", lambda _b: self._open_calibration())
        content.append(self.cal_btn)

        self.ot_btn = Gtk.Button(label="Set up a game…")
        self.ot_btn.add_css_class("pill")
        self.ot_btn.set_tooltip_text("Configure head tracking for a Steam/Proton or native game")
        self.ot_btn.connect("clicked", lambda _b: SetupGameDialog(self).present())
        content.append(self.ot_btn)

        toolbar.set_content(content)
        self.set_content(toolbar)

        if not self.binary:
            self._set_status("error", "sony-head-tracker not found. Run `make` first.")
            self.start_btn.set_sensitive(False)

    # ---- Device probing ----------------------------------------------------
    def _set_status(self, kind: str, text: str):
        icons = {
            "ok": "emblem-ok-symbolic",
            "error": "dialog-error-symbolic",
            "warn": "dialog-warning-symbolic",
            "busy": "content-loading-symbolic",
            "live": "media-record-symbolic",
        }
        self.status_icon.set_from_icon_name(icons.get(kind, "content-loading-symbolic"))
        self.status_label.set_label(text)

    def _refresh_device(self):
        if not self.binary or self._probing:
            return
        self._probing = True
        if not self._ready:
            self._set_status("busy", "Looking for your headset...")

        def worker():
            try:
                res = subprocess.run(
                    [self.binary, "probe"], capture_output=True, text=True, timeout=15
                )
                out = (res.stdout or "") + (res.stderr or "")
                code = res.returncode
            except Exception as exc:  # noqa: BLE001
                out, code = str(exc), 1
            GLib.idle_add(self._probe_done, code, out)

        threading.Thread(target=worker, daemon=True).start()

    def _probe_done(self, code: int, out: str):
        self._probing = False
        m = re.search(r"head tracker on '([^']+)'", out)
        name = m.group(1) if m else None
        verified = "Verified Android head tracker on" in out
        # Remember which node the tracker is on, so a failed grant can be diagnosed
        # (does the rule even match this device? is the ACL there?).
        found = parse_tracker(out)
        if found:
            self._tracker = found

        if verified and name:  # detected and accessible
            self._ready = True
            self._banner_sticky = False
            self.banner.set_revealed(False)
            self._set_status("ok", f"Ready: {name}")
            self.start_btn.set_sensitive(True)
            # Start automatically once, if the user opted in (never fights a manual stop).
            if self.cfg.get("auto_start") and not self.proc and not self._auto_started:
                self._auto_started = True
                self._start_tracking()
            return False

        self._ready = False
        self.start_btn.set_sensitive(False)
        if self._banner_sticky:
            # A grant failure is showing and explains more than these generic lines.
            return False
        if name:  # detected but no device access yet (one-time grant)
            self._set_status("warn", f"Found {name}, access needed")
            self.banner.set_title(f"{name} found. Grant one-time access to start tracking.")
            self.banner.set_button_label("Grant access")
            self._banner_action = "grant"
            self.banner.set_revealed(True)
        elif "permission denied" in out.lower():
            self._set_status("warn", "Permission needed to read the headset")
            self.banner.set_title("The app needs permission to read your headset.")
            self.banner.set_button_label("Grant access")
            self._banner_action = "grant"
            self.banner.set_revealed(True)
        else:  # nothing found
            self._set_status("warn", "No head tracker found")
            self.banner.set_title("No head tracker found. Make sure your Sony headset is connected to this computer.")
            self.banner.set_button_label("Reconnect headset")
            self._banner_action = "reconnect_hid"
            self.banner.set_revealed(True)
            # Sony headsets often connect audio only; nudge BlueZ to attach the
            # head-tracker HID profile, then re-scan. Rate-limited so the idle
            # rescan loop does not spam it.
            self._nudge_hid()
        return False

    def _on_banner_action(self, _banner):
        action = getattr(self, "_banner_action", "recheck")
        if action == "grant":
            self.grant_access()
        elif action == "grant_help":
            self._open_grant_help()
        elif action == "reconnect_hid":
            self._nudge_hid(manual=True)
        else:
            self._banner_sticky = False
            self._refresh_device()

    def _open_grant_help(self):
        """Explain exactly why the grant failed and give a command that always works."""
        title, detail, rule_text = getattr(self, "_grant_help", None) or (
            "Grant device access", "", read_rule_text())
        win = Adw.Window(transient_for=self, modal=True, title="Grant device access",
                         default_width=620, default_height=560)
        add_escape_to_close(win)
        tv = Adw.ToolbarView()
        tv.add_top_bar(Adw.HeaderBar())
        page = Adw.PreferencesPage()

        g = Adw.PreferencesGroup(title=title, description=detail)

        parent = getattr(self, "_unmatched_parent", None)
        if parent and extra_rule_stanza(parent):
            row = Adw.ActionRow(title="Add a rule for this headset",
                                subtitle=f"Covers {parent}, which the default rules miss")
            btn = Gtk.Button(label="Add rule", valign=Gtk.Align.CENTER)
            btn.add_css_class("suggested-action")

            def add_rule(_b):
                self._unmatched_parent = None
                win.close()
                self.grant_access(rule_text + (extra_rule_stanza(parent) or ""))

            btn.connect("clicked", add_rule)
            row.add_suffix(btn)
            g.add(row)

        retry = Adw.ActionRow(title="Try again", subtitle="Ask for the password once more")
        rbtn = Gtk.Button(label="Retry", valign=Gtk.Align.CENTER)
        rbtn.connect("clicked", lambda _b: (win.close(), self.grant_access()))
        retry.add_suffix(rbtn)
        g.add(retry)
        page.add(g)

        cmd = manual_grant_command(rule_text)
        man = Adw.PreferencesGroup(
            title="Or run this in a terminal",
            description="This does exactly the same thing and works on every distribution. "
                        "Paste it, enter your password, then reconnect the headset.")
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        tvw = Gtk.TextView(editable=False, monospace=True, wrap_mode=Gtk.WrapMode.NONE)
        tvw.get_buffer().set_text(cmd)
        sc = Gtk.ScrolledWindow(min_content_height=190, vexpand=False)
        sc.add_css_class("card")
        sc.set_child(tvw)
        box.append(sc)
        copy = Gtk.Button(label="Copy command", halign=Gtk.Align.END)
        copy.add_css_class("suggested-action")
        copy.connect("clicked", lambda _b: (
            Gdk.Display.get_default().get_clipboard().set(cmd),
            self._toast("Command copied. Paste it into a terminal.")))
        box.append(copy)
        man.add(box)
        page.add(man)

        tv.set_content(page)
        win.set_content(tv)
        win.present()

    # ---- Bluetooth HID connect ---------------------------------------------
    def _nudge_hid(self, manual: bool = False):
        """Ask BlueZ to connect the Sony headset's head-tracker HID profile (which
        it often leaves unconnected, so no /dev/hidraw node appears), then re-scan.
        Auto-called on a failed detection (rate-limited); also a manual action."""
        if self._hid_nudging:
            return
        now = time.monotonic()
        if not manual and now - self._last_hid_nudge < 12:
            return
        self._last_hid_nudge = now
        self._hid_nudging = True
        self._set_status("busy", "Connecting head tracker...")

        def worker():
            count = "0"
            try:
                r = subprocess.run([str(SCRIPTS_DIR / "connect-headset-hid.sh")],
                                   capture_output=True, text=True, timeout=15)
                count = (r.stdout or "0").strip()
            except Exception:  # noqa: BLE001
                pass
            GLib.idle_add(self._nudge_done, count, manual)

        threading.Thread(target=worker, daemon=True).start()

    def _nudge_done(self, count: str, manual: bool):
        self._hid_nudging = False
        try:
            n = int(count or "0")
        except ValueError:
            n = 0
        if manual and n == 0:
            self._toast("No connected Sony headset found. Connect it over Bluetooth, then try again.")
        # Give BlueZ a moment to create the hidraw node, then re-scan.
        GLib.timeout_add(1500, self._refresh_device)
        return False

    # ---- Tracking ----------------------------------------------------------
    def _toggle_tracking(self, _btn):
        if self.proc:
            self._stop_tracking()
        else:
            self._start_tracking()

    def _bridge_args(self) -> list[str]:
        args = [self.binary, "bridge", "--port", str(self.cfg["port"]),
                "--axis-map", self.cfg["axis_map"], "--smoothing", str(self.cfg["smoothing"])]
        inv = "".join(a for a, k in (("x", "invert_x"), ("y", "invert_y"), ("z", "invert_z")) if self.cfg[k])
        args += ["--invert", inv if inv else "none"]
        args += ["--gain", str(self.cfg["gain"]), "--dead-zone", str(self.cfg["dead_zone"])]
        if self.cfg["osc"]:
            args += ["--osc-port", str(self.cfg["osc"])]
        if not self.cfg["open_track"]:
            args.append("--no-opentrack")
        if self.cfg["private"]:
            args.append("--private")
        drift = clamp_yaw_drift(self.cfg.get("yaw_drift", 0.0))
        if drift != 0.0:
            args += ["--yaw-drift", f"{drift:.4f}"]
        return args

    # ---- Live control (no restart) -----------------------------------------
    def _control(self, msg: str):
        # Send a control datagram to the running bridge (port + 3). Best-effort UDP.
        if not self.proc:
            return
        try:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.sendto(msg.encode(), ("127.0.0.1", int(self.cfg["port"]) + 3))
            s.close()
        except OSError:
            pass

    def _control_apply(self):
        src = self.cfg.get("out_src", [0, 1, 2])
        sign = self.cfg.get("out_sign", [1, 1, 1])
        self._control(f"OUT {src[0]} {src[1]} {src[2]} {sign[0]} {sign[1]} {sign[2]} "
                      f"{self.cfg.get('smoothing', 0.18)}")
        self._control(f"DRIFT {clamp_yaw_drift(self.cfg.get('yaw_drift', 0.0)):.4f}")

    def _push_control_once(self):
        self._control_apply()
        if self.paused:
            self._control("PAUSE")
        return False

    def _on_pause(self, _btn):
        if not self.proc:
            self._toast("Start tracking first, then pause.")
            return
        self.paused = not self.paused
        self._control("PAUSE" if self.paused else "RESUME")
        self.pause_btn.set_label("Resume output" if self.paused else "Pause output")
        self._toast("Output paused. The headset is still tracking." if self.paused else "Output resumed.")

    def _on_recenter(self, _btn):
        if not self.proc:
            self._toast("Start tracking first, then recenter.")
            return
        self._control("RECENTER")
        self._toast("View recentered. You're now looking forward.")

    # Spawn the bridge subprocess + JSON reader. Returns False on failure (and
    # leaves the UI to the caller). Reused by start and live-restart.
    def _spawn_stream(self) -> bool:
        json_port = int(self.cfg["port"]) + 1
        try:
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            self.sock.bind(("127.0.0.1", json_port))
            self.sock.setblocking(False)
        except OSError as exc:
            self.sock = None
            self._set_status("error", f"Cannot open UDP {json_port}: {exc}")
            return False
        try:
            self.proc = subprocess.Popen(
                self._bridge_args(), stderr=subprocess.PIPE, stdout=subprocess.DEVNULL, text=True
            )
        except Exception as exc:  # noqa: BLE001
            self._set_status("error", f"Could not start: {exc}")
            self._cleanup_socket()
            return False
        threading.Thread(target=self._watch_stderr, args=(self.proc,), daemon=True).start()
        self.stream_started = time.monotonic()
        if not self.tick_id:
            self.tick_id = GLib.timeout_add(16, self._tick)
        return True

    # Tear down the subprocess + socket + tick, without touching the UI state.
    def _teardown_stream(self):
        if self.tick_id:
            GLib.source_remove(self.tick_id)
            self.tick_id = 0
        if self.proc:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=2)
            except Exception:  # noqa: BLE001
                try:
                    self.proc.kill()
                except Exception:  # noqa: BLE001
                    pass
            self.proc = None
        self._cleanup_socket()

    def _start_tracking(self):
        if not self._spawn_stream():
            self._cleanup_socket()
            return
        self.attitude.active = True
        self.start_btn.set_label("Stop tracking")
        self.start_btn.remove_css_class("suggested-action")
        self.start_btn.add_css_class("destructive-action")
        self._set_status("live", "Tracking")
        # Push the saved axis correction once the bridge's control socket is up.
        GLib.timeout_add(2500, self._push_control_once)

    # Apply new settings to a running session by relaunching the bridge in place.
    def _restart_tracking(self):
        if not self.proc:
            return
        self._teardown_stream()
        if self._spawn_stream():
            GLib.timeout_add(2500, self._push_control_once)

    def _stop_tracking(self):
        self._teardown_stream()
        self.paused = False
        self.pause_btn.set_label("Pause output")
        self.attitude.active = False
        self.attitude.queue_draw()
        self.start_btn.set_label("Start tracking")
        self.start_btn.remove_css_class("destructive-action")
        self.start_btn.add_css_class("suggested-action")
        self.pps_label.set_label("")
        self._refresh_device()

    def _cleanup_socket(self):
        if self.sock:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def _watch_stderr(self, proc):
        problem = None
        for line in proc.stderr:
            if "Permission denied" in line or "open failed" in line:
                problem = "permission"
        if problem == "permission":
            GLib.idle_add(self._on_permission_problem)

    def _on_permission_problem(self):
        if self.proc:
            self._stop_tracking()
        self._set_status("warn", "Permission needed to read the headset")
        self.banner.set_title("The app needs permission to read your headset.")
        self.banner.set_button_label("Grant access")
        self._banner_action = "grant"
        self.banner.set_revealed(True)
        return False

    def _tick(self):
        try:
            if self.sock:
                got = False
                while True:
                    try:
                        data, _ = self.sock.recvfrom(2048)
                    except (BlockingIOError, OSError):
                        break
                    got = True
                    self._ingest(data)
                if got:
                    self.last_packet_time = GLib.get_monotonic_time() / 1e6
                    self.last_packet_mono = time.monotonic()
            # Smoothly interpolate the displayed attitude toward the latest sample.
            a = self.attitude
            a.yaw = shortest_angle_lerp(a.yaw, self.target["yaw"], 0.25)
            a.pitch += (self.target["pitch"] - a.pitch) * 0.25
            a.roll += (self.target["roll"] - a.roll) * 0.25
            a.queue_draw()
            self.val_labels["yaw"].set_label(f"{self.target['yaw']:.1f}°")
            self.val_labels["pitch"].set_label(f"{self.target['pitch']:.1f}°")
            self.val_labels["roll"].set_label(f"{self.target['roll']:.1f}°")
            dev = self.target.get("device") or "headset"
            self.pps_label.set_label(f"{dev}  •  {self.target['pps']:.0f} packets/s")
        except Exception:  # never let a transient error kill the render loop
            pass
        return True

    def _ingest(self, data: bytes):
        try:
            obj = json.loads(data)
        except (ValueError, TypeError):
            return
        if not isinstance(obj, dict):
            return
        self.target["resetCounter"] = obj.get("resetCounter")
        ypr = obj.get("yprDegrees")
        if isinstance(ypr, list) and len(ypr) == 3 and all(isinstance(v, (int, float)) for v in ypr):
            self.target["yaw"], self.target["pitch"], self.target["roll"] = (float(v) for v in ypr)
        pps = obj.get("packetsPerSecond")
        if isinstance(pps, (int, float)):
            self.target["pps"] = float(pps)
        dev = obj.get("device")
        if dev is None or isinstance(dev, str):
            self.target["device"] = dev

    # ---- Helpers -----------------------------------------------------------
    def grant_access(self, rule_text: str | None = None):
        # One-time: install the udev rule so /dev/hidraw* is readable without root.
        if getattr(self, "_granting", False):
            return
        text = rule_text or read_rule_text()
        if not shutil.which("pkexec"):
            title, detail = classify_pkexec_failure(-2, "")
            self._grant_failed(title, detail, text)
            return
        self._granting = True
        self._set_status("busy", "Waiting for your password...")
        self.banner.set_revealed(False)
        self._slow_id = GLib.timeout_add_seconds(5, self._grant_slow_hint)

        def worker():
            try:
                r = subprocess.run(["pkexec", "sh", "-c", grant_script(text)],
                                   capture_output=True, text=True,
                                   stdin=subprocess.DEVNULL, timeout=300)
                rc, out, err = r.returncode, r.stdout or "", r.stderr or ""
            except subprocess.TimeoutExpired:
                rc, out, err = -1, "", "timed out"
            except Exception as exc:  # noqa: BLE001
                rc, out, err = -2, "", str(exc)
            GLib.idle_add(self._grant_done, rc, out, err, text)

        threading.Thread(target=worker, daemon=True).start()

    def _grant_slow_hint(self):
        self._slow_id = 0
        if getattr(self, "_granting", False):
            self._set_status("busy", "Still waiting. The password prompt may be behind this window.")
        return False

    def _grant_done(self, rc: int, out: str, err: str, rule_text: str):
        self._granting = False
        if self._slow_id:
            GLib.source_remove(self._slow_id)
            self._slow_id = 0
        if "SHT-RULE-INSTALLED" not in (out or ""):
            title, detail = classify_pkexec_failure(rc, err)
            self._grant_failed(title, detail, rule_text)
            return False
        # The rule is on disk. The ACL applies asynchronously, so re-probe a few times.
        self._udev_warned = "SHT-RELOAD-FAILED" in out or "SHT-TRIGGER-FAILED" in out
        self._granted_rule = rule_text
        self._set_status("busy", "Access granted, checking...")
        self.banner.set_revealed(False)
        self._grant_retries = 4
        GLib.timeout_add(1800, self._post_grant_recheck)
        return False

    def _grant_failed(self, title: str, detail: str, rule_text: str):
        self._granting = False
        self._banner_sticky = True   # do not let the idle rescan overwrite this
        self._set_status("warn", "Access not granted yet")
        self.banner.set_title(title)
        self.banner.set_button_label("Show me how")
        self._banner_action = "grant_help"
        self._grant_help = (title, detail, rule_text)
        self.banner.set_revealed(True)

    def _post_grant_recheck(self):
        # os.access honours the udev ACL directly, so it is the authoritative signal.
        tracker = getattr(self, "_tracker", None)
        if tracker and os.access(tracker["path"], os.R_OK | os.W_OK):
            self._banner_sticky = False
            self._refresh_device()
            return False
        self._refresh_device()
        self._grant_retries = getattr(self, "_grant_retries", 0) - 1
        if not self._ready and self._grant_retries > 0:
            GLib.timeout_add(1500, self._post_grant_recheck)
        elif not self._ready:
            title, detail = self._access_diagnosis()
            self._grant_failed(title, detail, getattr(self, "_granted_rule", read_rule_text()))
        return False

    def _access_diagnosis(self) -> tuple[str, str]:
        """The rule installed but access still is not there. Work out why, in the
        order that actually distinguishes the cases."""
        rule_text = getattr(self, "_granted_rule", read_rule_text())
        tracker = getattr(self, "_tracker", None)
        if not tracker:
            return ("The head tracker is not connected right now.",
                    "The rule is installed. Connect the headset to this computer (not just your phone), "
                    "then press Re-check. Some models only expose the tracker once head tracking or "
                    "spatial audio is enabled in Sony's Sound Connect app.")
        parent = hidraw_parent_name(tracker["path"])
        if parent and not rule_covers(parent, rule_patterns(rule_text)):
            self._unmatched_parent = parent
            return ("The access rule does not match your headset.",
                    f"The bundled rule covers Sony devices whose HID id starts with 054C, but your "
                    f"headset appears as {parent}, so the rule never applies to it. "
                    "Use 'Add a rule for this headset' below to fix that.")
        if not in_input_group():
            return ("The rule is installed, but the permission did not apply.",
                    "uaccess did not grant this session access. Add yourself to the input group as a "
                    "fallback:\n\n    sudo usermod -aG input $USER\n\nthen log out and log back in.")
        if session_is_active() is False:
            return ("This session is not active on the seat.",
                    "systemd-logind only grants uaccess to the active session, so the rule cannot apply "
                    "here. Log in directly on the machine, or use the input group fallback.")
        if getattr(self, "_udev_warned", False):
            return ("The rule was installed but udev did not reload it.",
                    "Reconnect the headset, or reboot, to apply it.")
        return ("Almost there: reconnect the headset once.",
                "The rule is installed but the device kept its old permissions. Disconnect and reconnect "
                "the headset (for earbuds, put them back in the case and take them out again), then "
                "press Re-check.")

    def _launch_opentrack(self, _btn):
        ot = shutil.which("opentrack")
        if ot:
            try:
                subprocess.Popen([ot])
                self._toast("OpenTrack launched. Use UDP over network input, port %d." % self.cfg["port"])
            except Exception as exc:  # noqa: BLE001
                self._toast(f"Could not launch OpenTrack: {exc}")
        else:
            self.install_opentrack()

    def install_opentrack(self):
        script = SCRIPTS_DIR / "install-opentrack.sh"
        if not script.is_file():
            self._toast("Install OpenTrack from your package manager.")
            return
        term = next((t for t in ("x-terminal-emulator", "kgx", "gnome-terminal",
                                 "konsole", "ptyxis", "alacritty", "kitty", "xterm")
                     if shutil.which(t)), None)
        if not term:
            self._toast(f"Run this in a terminal: bash {script}")
            return
        try:
            subprocess.Popen([term, "-e", "bash", str(script)])
        except Exception as exc:  # noqa: BLE001
            self._toast(f"Run this in a terminal: bash {script} ({exc})")

    def _toast(self, text: str):
        # Adw.ToastOverlay would be ideal; keep it simple with the banner.
        self.banner.set_title(text)
        self.banner.set_button_label("Dismiss")
        self._banner_action = "recheck"
        self.banner.set_revealed(True)

    # ---- Settings ----------------------------------------------------------
    def _open_settings(self, _btn):
        win = Adw.PreferencesWindow(transient_for=self, modal=True)
        add_escape_to_close(win)
        page = Adw.PreferencesPage()
        group = Adw.PreferencesGroup(title="Tracking")

        autostart = Adw.SwitchRow(title="Start tracking on launch",
                                  subtitle="Begin automatically once the headset is ready",
                                  active=bool(self.cfg.get("auto_start")))
        autostart.connect("notify::active", lambda r, _p: self._set_cfg("auto_start", r.get_active()))
        group.add(autostart)

        port_adj = Gtk.Adjustment(lower=1, upper=65532, step_increment=1, value=self.cfg["port"])
        port = Adw.SpinRow(title="UDP port", subtitle="JSON telemetry uses port + 1", adjustment=port_adj)
        def set_port(adj, key):
            value = int(adj.get_value())
            base = value if key == "port" else int(self.cfg["port"])
            osc = value if key == "osc" else int(self.cfg["osc"])
            if osc in (base, base+1, base+3):
                adj.set_value(self.cfg[key])
                self._toast("Choose an OSC port separate from OpenTrack, JSON and bridge control.")
                return
            self._set_cfg(key, value)

        port_adj.connect("value-changed", set_port, "port")
        group.add(port)

        osc = Gtk.Adjustment(lower=0, upper=65535, step_increment=1, value=self.cfg["osc"])
        osc.connect("value-changed", set_port, "osc")
        group.add(Adw.SpinRow(title="OSC /ypr port", subtitle="0 turns OSC off", adjustment=osc))
        for key, title in (("open_track", "Send OpenTrack output"), ("private", "Hide device name in JSON")):
            row = Adw.SwitchRow(title=title, active=bool(self.cfg[key]))
            row.connect("notify::active", lambda r, _, k=key: self._set_cfg(k, r.get_active()))
            group.add(row)
        for key, title, minimum, maximum in (("gain", "OpenTrack gain", 0.1, 5),
                                             ("dead_zone", "OpenTrack dead zone (°)", 0, 20)):
            adjustment = Gtk.Adjustment(lower=minimum, upper=maximum, step_increment=0.1, value=self.cfg[key])
            adjustment.connect("value-changed", lambda a, k=key: self._set_cfg(k, round(a.get_value(), 1)))
            group.add(Adw.SpinRow(title=title, digits=1, adjustment=adjustment))

        cal = Adw.ActionRow(title="Calibrate axes",
                            subtitle="Guided: move your head, it learns the mapping")
        cal.set_activatable(True)
        cal.add_suffix(Gtk.Image(icon_name="go-next-symbolic"))
        cal.connect("activated", lambda r: self._open_calibration())
        group.add(cal)

        for idx, label in ((0, "Invert Yaw (look left/right)"),
                           (1, "Invert Pitch (look up/down)"),
                           (2, "Invert Roll (tilt)")):
            inverted = self.cfg.get("out_sign", [1, 1, 1])[idx] < 0
            row = Adw.SwitchRow(title=label, active=inverted)
            row.connect("notify::active", lambda r, _p, i=idx: self._set_invert(i, r.get_active()))
            group.add(row)

        smooth_adj = Gtk.Adjustment(lower=0.01, upper=1.0, step_increment=0.01, value=self.cfg["smoothing"])
        smooth = Adw.SpinRow(title="Response", subtitle="0.01 (smoother) to 1.0 (faster)",
                             digits=2, adjustment=smooth_adj)
        smooth_adj.connect("value-changed", lambda a: self._set_cfg("smoothing", round(a.get_value(), 2)))
        group.add(smooth)

        page.add(group)

        # ---- Manual yaw drift correction -----------------------------------
        dg = Adw.PreferencesGroup(
            title="Yaw drift",
            description="Optional manual correction for slow yaw creep. Measured with the "
                        "headset lying still; never applied automatically.")
        self._drift_row = Adw.ActionRow(title="Applied correction")
        self._refresh_drift_row()
        self._drift_row.set_activatable(True)
        self._drift_row.add_suffix(Gtk.Image(icon_name="go-next-symbolic"))
        self._drift_row.connect("activated", lambda _r: DriftDialog(self, win).present())
        dg.add(self._drift_row)
        page.add(dg)

        # ---- Recenter shortcut (global) ------------------------------------
        # An app cannot grab a global key for itself on Wayland, so the recenter
        # command is registered with the desktop's own shortcut system. The helper
        # detects the desktop: KDE/GNOME/XFCE it sets up automatically, Hyprland/
        # Sway it edits the config and applies live, anything else falls back to
        # binding the command by hand.
        de, mode = self._shortcut_detect()
        sc = Adw.PreferencesGroup(
            title="Recenter shortcut",
            description=self._shortcut_explain() or
            "A key that recenters the view from inside any game.")
        cmd = str(SCRIPTS_DIR / "recenter.sh")
        if mode in ("auto", "assist"):
            enabled, key = self._shortcut_status()
            default_key = key if (enabled and key and key != "configured") else "F9"
            state = {"key": default_key, "capturing": False}

            sw = Adw.SwitchRow(title="Global shortcut",
                               subtitle="Recenter from any game, even fullscreen",
                               active=enabled)
            key_row = Adw.ActionRow(title="Shortcut", subtitle="Click, then press the key")
            cap = Gtk.Button(label=default_key, valign=Gtk.Align.CENTER)
            cap.add_css_class("pill")
            key_row.add_suffix(cap)
            key_row.set_activatable_widget(cap)

            def apply_now():
                if self._shortcut_set(True, state["key"]):
                    self._toast(f"Recenter bound to {state['key']}.")
                else:
                    sw.set_active(False)
                    self._toast("Could not set that key (it may already be in use). "
                                "Try another, or Set it manually below.")

            def on_switch(*_a):
                if sw.get_active():
                    apply_now()
                else:
                    self._shortcut_set(False, state["key"])

            sw.connect("notify::active", on_switch)

            def start_capture(_b):
                state["capturing"] = True
                cap.set_label("Press the key…")
                cap.add_css_class("suggested-action")

            cap.connect("clicked", start_capture)

            _MODS = ("Control_L", "Control_R", "Alt_L", "Alt_R", "Shift_L", "Shift_R",
                     "Super_L", "Super_R", "Meta_L", "Meta_R", "ISO_Level3_Shift", "")

            def on_capture_key(_c, keyval, _kc, mstate):
                if not state["capturing"]:
                    return False  # let Escape-to-close and others work normally
                name = Gdk.keyval_name(keyval) or ""
                if name in _MODS:
                    return True  # wait for a non-modifier key
                state["capturing"] = False
                cap.remove_css_class("suggested-action")
                if keyval == Gdk.KEY_Escape:
                    cap.set_label(state["key"])  # cancel, keep the old key
                    return True
                mods = []
                if mstate & Gdk.ModifierType.SUPER_MASK:
                    mods.append("Meta")
                if mstate & Gdk.ModifierType.CONTROL_MASK:
                    mods.append("Ctrl")
                if mstate & Gdk.ModifierType.ALT_MASK:
                    mods.append("Alt")
                if mstate & Gdk.ModifierType.SHIFT_MASK:
                    mods.append("Shift")
                main = name.upper() if len(name) == 1 else name
                state["key"] = "+".join(mods + [main])
                cap.set_label(state["key"])
                if sw.get_active():
                    apply_now()
                else:
                    sw.set_active(True)  # enabling applies the new key
                return True

            kc = Gtk.EventControllerKey()
            kc.set_propagation_phase(Gtk.PropagationPhase.CAPTURE)
            kc.connect("key-pressed", on_capture_key)
            win.add_controller(kc)

            sc.add(sw)
            sc.add(key_row)

        man = Adw.ActionRow(title="Set it manually",
                            subtitle="Open your desktop's keyboard shortcut settings")
        man.set_activatable(True)
        man.add_suffix(Gtk.Image(icon_name="go-next-symbolic"))
        man.connect("activated", lambda r: self._open_de_shortcuts(de))
        sc.add(man)

        cmd_row = Adw.ActionRow(title="Recenter command", subtitle=cmd)
        cmd_row.set_subtitle_selectable(True)
        copy = Gtk.Button(label="Copy", valign=Gtk.Align.CENTER)
        copy.add_css_class("flat")
        copy.connect("clicked", lambda _b: (
            Gdk.Display.get_default().get_clipboard().set(cmd),
            self._toast("Command copied. Bind it to a key in your desktop settings.")))
        cmd_row.add_suffix(copy)
        sc.add(cmd_row)
        page.add(sc)

        win.add(page)
        win.present()

    def _set_cfg(self, key, value):
        if self.cfg.get(key) == value:
            return
        self.cfg[key] = value
        save_config(self.cfg)
        if key in ("out_src", "out_sign", "smoothing", "yaw_drift"):
            # Applied live over the control socket: tracking never stops.
            self._control_apply()
        elif self.proc and key in ("port", "osc", "gain", "dead_zone", "open_track", "private"):
            # The port lives in the bridge command, so it needs a (debounced) restart.
            if self._apply_id:
                GLib.source_remove(self._apply_id)
            self._apply_id = GLib.timeout_add(500, self._apply_live)

    def _refresh_drift_row(self):
        row = getattr(self, "_drift_row", None)
        if row is None:
            return
        applied = clamp_yaw_drift(self.cfg.get("yaw_drift", 0.0))
        if applied == 0.0:
            row.set_subtitle("Off (0\u00b0/min)")
        else:
            row.set_subtitle(f"{describe_drift(applied)}  \u2022  "
                             f"{int(self.cfg.get('yaw_drift_strength', 100))}% of "
                             f"{clamp_yaw_drift(self.cfg.get('yaw_drift_measured', 0.0)):+.3f}\u00b0/min measured")

    def _set_invert(self, idx, inverted):
        sign = list(self.cfg.get("out_sign", [1, 1, 1]))
        sign[idx] = -1 if inverted else 1
        self._set_cfg("out_sign", sign)

    def _open_calibration(self):
        if not self.proc:
            self._toast("Start tracking first, then open Calibrate.")
            return
        CalibrationDialog(self).present()

    # ---- Global recenter shortcut (desktop-aware) --------------------------
    def _shortcut_script(self):
        return str(SCRIPTS_DIR / "setup-recenter-shortcut.sh")

    def _shortcut_detect(self):
        """Return (desktop_id, mode) where mode is auto|assist|manual."""
        try:
            out = subprocess.run([self._shortcut_script(), "detect"],
                                 capture_output=True, text=True, timeout=10).stdout.strip()
        except Exception:
            return ("unknown", "manual")
        de, mode = "unknown", "manual"
        for tok in out.split():
            if tok.startswith("de="):
                de = tok[3:]
            elif tok.startswith("mode="):
                mode = tok[5:]
        return (de, mode)

    def _shortcut_explain(self):
        try:
            out = subprocess.run([self._shortcut_script(), "explain"],
                                 capture_output=True, text=True, timeout=10).stdout.strip().splitlines()
            return out[0] if out else ""
        except Exception:
            return ""

    def _shortcut_status(self):
        """Return (enabled, key). Defaults to (False, "F9") on any error."""
        try:
            out = subprocess.run([self._shortcut_script(), "status"],
                                 capture_output=True, text=True, timeout=10).stdout.strip()
        except Exception:
            return (False, "F9")
        if out.startswith("enabled:"):
            return (True, out.split(":", 1)[1] or "F9")
        return (False, "F9")

    def _shortcut_set(self, enabled, key):
        try:
            args = ([self._shortcut_script(), "enable", key] if enabled
                    else [self._shortcut_script(), "disable"])
            return subprocess.run(args, capture_output=True, text=True, timeout=15).returncode == 0
        except Exception as e:
            self._toast(f"Could not update the shortcut: {e}")
            return False

    def _open_de_shortcuts(self, de):
        candidates = {
            "kde": [["systemsettings", "kcm_keys"], ["kcmshell6", "kcm_keys"]],
            "gnome": [["gnome-control-center", "keyboard"]],
            "cinnamon": [["cinnamon-settings", "keyboard"]],
            "xfce": [["xfce4-keyboard-settings"]],
        }.get(de, [])
        for cmd in candidates:
            if shutil.which(cmd[0]):
                try:
                    subprocess.Popen(cmd)
                    return
                except Exception:
                    pass
        self._toast("Open your desktop's keyboard shortcut settings and bind the recenter command.")

    def _apply_live(self):
        self._apply_id = 0
        if self.proc:
            self._restart_tracking()
        return False

    def _on_close_request(self, *_):
        if self._apply_id:
            GLib.source_remove(self._apply_id)
            self._apply_id = 0
        self._teardown_stream()
        return False  # allow the window to close

    def _on_main_key(self, _c, keyval, _keycode, _state):
        if keyval == Gdk.KEY_Escape and self.banner.get_revealed():
            self.banner.set_revealed(False)
            return True
        return False


CAL_STEPS = [
    ("Turn your head to the RIGHT and hold it.",                       "does the view move RIGHT?"),
    ("Look UP and hold it.",                                           "does the view look UP?"),
    ("Tilt your head to the RIGHT, ear toward shoulder, and hold it.", "does the view tilt RIGHT?"),
]


class CalibrationDialog(Adw.Window):
    """Guided calibration. Measures which base-output axis each head movement drives
    and in which direction, then sets the live Euler correction (out_src/out_sign)
    via the parent, which pushes it to the bridge over the control socket. Never
    restarts the stream."""

    def __init__(self, parent):
        super().__init__(transient_for=parent, modal=True, title="Calibrate",
                         default_width=460, default_height=340)
        self.parent = parent
        self.ref = [0.0, 0.0, 0.0]
        self.i = 0
        # Measure against a clean identity correction so we see the base output.
        parent.cfg["out_src"] = [0, 1, 2]
        parent.cfg["out_sign"] = [1, 1, 1]
        parent._control_apply()

        tv = Adw.ToolbarView()
        tv.add_top_bar(Adw.HeaderBar())
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=16)
        for side in ("top", "bottom", "start", "end"):
            getattr(box, f"set_margin_{side}")(28)
        box.set_valign(Gtk.Align.CENTER)
        self.title = Gtk.Label(); self.title.add_css_class("title-2")
        self.title.set_wrap(True); self.title.set_justify(Gtk.Justification.CENTER)
        self.body = Gtk.Label(); self.body.add_css_class("dim-label")
        self.body.set_wrap(True); self.body.set_justify(Gtk.Justification.CENTER)
        self.buttons = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10, halign=Gtk.Align.CENTER)
        for w in (self.title, self.body, self.buttons):
            box.append(w)
        note = Gtk.Label(label="Not all games support head tracking. Calibration only "
                               "maps your head movement to the tracker output; it cannot "
                               "add head tracking to a game that does not support it.")
        note.add_css_class("caption"); note.add_css_class("dim-label")
        note.set_wrap(True); note.set_justify(Gtk.Justification.CENTER)
        box.append(note)
        tv.set_content(box)
        self.set_content(tv)
        add_escape_to_close(self)
        self._intro()

    def _btn(self, label, cb, suggested=False):
        b = Gtk.Button(label=label); b.add_css_class("pill")
        if suggested:
            b.add_css_class("suggested-action")
        b.connect("clicked", cb)
        return b

    def _set_buttons(self, *btns):
        while (c := self.buttons.get_first_child()) is not None:
            self.buttons.remove(c)
        for b in btns:
            self.buttons.append(b)

    def _snapshot(self):
        t = self.parent.target
        return [float(t.get(k, 0.0)) for k in KEYS]

    def _intro(self):
        self.title.set_label("Look straight ahead")
        self.body.set_label("Face forward and relax, then click Start.")
        self._set_buttons(self._btn("Start", self._on_start, suggested=True))

    def _on_start(self, _b):
        self.ref = self._snapshot()
        self.i = 0
        self._motion()

    def _motion(self):
        instr, _q = CAL_STEPS[self.i]
        self.title.set_label(f"Step {self.i + 1} of 3")
        self.body.set_label(instr + "\nClick Record, then do the movement.")
        self._set_buttons(self._btn("Record", self._on_record, suggested=True))

    def _on_record(self, _b):
        self._peak = [0.0, 0.0, 0.0]
        self._frames = 0
        self._set_buttons()
        self._cap = GLib.timeout_add(40, self._sample)

    def _sample(self):
        cur = self._snapshot()
        for j in range(3):
            d = ((cur[j] - self.ref[j] + 180.0) % 360.0) - 180.0
            if abs(d) > abs(self._peak[j]):
                self._peak[j] = d
        self._frames += 1
        self.body.set_label("Recording… move now.\n" +
                            "    ".join(f"{KEYS[j][0].upper()} {self._peak[j]:+5.0f}°" for j in range(3)))
        if self._frames >= 75:  # ~3 seconds
            GLib.source_remove(self._cap)
            self._finish()
            return False
        return True

    def _finish(self):
        dom = max(range(3), key=lambda j: abs(self._peak[j]))
        if abs(self._peak[dom]) < 2.0:
            self.body.set_label("No movement detected. Are the values in the app moving? "
                                "Make a clear movement, then Retry.")
            self._set_buttons(self._btn("Retry", lambda _b: self._motion(), suggested=True))
            return
        sign = 1 if self._peak[dom] >= 0 else -1
        src = list(self.parent.cfg.get("out_src", [0, 1, 2]))
        sg = list(self.parent.cfg.get("out_sign", [1, 1, 1]))
        src[self.i] = dom
        sg[self.i] = sign
        self.parent._set_cfg("out_src", src)
        self.parent._set_cfg("out_sign", sg)
        self._confirm()

    def _confirm(self):
        _instr, q = CAL_STEPS[self.i]
        self.title.set_label("Check it")
        self.body.set_label(f"Do that movement again and watch the preview / game: {q}")
        self._set_buttons(self._btn("Yes", self._on_yes, suggested=True),
                          self._btn("No, flip it", self._on_flip))

    def _on_flip(self, _b):
        sg = list(self.parent.cfg.get("out_sign", [1, 1, 1]))
        sg[self.i] = -sg[self.i]
        self.parent._set_cfg("out_sign", sg)
        self._on_yes(None)

    def _on_yes(self, _b):
        self.i += 1
        if self.i < 3:
            self._motion()
        else:
            self.title.set_label("Calibrated")
            self.body.set_label("Your head now maps correctly. Fine-tune anytime with the Invert toggles.")
            self._set_buttons(self._btn("Done", lambda _b: self.close(), suggested=True))

# ---- Manual yaw drift measurement ------------------------------------------
# Durations offered for the lay-flat measurement (seconds, label).
DRIFT_DURATIONS = [(10, "10 s (quick check)"), (60, "60 s"), (600, "10 min (most reliable)")]
DRIFT_WARMUP_S = 120.0          # recommended tracking time before measuring
DRIFT_SAMPLE_MS = 100
DRIFT_STALE_S = 1.0             # no packet for this long = interrupted
DRIFT_MOVE_TILT_DEG = 2.0       # pitch/roll change that counts as movement
DRIFT_MOVE_STEP_DEG = 1.0       # yaw change between 100 ms samples = movement
DRIFT_TINY_TOTAL_DEG = 0.15     # total yaw change below this is noise
DRIFT_TINY_RATE = 0.05          # deg/min below this is not worth correcting
DRIFT_MAX_RESIDUAL_DEG = 0.5    # RMS scatter around the line = unstable


def _fit_slope(ts, ys):
    """Least-squares slope (units/second) and RMS residual."""
    n = len(ts)
    if n < 3:
        return 0.0, float("inf")
    mt = sum(ts) / n
    my = sum(ys) / n
    sxx = sum((t - mt) ** 2 for t in ts)
    if sxx <= 0:
        return 0.0, float("inf")
    slope = sum((t - mt) * (y - my) for t, y in zip(ts, ys)) / sxx
    resid = math.sqrt(sum((y - (my + slope * (t - mt))) ** 2 for t, y in zip(ts, ys)) / n)
    return slope, resid


def analyze_drift(ts, ys, duration, warm_s):
    """Classify a lay-flat yaw recording. Returns (rate deg/min or None, title, detail).
    rate is None whenever the result must not be offered for use."""
    if len(ts) < max(10, int(duration * 1000 / DRIFT_SAMPLE_MS * 0.8)):
        return None, "Not enough data", "Too few samples arrived. Check that tracking is running and try again."
    slope, resid = _fit_slope(ts, ys)
    rate = slope * 60.0
    total = ys[-1] - ys[0]
    third = len(ts) // 3
    segs = [_fit_slope(ts[i * third:(i + 1) * third], ys[i * third:(i + 1) * third])[0] * 60.0
            for i in range(3)]
    seg_txt = " / ".join(f"{r:+.2f}" for r in segs)
    if resid > DRIFT_MAX_RESIDUAL_DEG:
        return None, "Unstable reading", (
            f"Yaw wandered {resid:.2f}° around a straight line. Something moved or the "
            "sensor is not settled. Lay the headset flat and still, then measure again.")
    # Settling: the early part drifted much faster than the late part. A start-up
    # jump is NOT a steady drift and must never become a permanent correction.
    early, late = segs[0], segs[2]
    if abs(early - late) > max(0.3, 0.5 * max(abs(early), abs(late))):
        return None, "Still settling", (
            f"Drift rate changed during the measurement (first/middle/last third: {seg_txt}°/min). "
            "That usually means the tracker was still settling after start-up or a recenter, "
            "so the rate cannot be trusted as a steady drift. Leave tracking running for a few "
            "minutes, then use a 60 s or 10 min measurement.")
    if abs(total) < DRIFT_TINY_TOTAL_DEG or abs(rate) < DRIFT_TINY_RATE:
        return None, "No meaningful drift", (
            f"Yaw changed {total:+.2f}° ({rate:+.3f}°/min), within measurement noise. "
            "No correction is recommended; Reset if one is applied and you are unsure.")
    if abs(rate) > YAW_DRIFT_LIMIT:
        return None, "Reading out of range", (
            f"{rate:+.2f}°/min is beyond the ±{YAW_DRIFT_LIMIT:.0f}°/min correction range. "
            "This is almost always movement or start-up settling, not steady drift.")
    if duration < 60 and warm_s < DRIFT_WARMUP_S:
        return None, "Too soon after start", (
            f"Measured {rate:+.3f}°/min, but tracking had only run {warm_s:.0f} s. A 10 s check "
            "cannot tell start-up settling from steady drift. Wait at least "
            f"{DRIFT_WARMUP_S:.0f} s or use a longer measurement.")
    caveat = ""
    if duration < 60:
        caveat = " A 10 s check is coarse; confirm with 60 s or 10 min before relying on it."
    elif warm_s < DRIFT_WARMUP_S:
        caveat = f" Tracking had only run {warm_s:.0f} s before measuring; consider repeating later."
    return rate, "Steady drift measured", (
        f"Observed {describe_drift(rate)} (thirds: {seg_txt}°/min, scatter {resid:.2f}°)."
        + caveat + " Nothing is applied until you press Apply.")


class DriftDialog(Adw.Window):
    """Measure yaw drift with the headset lying still, then let the user apply a
    chosen fraction of it. Nothing is ever applied without the Apply button."""

    def __init__(self, parent, transient=None):
        super().__init__(transient_for=transient or parent, modal=True, title="Yaw drift",
                         default_width=520, default_height=560)
        self.parent = parent
        self._timer = 0
        self._candidate = clamp_yaw_drift(parent.cfg.get("yaw_drift_measured", 0.0))
        self._ts, self._ys = [], []

        tv = Adw.ToolbarView()
        tv.add_top_bar(Adw.HeaderBar())
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        for side in ("top", "bottom", "start", "end"):
            getattr(box, f"set_margin_{side}")(20)

        def label(text="", css=None):
            lbl = Gtk.Label(label=text, xalign=0)
            lbl.set_wrap(True)
            for c in (css or []):
                lbl.add_css_class(c)
            return lbl

        self.applied_lbl = label(css=["heading"])
        box.append(self.applied_lbl)
        box.append(label(
            "How to measure: start tracking and leave it running for a few minutes "
            "(the first 30–60 s after start or recenter can shift several degrees and is "
            "not steady drift). Lay the headset flat on a table, do not touch it, then Measure. "
            "Longer measurements are more reliable.", ["dim-label"]))

        row = Gtk.Box(spacing=10)
        self.duration = Gtk.DropDown.new_from_strings([d[1] for d in DRIFT_DURATIONS])
        self.duration.set_selected(1)
        self.measure_btn = Gtk.Button(label="Measure")
        self.measure_btn.add_css_class("suggested-action")
        self.measure_btn.connect("clicked", self._on_measure)
        self.cancel_btn = Gtk.Button(label="Cancel")
        self.cancel_btn.set_sensitive(False)
        self.cancel_btn.connect("clicked", lambda _b: self._abort("Measurement cancelled."))
        row.append(self.duration)
        row.append(self.measure_btn)
        row.append(self.cancel_btn)
        box.append(row)
        self.progress = Gtk.ProgressBar(show_text=True)
        box.append(self.progress)
        self.result_title = label(css=["heading"])
        self.result_body = label(css=["dim-label"])
        box.append(self.result_title)
        box.append(self.result_body)

        box.append(Gtk.Separator())
        box.append(label("Observed drift (°/min) · negative or positive yaw", ["caption"]))
        self.rate = Gtk.SpinButton.new_with_range(-5.0, 5.0, 0.01)
        self.rate.set_digits(3)
        self.rate.set_value(self._candidate)
        self.rate.connect("value-changed", self._edit_rate)
        box.append(self.rate)
        self.candidate_lbl = label()
        box.append(self.candidate_lbl)
        box.append(label("Strength (percent of the measured rate to cancel)", ["caption"]))
        self.strength = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 5)
        self.strength.set_value(float(parent.cfg.get("yaw_drift_strength", 100)))
        self.strength.set_draw_value(True)
        self.strength.set_value_pos(Gtk.PositionType.RIGHT)
        self.strength.connect("value-changed", lambda _s: self._refresh())
        box.append(self.strength)
        btns = Gtk.Box(spacing=10, halign=Gtk.Align.END)
        self.reset_btn = Gtk.Button(label="Reset to zero")
        self.reset_btn.add_css_class("destructive-action")
        self.reset_btn.connect("clicked", self._on_reset)
        self.apply_btn = Gtk.Button(label="Apply")
        self.apply_btn.add_css_class("suggested-action")
        self.apply_btn.connect("clicked", self._on_apply)
        btns.append(self.reset_btn)
        btns.append(self.apply_btn)
        box.append(btns)

        scroller = Gtk.ScrolledWindow(vexpand=True)
        scroller.set_child(box)
        tv.set_content(scroller)
        self.set_content(tv)
        add_escape_to_close(self)
        self.connect("close-request", self._on_close)
        self._refresh()

    # ---- state -----------------------------------------------------------
    def _edit_rate(self, widget):
        self._candidate = widget.get_value()
        self._refresh()

    def _pending(self) -> float:
        return clamp_yaw_drift(self._candidate * self.strength.get_value() / 100.0)

    def _refresh(self):
        cfg = self.parent.cfg
        applied = clamp_yaw_drift(cfg.get("yaw_drift", 0.0))
        self.applied_lbl.set_label(f"Applied now: {describe_drift(applied)}")
        pending = self._pending()
        measuring = bool(self._timer)
        self.rate.set_sensitive(not measuring)
        self.strength.set_sensitive(not measuring)
        if abs(self._candidate) < 0.005:
            self.candidate_lbl.set_label("Measure drift or enter a signed rate.")
        else:
            self.candidate_lbl.set_label(
                f"Observed: {describe_drift(self._candidate)}\n"
                f"Pending (not applied): {describe_drift(pending)}")
        self.apply_btn.set_sensitive(not measuring and abs(self._candidate) >= 0.005
                                     and abs(pending - applied) > 1e-6)
        self.reset_btn.set_sensitive(not measuring)
        self.measure_btn.set_sensitive(not measuring)
        self.duration.set_sensitive(not measuring)
        self.cancel_btn.set_sensitive(measuring)

    def _on_apply(self, _b):
        p = self.parent
        p.cfg["yaw_drift_measured"] = round(self._candidate, 4)
        p.cfg["yaw_drift_strength"] = int(round(self.strength.get_value()))
        p._set_cfg("yaw_drift", round(self._pending(), 4))
        save_config(p.cfg)
        p._refresh_drift_row()
        p._toast(f"Yaw drift correction applied: {describe_drift(p.cfg['yaw_drift'])}")
        self._refresh()

    def _on_reset(self, _b):
        p = self.parent
        self._candidate = 0.0
        self.rate.set_value(0)
        p.cfg["yaw_drift_measured"] = 0.0
        p._set_cfg("yaw_drift", 0.0)
        save_config(p.cfg)
        p._refresh_drift_row()
        p._toast("Yaw drift correction reset to zero.")
        self.result_title.set_label("")
        self.result_body.set_label("")
        self._refresh()

    # ---- measurement -----------------------------------------------------
    def _base_yaw(self):
        """Undo the optional remap. JSON precedes OpenTrack gain and dead zone."""
        cfg = self.parent.cfg
        src = cfg.get("out_src", [0, 1, 2])
        sign = cfg.get("out_sign", [1, 1, 1])
        t = self.parent.target
        for k in range(3):
            if int(src[k]) % 3 == 0:
                return (-1.0 if sign[k] < 0 else 1.0) * float(t.get(KEYS[k], 0.0))
        return None

    def _tilt(self):
        t = self.parent.target
        return float(t.get("pitch", 0.0)), float(t.get("roll", 0.0))

    def _fresh(self) -> bool:
        last = getattr(self.parent, "last_packet_mono", None)
        return bool(self.parent.proc) and last is not None and time.monotonic() - last < DRIFT_STALE_S

    def _on_measure(self, _b):
        p = self.parent
        if not p.proc:
            self._show("Tracking is not running", "Start tracking first.")
            return
        if not self._fresh():
            self._show("No data", "No tracking data is arriving (is output paused?).")
            return
        if self._base_yaw() is None:
            self._show("Yaw not mapped", "No output carries the filter's yaw. Re-run Calibrate.")
            return
        self._duration = DRIFT_DURATIONS[self.duration.get_selected()][0]
        started = getattr(p, "stream_started", None)
        self._warm = time.monotonic() - started if started else 0.0
        # Reconstruct uncorrected yaw without changing the live output.
        self._existing = clamp_yaw_drift(p.cfg.get("yaw_drift", 0.0))
        self._reset = p.target.get("resetCounter")
        self._ts, self._ys = [], []
        self._t0 = time.monotonic() + 0.5
        self._prev = None
        self._unwrap = 0.0
        self._tilt0 = None
        warm_note = ("" if self._warm >= DRIFT_WARMUP_S else
                     f" Tracking has only run {self._warm:.0f} s; early readings may include settling.")
        self._show("Measuring…", "Keep the headset flat and still." + warm_note)
        self._timer = GLib.timeout_add(DRIFT_SAMPLE_MS, self._sample)
        self._refresh()

    def _sample(self):
        now = time.monotonic()
        if not self._fresh():
            self._abort("Interrupted: tracking data stopped arriving (disconnected, paused or stopped).")
            return False
        if now < self._t0:
            return True
        if self.parent.target.get("resetCounter") != self._reset:
            self._abort("Interrupted by a headset reference reset.")
            return False
        raw = self._base_yaw()
        if raw is None:
            self._abort("Interrupted: the output mapping changed during measurement.")
            return False
        if self._prev is not None:
            step = ((raw - self._prev + 180.0) % 360.0) - 180.0
            if abs(step) > DRIFT_MOVE_STEP_DEG:
                self._abort(f"Movement detected (yaw jumped {step:+.1f}°). Keep the headset still.")
                return False
            self._unwrap += step
        self._prev = raw
        pitch, roll = self._tilt()
        if self._tilt0 is None:
            self._tilt0 = (pitch, roll)
        elif (abs(pitch - self._tilt0[0]) > DRIFT_MOVE_TILT_DEG
              or abs(roll - self._tilt0[1]) > DRIFT_MOVE_TILT_DEG):
            self._abort("Movement detected (pitch/roll changed). Keep the headset flat and still.")
            return False
        t = now - self._t0
        self._ts.append(t)
        self._ys.append(self._unwrap + self._existing * t / 60.0)
        frac = min(1.0, t / self._duration)
        self.progress.set_fraction(frac)
        self.progress.set_text(f"{t:.0f} / {self._duration} s   yaw change {self._unwrap:+.2f}°")
        if t >= self._duration:
            self._timer = 0
            rate, title, detail = analyze_drift(self._ts, self._ys, self._duration, self._warm)
            if rate is not None:
                self.rate.set_value(clamp_yaw_drift(rate))
            self._show(title, detail)
            self._refresh()
            return False
        return True

    def _abort(self, why):
        if self._timer:
            GLib.source_remove(self._timer)
            self._timer = 0
        self.progress.set_fraction(0.0)
        self.progress.set_text("")
        self._show("No result", why + " Nothing was changed.")
        self._refresh()

    def _show(self, title, body):
        self.result_title.set_label(title)
        self.result_body.set_label(body)

    def _on_close(self, *_):
        if self._timer:
            GLib.source_remove(self._timer)
            self._timer = 0
        return False



# A best-effort list of titles known to support head tracking through the
# TrackIR / freetrack protocol (which is what OpenTrack emits). Matched as
# case-insensitive name fragments. It is not exhaustive: a game not listed here
# may still work, and this makes no promise about any specific title. Extend
# freely as people confirm more games.
_HEAD_TRACKING_TITLES = (
    "assetto corsa", "iracing", "rfactor", "automobilista", "project cars",
    "dirt rally", "raceroom", "beamng", "live for speed", "richard burns rally",
    "le mans ultimate", "wrc", "euro truck simulator", "american truck simulator",
    "microsoft flight simulator", "flight simulator", "x-plane", "dcs world",
    "il-2", "war thunder", "falcon bms", "falcon 4.0", "elite dangerous",
    "star citizen", "flightgear", "prepar3d", "aerofly", "arma", "squad", "dayz",
)


def supports_head_tracking(name: str) -> bool:
    """True if the title is on the curated head-tracking list. A False only means
    'not on our list', never 'confirmed unsupported'."""
    n = name.lower()
    return any(frag in n for frag in _HEAD_TRACKING_TITLES)


class SetupGameDialog(Adw.Window):
    """Two-path game setup: pick an installed Steam (Proton) game to configure
    automatically, or launch OpenTrack for a native/other game. The tracker itself
    is game-agnostic; this only wires up OpenTrack per game."""

    def __init__(self, parent):
        super().__init__(transient_for=parent, modal=True, title="Set up a game",
                         default_width=500, default_height=560)
        self.parent = parent
        self.toolbar = Adw.ToolbarView()
        self.toolbar.add_top_bar(Adw.HeaderBar())
        self.set_content(self.toolbar)
        add_escape_to_close(self)
        self._show_list()

    def _show_list(self):
        page = Adw.PreferencesPage()
        g = Adw.PreferencesGroup(
            title="Steam (Proton) games",
            description="Pick a game to set it up. Not all games support head "
                        "tracking. A check marks titles known to work with "
                        "TrackIR/OpenTrack; unmarked games may still work.")
        games = list_proton_games()
        if games:
            for appid, name in games:
                known = supports_head_tracking(name)
                subtitle = f"App {appid}  •  head tracking supported" if known else f"App {appid}"
                row = Adw.ActionRow(title=name, subtitle=subtitle)
                row.set_activatable(True)
                if known:
                    check = Gtk.Image(icon_name="emblem-ok-symbolic")
                    check.set_tooltip_text("Known to support head tracking (TrackIR/OpenTrack)")
                    check.add_css_class("success")
                    row.add_suffix(check)
                row.add_suffix(Gtk.Image(icon_name="go-next-symbolic"))
                row.connect("activated", lambda r, a=appid, n=name: self._setup_game(a, n))
                g.add(row)
        else:
            g.add(Adw.ActionRow(title="No Proton games found",
                                subtitle="Launch a game once so Steam creates its prefix, then reopen this."))
        page.add(g)

        other = Adw.PreferencesGroup(title="Other")
        native = Adw.ActionRow(title="Native Linux or other game",
                               subtitle="Opens OpenTrack so you can set its Output for your game")
        native.set_activatable(True)
        native.add_suffix(Gtk.Image(icon_name="go-next-symbolic"))
        native.connect("activated", lambda r: (self.parent._launch_opentrack(None), self.close()))
        other.add(native)
        page.add(other)
        self.toolbar.set_content(page)

    def _setup_game(self, appid, name):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=16, valign=Gtk.Align.CENTER)
        for side in ("top", "bottom", "start", "end"):
            getattr(box, f"set_margin_{side}")(28)
        spinner = Gtk.Spinner(); spinner.start(); spinner.set_size_request(32, 32)
        lbl = Gtk.Label(label=f"Setting up {name}…\nFirst run downloads OpenTrack (about a minute).")
        lbl.set_justify(Gtk.Justification.CENTER); lbl.set_wrap(True)
        box.append(spinner); box.append(lbl)
        self.toolbar.set_content(box)

        script = str(SCRIPTS_DIR / "setup-steam-game.sh")

        def worker():
            try:
                r = subprocess.run([script, appid], capture_output=True, text=True, timeout=900)
                ok, out = r.returncode == 0, (r.stdout or "") + (r.stderr or "")
            except Exception as exc:  # noqa: BLE001
                ok, out = False, str(exc)
            GLib.idle_add(self._setup_done, name, ok, out)

        threading.Thread(target=worker, daemon=True).start()

    def _setup_done(self, name, ok, out):
        page = Adw.PreferencesPage()
        if ok:
            # User-specific path, computed from this user's data dir (never hardcoded).
            wrapper = str(Path(GLib.get_user_data_dir()) / "sony-head-tracker" / "proton-launch.sh")
            launch = f"{wrapper} %command%"

            g = Adw.PreferencesGroup(title=f"{name} is ready",
                                     description="A one-time setup in Steam. Do these three steps:")
            step1 = Adw.ActionRow(
                title="1.  Open the game's Launch Options in Steam",
                subtitle=f"In your Library, right-click {name} → Properties → General → "
                         "Launch Options. That box is where the line below goes.")
            step1.set_subtitle_lines(0)
            g.add(step1)

            step2 = Adw.ActionRow(title="2.  Paste this exact line into that box")
            step2.set_subtitle(launch)
            step2.set_subtitle_selectable(True)   # user can also select it manually
            step2.set_subtitle_lines(0)
            copy = Gtk.Button(label="Copy", valign=Gtk.Align.CENTER)
            copy.add_css_class("suggested-action")
            copy.connect("clicked", lambda b: (
                Gdk.Display.get_default().get_clipboard().set(launch),
                self.parent._toast("Copied. Click the Launch Options box in Steam and press Ctrl+V.")))
            step2.add_suffix(copy)
            g.add(step2)

            step3 = Adw.ActionRow(
                title="3.  Play",
                subtitle=f"Press Start here, then launch {name} from Steam. OpenTrack "
                         "starts inside the game on its own; press Recenter here while looking forward.")
            step3.set_subtitle_lines(0)
            g.add(step3)
            page.add(g)

            tip = Adw.PreferencesGroup()
            tip.add(Adw.ActionRow(
                title="Notes",
                subtitle="Paste replaces anything already in Launch Options. You only do this "
                         "once per game; the line is the same for every game."))
            page.add(tip)
        else:
            g = Adw.PreferencesGroup(title="Setup failed")
            g.add(Adw.ActionRow(title="Something went wrong",
                                subtitle=(out.strip()[-160:] if out.strip() else "unknown error")))
            page.add(g)
        self.toolbar.set_content(page)


# ---------------------------------------------------------------------------
# Headphone controls (docs/COMPANION.md). Entirely separate from the motion
# tracker: its own helper process, its own window, started only on request.
# ---------------------------------------------------------------------------

HEADPHONES_HELPER = "sony-headphones"


def find_headphones_helper() -> str | None:
    """Locate the `sony-headphones` helper: env override, beside the tracker CLI,
    the repo's build trees, then PATH."""
    cands = [os.environ.get("SONY_HEADPHONES_BIN")]
    cli = find_tracker_binary()
    if cli:
        cands.append(str(Path(cli).resolve().parent / HEADPHONES_HELPER))
    for sub in ("build/linux", "build/linux-v3", "build"):
        cands.append(str(REPO_ROOT / sub / HEADPHONES_HELPER))
    cands.append(shutil.which(HEADPHONES_HELPER))
    for cand in cands:
        if cand and Path(cand).is_file() and os.access(cand, os.X_OK):
            return cand
    return None


class HeadphoneSession:
    """One `sony-headphones --json` child. Strictly one command in flight; every
    read is asynchronous on the GLib main loop. Callbacks receive a dict, or None
    when the session ended (EOF / spawn failure)."""

    def __init__(self, helper: str):
        self.helper = helper
        self.proc = None
        self.stdin = None
        self.stdout = None
        self.cancel = Gio.Cancellable()
        self.pending = None          # callback awaiting the next line
        self.alive = False

    def start(self, on_first):
        try:
            self.proc = Gio.Subprocess.new(
                [self.helper, "--json"],
                Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE
                | Gio.SubprocessFlags.STDERR_SILENCE)
        except GLib.Error as e:
            GLib.idle_add(lambda m=str(e.message): (on_first(None, m), False)[1])
            return
        self.alive = True
        self.stdin = self.proc.get_stdin_pipe()
        self.stdout = Gio.DataInputStream.new(self.proc.get_stdout_pipe())
        self.pending = lambda obj: on_first(obj, None if obj else "Helper exited")
        self._read()

    def _read(self):
        self.stdout.read_line_async(GLib.PRIORITY_DEFAULT, self.cancel, self._on_line)

    def _on_line(self, stream, res):
        try:
            line, _len = stream.read_line_finish_utf8(res)
        except GLib.Error:
            line = None
        cb, self.pending = self.pending, None
        if line is None:                       # EOF: discard the session
            self.alive = False
            if cb:
                cb(None)
            return
        line = line.strip()
        obj = None
        if line:
            try:
                obj = json.loads(line)
            except ValueError:
                obj = {"connected": False, "summary": "", "message": f"Unreadable reply: {line[:120]}"}
        if obj is None:                        # blank line, keep waiting
            self.pending = cb
            self._read()
            return
        if cb:
            cb(obj)
        if self.alive:
            self._read()

    @property
    def busy(self) -> bool:
        return self.pending is not None

    def send(self, cmd: str, cb) -> bool:
        if not self.alive or self.busy:
            return False
        self.pending = cb
        try:
            self.stdin.write_all((cmd + "\n").encode("utf-8"), None)
            self.stdin.flush(None)
        except GLib.Error:
            self.pending = None
            self.alive = False
            GLib.idle_add(lambda: (cb(None), False)[1])
        return True

    def quit(self):
        """Send `quit` (no reply follows) and drop the session."""
        if self.alive:
            try:
                self.stdin.write_all(b"quit\n", None)
                self.stdin.close(None)
            except GLib.Error:
                pass
        self.alive = False
        self.pending = None
        self.cancel.cancel()
        if self.proc:
            p = self.proc
            # Give it a moment to exit cleanly, then make sure it is gone.
            GLib.timeout_add_seconds(2, lambda: (p.force_exit(), False)[1])


class HeadphonesWindow(Adw.Window):
    """Headphone settings panel. Nothing is spawned, connected or written until
    the user asks; every edit is followed by the helper's read-back state."""

    def __init__(self, parent):
        super().__init__(transient_for=parent, modal=False, title="Headphone controls",
                         default_width=480, default_height=720)
        add_escape_to_close(self)
        self.session: HeadphoneSession | None = None
        self.state: dict = {}
        self.devices: list[str] = []
        self._building = False

        self.toast = Adw.ToastOverlay()
        self.tv = Adw.ToolbarView()
        header = Adw.HeaderBar()
        self.spinner = Gtk.Spinner()
        header.pack_start(self.spinner)
        self.refresh_btn = Gtk.Button(icon_name="view-refresh-symbolic",
                                      tooltip_text="Re-read settings from the headphones")
        self.refresh_btn.connect("clicked", lambda *_: self._command("refresh"))
        header.pack_end(self.refresh_btn)
        self.disc_btn = Gtk.Button(label="Disconnect")
        self.disc_btn.connect("clicked", lambda *_: self._end_session(show_idle=True))
        header.pack_end(self.disc_btn)
        self.tv.add_top_bar(header)
        self.toast.set_child(self.tv)
        self.set_content(self.toast)
        self.connect("close-request", self._on_close)

        self.helper = find_headphones_helper()
        if self.helper:
            self._show_idle()
        else:
            self._show_unavailable()

    # ---- page plumbing -------------------------------------------------
    def _set_page(self, widget, connected=False):
        self.refresh_btn.set_visible(connected)
        self.disc_btn.set_visible(self.session is not None and self.session.alive)
        self.tv.set_content(widget)

    def _set_busy(self, busy: bool):
        self.spinner.set_spinning(busy)
        page = self.tv.get_content()
        if page is not None:
            page.set_sensitive(not busy)
        self.refresh_btn.set_sensitive(not busy)

    def _status_page(self, icon, title, desc, buttons=()):
        sp = Adw.StatusPage(icon_name=icon, title=title, description=desc)
        if buttons:
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12,
                          halign=Gtk.Align.CENTER)
            for b in buttons:
                box.append(b)
            sp.set_child(box)
        return sp

    def _pill(self, label, cb, suggested=True):
        b = Gtk.Button(label=label)
        b.add_css_class("pill")
        if suggested:
            b.add_css_class("suggested-action")
        b.connect("clicked", lambda *_: cb())
        return b

    def _show_unavailable(self):
        exp = Gtk.Expander(label="Build it from source")
        cmd = ("cmake -S . -B build/linux -DCMAKE_BUILD_TYPE=Release\n"
               "cmake --build build/linux --target sony-headphones")
        lbl = Gtk.Label(label=cmd, selectable=True, xalign=0, wrap=True)
        lbl.add_css_class("monospace")
        lbl.add_css_class("card")
        lbl.set_margin_top(8)
        exp.set_child(lbl)
        retry = self._pill("Look again", self._recheck, suggested=False)
        self._set_page(self._status_page(
            "audio-headphones-symbolic", "Headphone controls unavailable",
            f"The <b>{HEADPHONES_HELPER}</b> helper was not found beside the tracker, "
            "in build/linux, build/linux-v3 or on PATH.\nHead tracking is not affected.",
            (exp, retry)))

    def _recheck(self):
        self.helper = find_headphones_helper()
        if self.helper:
            self._show_idle()
        else:
            self.toast.add_toast(Adw.Toast(title="Still not found"))

    def _show_idle(self):
        self._set_page(self._status_page(
            "audio-headphones-symbolic", "Headphone controls",
            "Detect paired Sony headphones to view and change their settings. "
            "This is independent of head tracking and changes nothing until you edit a setting.",
            (self._pill("Detect headphones", self._detect),)))

    # ---- session lifecycle ---------------------------------------------
    def _detect(self):
        self._end_session(show_idle=False)
        self.session = HeadphoneSession(self.helper)
        self._set_page(self._status_page("content-loading-symbolic", "Detecting…",
                                         "Looking for paired headphones."))
        self._set_busy(True)
        self.session.start(self._on_devices)

    def _on_devices(self, obj, err):
        self._set_busy(False)
        if obj is None or not isinstance(obj.get("devices"), list):
            self._end_session(show_idle=False)
            self._set_page(self._status_page(
                "dialog-error-symbolic", "Could not start the helper",
                err or (obj or {}).get("message") or "Unexpected first reply.",
                (self._pill("Try again", self._detect),)))
            return
        self.devices = [str(d) for d in obj["devices"]]
        if not self.devices:
            self._set_page(self._status_page(
                "audio-headphones-symbolic", "No headphones found",
                "Pair and connect your headphones in system Bluetooth settings, then rescan.",
                (self._pill("Rescan", self._detect),)))
            return
        page = Adw.PreferencesPage()
        grp = Adw.PreferencesGroup(title="Detected headphones",
                                   description="Choose a device to connect.")
        for i, name in enumerate(self.devices, start=1):
            row = Adw.ActionRow(title=GLib.markup_escape_text(name))
            btn = Gtk.Button(label="Connect", valign=Gtk.Align.CENTER)
            btn.add_css_class("suggested-action")
            btn.connect("clicked", lambda _b, n=i: self._connect(n))
            row.add_suffix(btn)
            row.set_activatable_widget(btn)
            grp.add(row)
        page.add(grp)
        rg = Adw.PreferencesGroup()
        rb = Gtk.Button(label="Rescan", halign=Gtk.Align.CENTER)
        rb.add_css_class("pill")
        rb.connect("clicked", lambda *_: self._detect())
        rg.add(rb)
        page.add(rg)
        self._set_page(page)

    def _connect(self, index: int):
        self._command(f"connect {index}")

    def _end_session(self, show_idle=True):
        if self.session:
            self.session.quit()
        self.session = None
        self.state = {}
        if show_idle:
            self._show_idle() if self.helper else self._show_unavailable()

    def _on_close(self, *_):
        self._end_session(show_idle=False)
        return False

    # ---- commands ------------------------------------------------------
    def _command(self, cmd: str):
        if not self.session or not self.session.alive:
            self.toast.add_toast(Adw.Toast(title="Session ended, detect again"))
            self._end_session(show_idle=True)
            return
        if self.session.send(cmd, self._on_reply):
            self._set_busy(True)

    def _on_reply(self, obj):
        self._set_busy(False)
        if obj is None:
            self.session = None
            self.state = {}
            self._set_page(self._status_page(
                "dialog-warning-symbolic", "Helper stopped",
                "The headphone helper exited. Head tracking is not affected.",
                (self._pill("Detect again", self._detect),)))
            return
        self.state = obj
        diag = obj.get("diagnostics")
        if not obj.get("connected"):
            msg = obj.get("message") or "Not connected."
            self._set_page(self._status_page(
                "network-offline-symbolic", "Not connected", msg,
                (self._pill("Back to devices", self._detect),)))
            return
        self._build_controls(obj)
        if obj.get("message"):
            self.toast.add_toast(Adw.Toast(title=GLib.markup_escape_text(str(obj["message"])), timeout=2))
        if isinstance(diag, str):
            self._show_diagnostics(diag)

    # ---- controls ------------------------------------------------------
    def _switch_row(self, grp, key, title, subtitle=None, confirm=None):
        if key not in self.state:
            return False
        row = Adw.SwitchRow(title=title)
        if subtitle:
            row.set_subtitle(subtitle)
        row.set_active(bool(self.state[key]))

        def changed(r, _p):
            if self._building:
                return
            val = int(r.get_active())
            if confirm:
                self._building = True
                r.set_active(not r.get_active())    # revert until confirmed
                self._building = False
                confirm(val)
            else:
                self._command(f"{key} {val}")
        row.connect("notify::active", changed)
        grp.add(row)
        return True

    def _combo_row(self, grp, key, opts_key, title):
        opts = self.state.get(opts_key)
        if key not in self.state or not isinstance(opts, list) or not opts:
            return False
        row = Adw.ComboRow(title=title, model=Gtk.StringList.new([str(o) for o in opts]))
        idx = int(self.state.get(key) or 0)
        if 0 <= idx < len(opts):
            row.set_selected(idx)

        def changed(r, _p):
            if not self._building:
                self._command(f"{key} {r.get_selected()}")
        row.connect("notify::selected", changed)
        grp.add(row)
        return True

    def _build_controls(self, st: dict):
        self._building = True
        try:
            page = Adw.PreferencesPage()

            # Device summary
            g = Adw.PreferencesGroup(title=GLib.markup_escape_text(st.get("summary") or "Connected"))
            if "firmware" in st:
                g.add(Adw.ActionRow(title="Firmware", subtitle=GLib.markup_escape_text(str(st["firmware"]))))
            page.add(g)

            # Sound / noise
            if "noise" in st:
                g = Adw.PreferencesGroup(title="Noise control")
                modes = [("nc", "Noise cancelling"), ("ambient", "Ambient sound"), ("off", "Off")]
                row = Adw.ComboRow(title="Mode", model=Gtk.StringList.new([m[1] for m in modes]))
                cur = next((i for i, m in enumerate(modes) if m[0] == st.get("noise")), 0)
                row.set_selected(cur)
                g.add(row)
                amax = int(st.get("ambientMax") or 0)
                level = voice = None
                if amax >= 1:
                    level = Adw.SpinRow.new_with_range(1, amax, 1)
                    level.set_title("Ambient level")
                    level.set_value(min(max(int(st.get("ambient") or 1), 1), amax))
                    level.set_visible(st.get("noise") == "ambient")
                    g.add(level)
                if "voice" in st:
                    voice = Adw.SwitchRow(title="Focus on voice")
                    voice.set_active(bool(st["voice"]))
                    voice.set_visible(st.get("noise") == "ambient")
                    g.add(voice)
                apply_row = Adw.ActionRow(title="Apply ambient settings")
                ab = Gtk.Button(label="Apply", valign=Gtk.Align.CENTER)
                apply_row.add_suffix(ab)
                apply_row.set_visible(st.get("noise") == "ambient" and (level or voice) is not None)
                g.add(apply_row)

                def send_ambient():
                    lv = int(level.get_value()) if level else 1
                    vc = int(voice.get_active()) if voice else 0
                    self._command(f"ambient {lv} {vc}")

                def mode_changed(r, _p):
                    if self._building:
                        return
                    m = modes[r.get_selected()][0]
                    if m == "ambient":
                        send_ambient()
                    else:
                        self._command(m)
                row.connect("notify::selected", mode_changed)
                ab.connect("clicked", lambda *_: send_ambient())
                page.add(g)

            # Equalizer
            bands = st.get("bands")
            if "presets" in st or isinstance(bands, list):
                g = Adw.PreferencesGroup(title="Equalizer")
                presets = st.get("presets") or []
                if presets and "preset" in st:
                    names = [str(p.get("name", p.get("id"))) for p in presets]
                    ids = [p.get("id") for p in presets]
                    prow = Adw.ComboRow(title="Preset", model=Gtk.StringList.new(names))
                    if st["preset"] in ids:
                        prow.set_selected(ids.index(st["preset"]))

                    def preset_changed(r, _p):
                        if not self._building:
                            self._command(f"preset {ids[r.get_selected()]}")
                    prow.connect("notify::selected", preset_changed)
                    g.add(prow)
                scales = []
                bass_scale = None
                if isinstance(bands, list) and bands:
                    lo, hi = int(st.get("min", -10)), int(st.get("max", 10))
                    freqs = st.get("frequencies") or []
                    box = Gtk.Box(spacing=6, homogeneous=True, margin_top=12, margin_bottom=6)
                    box.add_css_class("card")

                    def column(label, value, lo_, hi_):
                        col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4,
                                      margin_top=8, margin_bottom=8)
                        sc = Gtk.Scale.new_with_range(Gtk.Orientation.VERTICAL, lo_, hi_, 1)
                        sc.set_inverted(True)
                        sc.set_draw_value(True)
                        sc.set_value_pos(Gtk.PositionType.TOP)
                        sc.set_digits(0)
                        sc.set_vexpand(True)
                        sc.set_size_request(-1, 160)
                        sc.set_value(value)
                        col.append(sc)
                        lab = Gtk.Label(label=label)
                        lab.add_css_class("caption")
                        col.append(lab)
                        box.append(col)
                        return sc

                    if "bass" in st:
                        bass_scale = column("Bass", int(st["bass"]), -10, 10)
                    for i, v in enumerate(bands):
                        f = freqs[i] if i < len(freqs) else None
                        lab = (f"{f / 1000:g}k" if f and f >= 1000 else f"{f}") if f else f"B{i + 1}"
                        scales.append(column(lab, int(v), lo, hi))
                    g.add(box)
                    act = Adw.ActionRow(title="Custom EQ",
                                        subtitle="Edits are sent only when you apply them")
                    ub = Gtk.Button(label="Undo", valign=Gtk.Align.CENTER,
                                    tooltip_text="Restore the previous EQ on the headphones")
                    ub.connect("clicked", lambda *_: self._command("undo"))
                    eb = Gtk.Button(label="Apply…", valign=Gtk.Align.CENTER)
                    eb.add_css_class("suggested-action")

                    def apply_eq(*_):
                        vals = [str(int(s.get_value())) for s in scales]
                        if bass_scale is not None:
                            vals.insert(0, str(int(bass_scale.get_value())))
                        cmd = "eq " + " ".join(vals)
                        self._confirm("Apply custom EQ?",
                                      "The headphones' equalizer will be overwritten. "
                                      "Undo restores the previous curve.",
                                      "Apply", lambda: self._command(cmd))
                    eb.connect("clicked", apply_eq)
                    act.add_suffix(ub)
                    act.add_suffix(eb)
                    g.add(act)
                page.add(g)

            # Features
            g = Adw.PreferencesGroup(title="Features")
            added = [self._switch_row(g, "dsee", "DSEE upscaling"),
                     self._switch_row(g, "speak", "Speak-to-chat"),
                     self._switch_row(g, "adaptive", "Adaptive sound control"),
                     self._combo_row(g, "power", "powerOptions", "Automatic power off"),
                     self._combo_row(g, "vpt", "vptOptions", "Surround (VPT)"),
                     self._combo_row(g, "position", "positionOptions", "Sound position")]
            if any(added):
                page.add(g)

            # Connection
            g = Adw.PreferencesGroup(title="Connection")
            added = [self._switch_row(g, "multipoint", "Multipoint",
                                      "Connect to two devices at once",
                                      confirm=self._confirm_multipoint),
                     self._switch_row(g, "pin", "Pin playback source")]
            sources = st.get("sources")
            can_switch = bool(st.get("canSwitch"))
            can_fix = can_switch and "pin" in st
            if isinstance(sources, list):
                for n, src in enumerate(sources, start=1):
                    sub = ", ".join(x for x, on in (("playing", src.get("playing")),
                                                    ("connected", src.get("connected"))) if on) or "idle"
                    row = Adw.ActionRow(title=GLib.markup_escape_text(str(src.get("name", f"Source {n}"))),
                                        subtitle=sub)
                    if can_switch:
                        b = Gtk.Button(label="Switch", valign=Gtk.Align.CENTER)
                        b.connect("clicked", lambda _b, k=n: self._command(f"switch {k}"))
                        row.add_suffix(b)
                    if can_fix:
                        b = Gtk.Button(label="Switch & pin", valign=Gtk.Align.CENTER,
                                       tooltip_text="Switch to this source and keep it")
                        b.connect("clicked", lambda _b, k=n: self._command(f"fix {k}"))
                        row.add_suffix(b)
                    g.add(row)
                sr = Adw.ActionRow(title="Playback sources")
                sb = Gtk.Button(label="Re-read", valign=Gtk.Align.CENTER)
                sb.connect("clicked", lambda *_: self._command("sources"))
                sr.add_suffix(sb)
                g.add(sr)
                added.append(True)
            if any(added):
                page.add(g)

            # Support
            g = Adw.PreferencesGroup(title="Support")
            dr = Adw.ActionRow(title="Diagnostics",
                               subtitle="Redacted report, shown for review. Nothing is uploaded.")
            db = Gtk.Button(label="Collect", valign=Gtk.Align.CENTER)
            db.connect("clicked", lambda *_: self._command("diagnostics"))
            dr.add_suffix(db)
            g.add(dr)
            page.add(g)

            self._set_page(page, connected=True)
        finally:
            self._building = False

    # ---- dialogs -------------------------------------------------------
    def _confirm(self, heading, body, action, on_ok, destructive=False):
        d = Adw.MessageDialog(transient_for=self, heading=heading, body=body)
        d.add_response("cancel", "Cancel")
        d.add_response("ok", action)
        d.set_response_appearance("ok", Adw.ResponseAppearance.DESTRUCTIVE if destructive
                                  else Adw.ResponseAppearance.SUGGESTED)
        d.set_default_response("cancel")
        d.connect("response", lambda _d, r: on_ok() if r == "ok" else None)
        d.present()

    def _confirm_multipoint(self, val: int):
        self._confirm("Change multipoint?",
                      "The headphones reconfigure their connections. Audio may be "
                      "interrupted and a second device may disconnect.",
                      "Turn on" if val else "Turn off",
                      lambda: self._command(f"multipoint {val} confirm"), destructive=True)

    def _show_diagnostics(self, text: str):
        win = Adw.Window(transient_for=self, modal=True, title="Diagnostics",
                         default_width=520, default_height=480)
        add_escape_to_close(win)
        tv = Adw.ToolbarView()
        hb = Adw.HeaderBar()
        copy = Gtk.Button(label="Copy")
        copy.add_css_class("suggested-action")

        def do_copy(*_):
            self.get_clipboard().set(text)
            copy.set_label("Copied")
        copy.connect("clicked", do_copy)
        hb.pack_end(copy)
        tv.add_top_bar(hb)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8,
                      margin_top=12, margin_bottom=12, margin_start=12, margin_end=12)
        note = Gtk.Label(label="Review before sharing. Nothing has been uploaded.",
                         xalign=0, wrap=True)
        note.add_css_class("dim-label")
        box.append(note)
        view = Gtk.TextView(editable=False, monospace=True, wrap_mode=Gtk.WrapMode.WORD_CHAR)
        view.get_buffer().set_text(text)
        sw = Gtk.ScrolledWindow(vexpand=True, child=view)
        sw.add_css_class("card")
        box.append(sw)
        tv.set_content(box)
        win.set_content(tv)
        win.present()


class TrackerApp(Adw.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID, flags=Gio.ApplicationFlags.DEFAULT_FLAGS)
        self.win = None

    def do_activate(self):
        if not self.win:
            self.win = TrackerWindow(self)
            for name, cb in (("about", self._about), ("grant", lambda *_: self.win.grant_access()),
                             ("reconnect_hid", lambda *_: self.win._nudge_hid(manual=True)),
                             ("install_opentrack", lambda *_: self.win.install_opentrack()),
                             ("headphones", self._headphones)):
                act = Gio.SimpleAction.new(name, None)
                act.connect("activate", cb)
                self.add_action(act)
        self.win.present()

    def _headphones(self, *_):
        # One panel at a time; it owns its helper process and ends it on close.
        hp = getattr(self, "hp_win", None)
        if hp is None or not hp.get_visible():
            hp = self.hp_win = HeadphonesWindow(self.win)
            hp.connect("close-request", lambda *_: (setattr(self, "hp_win", None), False)[1])
        hp.present()

    def _about(self, *_):
        about = Adw.AboutWindow(
            transient_for=self.win,
            application_name="Sony Head Tracker",
            application_icon=APP_ID,
            developer_name="Linux port (community)",
            version="linux",
            comments="Head tracking from Sony headphones over UDP to OpenTrack.\n"
                     "Linux port of Nicholas Slattery's Sony Head Tracker.",
            website="https://github.com/NicholasSlattery/sony-head-tracker",
            license_type=Gtk.License.MIT_X11,
        )
        about.present()


def main():
    # On Wayland the compositor derives the window's app-id from the program name,
    # and uses it to match the .desktop file for the taskbar/search icon. Without
    # this it would be "python3" and the icon would not stick. Must run before GTK
    # connects to the display.
    GLib.set_prgname(APP_ID)
    Adw.init()
    app = TrackerApp()
    return app.run(None)


if __name__ == "__main__":
    raise SystemExit(main())
