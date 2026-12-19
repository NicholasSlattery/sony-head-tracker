#include <cmath>
// main_linux.cpp
// POSIX CLI entry point: probe / dump / bridge, streaming head tracking over UDP
// to OpenTrack. The Windows GUI, one-click repair, and Bluetooth-rebind commands
// are intentionally omitted; on Linux pairing is done with bluetoothctl and the
// tracker appears directly as a /dev/hidraw* node.
#include "sony_head_tracker/hid_backend.hpp"
#include "sony_head_tracker/logger.hpp"
#include "sony_head_tracker/orientation.hpp"
#include "sony_head_tracker/output_udp.hpp"
#include "sony_head_tracker/platform_compat.hpp"
#include "sony_head_tracker/types.hpp"
#include "sony_head_tracker/version.hpp"

#include <fcntl.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>



namespace {

std::atomic_bool stopRequested{false};
void onSignal(int) { stopRequested = true; }

std::string narrow(std::wstring_view w) { return sony::wideToUtf8(w); }

void printUsage() {
    std::printf(
        "Sony Head Tracker (Linux) %s\n"
        "Streams head tracking from Sony headphones exposing the Android Head Tracker\n"
        "HID sensor, over UDP (OpenTrack + JSON). Pair the headset with bluetoothctl;\n"
        "it then appears as a /dev/hidraw* node.\n\n"
        "Usage:\n"
        "  sony-head-tracker probe                     list HID devices, flag the tracker\n"
        "  sony-head-tracker dump [--seconds N]        hex-dump raw input reports\n"
        "  sony-head-tracker bridge [--port 4242] [--seconds N]\n"
        "                           [--axis-map YXZ] [--invert XZ] [--smoothing 0.18]\n"
        "                           [--gain N] [--dead-zone N] [--yaw-drift -5..5]\n"
"                           [--private] [--osc-port N] [--no-opentrack] [--no-json]\n"
        "  sony-head-tracker help | version\n\n"
        "bridge sends six little-endian doubles (x, y, z, yaw, pitch, roll) to UDP\n"
        "127.0.0.1:<port> and a JSON datagram to <port>+1. Loopback only.\n"
        "--osc-port sends /ypr (three float32 degrees) to that port as well.\n"
        "--yaw-drift is a manual correction in degrees/minute of OBSERVED yaw drift\n"
        "(positive cancels yaw that creeps upward). Default 0; never set automatically.\n"
        "While bridging, 127.0.0.1:<port>+3 accepts RECENTER, PAUSE, RESUME and\n"
        "TOGGLE datagrams (see scripts/recenter.sh).\n",
        narrow(sony::kVersion).c_str());
}

void printDevice(const sony::DeviceInfo& d) {
    std::printf("HID %s\n  %s\n  usage 0x%04X:0x%04X  VID/PID %04X:%04X  input=%u bytes\n",
                narrow(d.instanceId).c_str(), narrow(d.product).c_str(),
                d.usagePage, d.usage, d.vendorId, d.productId, d.inputReportBytes);
    if (!d.sensorDescription.empty()) std::printf("  description: %s\n", d.sensorDescription.c_str());
    std::printf("  verified Android tracker: %s\n", d.androidHeadTracker ? "yes" : "no");
    if (d.accessDenied) std::printf("  (access denied; need a udev rule or run as root)\n");
}

const sony::DeviceInfo* findTracker(const std::vector<sony::DeviceInfo>& devices) {
    for (const auto& d : devices) if (d.androidHeadTracker) return &d;
    return nullptr;
}

int runProbe(sony::HidBackend& hid) {
    const auto devices = hid.enumerate();
    for (const auto& d : devices) printDevice(d);
    if (const auto* t = findTracker(devices)) {
        const auto name = narrow(t->product.empty() ? t->instanceId : t->product);
        if (t->accessDenied) {
            std::printf("\nDetected Android head tracker on '%s', but no device access yet.\n"
                        "Grant one-time access with the udev rule (then reconnect the headset):\n"
                        "  sudo cp extras/70-sony-head-tracker.rules /etc/udev/rules.d/\n"
                        "  sudo udevadm control --reload-rules && sudo udevadm trigger\n"
                        "or run this command with sudo.\n", name.c_str());
            return 4;
        }
        std::printf("\nVerified Android head tracker on '%s'.\n", name.c_str());
        return 0;
    }
    std::printf("\nNo Android Head Tracker HID sensor was found.\n"
                "Pair the headset over Bluetooth and make sure it is connected to this computer.\n");
    return 2;
}

int runDump(sony::HidBackend& hid, unsigned seconds) {
    const auto devices = hid.enumerate();
    const auto* tracker = findTracker(devices);
    if (!tracker) { std::fprintf(stderr, "No verified head tracker is accessible.\n"); return 2; }
    if (!hid.connect(*tracker, [](const std::vector<std::uint8_t>& b) { std::printf("%s\n", narrow(sony::hexDump(b)).c_str()); }, [](auto) {}))
        return 3;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!stopRequested && (!seconds || std::chrono::steady_clock::now() < deadline))
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    hid.disconnect();
    return 0;
}

int runBridge(sony::HidBackend& hid, int argc, char** argv) {
    double gain=1, deadZone=0;
    bool privateOutput=false;
    std::uint16_t port = 4242;
    unsigned seconds = 0;
    sony::FilterConfig config;
    std::uint16_t oscPort = 0;
    bool openTrackEnabled = true;
    bool jsonEnabled = true;
    // Final per-output Euler correction from the GUI's Calibrate wizard. Applied
    // here, after the shared filter, so the shared FilterConfig stays unchanged.
    std::array<unsigned, 3> outputSource{0, 1, 2};
    std::array<double, 3> outputSign{1.0, 1.0, 1.0};
    for (int i = 2; i < argc; ++i) {
        const std::string_view opt = argv[i];
        if (opt == "--private") { privateOutput=true; continue; }
        if (opt == "--gain" || opt == "--dead-zone") {
            if (++i >= argc) return 1;
            char* end=nullptr;
            const auto value=std::strtod(argv[i], &end);
            if (end==argv[i] || *end || !std::isfinite(value)) return 1;
            if (opt == "--gain") gain=value; else deadZone=value;
            if (gain<0.1 || gain>5 || deadZone<0 || deadZone>20) return 1;
            continue;
        }
        if (opt == "--yaw-drift") {
            if (++i >= argc) { std::fprintf(stderr, "--yaw-drift needs a value in degrees/minute (-5..5)\n"); return 1; }
            char* end=nullptr;
            const auto value=std::strtod(argv[i], &end);
            if (end==argv[i] || *end || !std::isfinite(value) || value < -5.0 || value > 5.0) {
                std::fprintf(stderr, "--yaw-drift must be a number of degrees/minute in -5..5\n");
                return 1;
            }
            config.yawDriftDegreesPerMinute = value;
            continue;
        }
        if (opt == "--port" && i + 1 < argc) {
            const long v = std::strtol(argv[++i], nullptr, 10);
            if (v < 1 || v > 65534) { std::fprintf(stderr, "--port must be 1..65534 (JSON uses port+1)\n"); return 1; }
            port = static_cast<std::uint16_t>(v);
        } else if (opt == "--seconds" && i + 1 < argc) {
            seconds = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (opt == "--smoothing" && i + 1 < argc) {
            config.smoothing = std::clamp(std::strtod(argv[++i], nullptr), 0.01, 1.0);
        } else if (opt == "--invert" && i + 1 < argc) {
            const std::string axes = argv[++i];
            config.axes.sign = {1.0, 1.0, 1.0};
            for (const char a : axes) { if (a == 'x' || a == 'X') config.axes.sign[0] = -1; if (a == 'y' || a == 'Y') config.axes.sign[1] = -1; if (a == 'z' || a == 'Z') config.axes.sign[2] = -1; }
        } else if (opt == "--axis-map" && i + 1 < argc) {
            const std::string map = argv[++i];
            if (map.size() == 3) for (unsigned o = 0; o < 3; ++o) { const char c = static_cast<char>(std::tolower(map[o])); config.axes.source[o] = c == 'x' ? 0 : c == 'y' ? 1 : 2; }
        } else if (opt == "--osc-port" && i + 1 < argc) {
            const long v = std::strtol(argv[++i], nullptr, 10);
            if (v < 1 || v > 65535) { std::fprintf(stderr, "--osc-port must be 1..65535\n"); return 1; }
            oscPort = static_cast<std::uint16_t>(v);
        } else if (opt == "--no-opentrack") {
            openTrackEnabled = false;
        } else if (opt == "--no-json") {
            jsonEnabled = false;
        } else if (opt == "--level") {
            // Accepted for PR #22 compatibility. The shared filter now always
            // reports the pose relative to the recentered reference frame.
        } else {
            std::fprintf(stderr, "Unknown or incomplete bridge option '%s'.\n", argv[i]);
            return 1;
        }
    }
    if (oscPort != 0 && (oscPort == port || oscPort == port + 1)) {
        std::fprintf(stderr, "--osc-port %u collides with the OpenTrack/JSON ports %u/%u\n", oscPort, port, port + 1);
        return 1;
    }


    sony::UdpOutput udp;
    if (!udp.open("127.0.0.1", port)) { std::fprintf(stderr, "Could not open UDP output\n"); return 4; }
    udp.setResponse(gain, deadZone);
    udp.setOutputs(openTrackEnabled, jsonEnabled);
    if (oscPort != 0 && !udp.setOscPort(oscPort)) { std::fprintf(stderr, "Could not configure OSC port %u\n", oscPort); return 4; }
    std::printf("Streaming head-tracking data:\n");
    if (openTrackEnabled) std::printf("  OpenTrack doubles -> UDP 127.0.0.1:%u\n", port);
    if (jsonEnabled) std::printf("  JSON telemetry    -> UDP 127.0.0.1:%u\n", port + 1);
    if (config.yawDriftDegreesPerMinute != 0.0)
        std::printf("  Manual yaw drift correction: %+.3f deg/min observed drift\n", config.yawDriftDegreesPerMinute);
    if (oscPort != 0) std::printf("  OSC /ypr          -> UDP 127.0.0.1:%u\n", oscPort);
    std::printf("(loopback only)\n");

    const auto devices = hid.enumerate();
    const auto* tracker = findTracker(devices);
    if (!tracker) { std::fprintf(stderr, "No Android Head Tracker was found on any connected headset.\n"); return 3; }

    sony::OrientationFilter filter(config);
    std::mutex filterMutex;               // guards filter between the reader thread and control
    sony::FilterConfig live = config;     // mutable copy updated by live control messages
    std::atomic_bool paused{false};       // keep reading the sensor, stop sending
    const auto& label = tracker->product;
    if (!privateOutput) udp.setDeviceLabel(label);
    if (!label.empty()) std::printf("Tracking headset: %s\n", narrow(label).c_str());

    auto output = [&](sony::MotionSample s) {
        sony::MotionSample out;
        {
            std::scoped_lock lock(filterMutex);
            out = filter.process(std::move(s));
            const double base[3] = {out.euler.yaw, out.euler.pitch, out.euler.roll};
            out.euler.yaw = outputSign[0] * base[outputSource[0] % 3];
            out.euler.pitch = outputSign[1] * base[outputSource[1] % 3];
            out.euler.roll = outputSign[2] * base[outputSource[2] % 3];
        }
        const bool isPaused = paused.load();
        if (!isPaused) udp.send(out);
        std::printf("\rYPR %7.2f %7.2f %7.2f  %5.1f pps %s  ", out.euler.yaw, out.euler.pitch, out.euler.roll,
                    out.packetsPerSecond, isPaused ? "PAUSED" : "      ");
        std::fflush(stdout);
    };
    if (!hid.connect(*tracker, {}, output)) { std::fprintf(stderr, "Failed to connect to the head tracker.\n"); return 3; }

    // Live control socket (127.0.0.1:port+3): the GUI sends axis/smoothing updates
    // and recenter here so settings apply WITHOUT restarting the stream. Purely
    // additive; if the bind fails we just run without live control.
    int ctrl = port<=65532 && oscPort!=port+3 ? ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) : -1;
    if (ctrl >= 0) {
        sockaddr_in ca{};
        ca.sin_family = AF_INET;
        ca.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ca.sin_port = htons(static_cast<std::uint16_t>(port + 3));
        if (::bind(ctrl, reinterpret_cast<sockaddr*>(&ca), sizeof(ca)) < 0) { ::close(ctrl); ctrl = -1; }
        else { const int fl = ::fcntl(ctrl, F_GETFL, 0); ::fcntl(ctrl, F_SETFL, fl | O_NONBLOCK); }
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!stopRequested && (!seconds || std::chrono::steady_clock::now() < deadline)) {
        if (!hid.connected()) { std::fprintf(stderr, "\nDisconnected.\n"); break; }
        if (ctrl >= 0) {
            char buf[128];
            ssize_t n;
            while ((n = ::recv(ctrl, buf, sizeof(buf) - 1, 0)) > 0) {
                buf[n] = '\0';
                if (std::strncmp(buf, "RECENTER", 8) == 0) {
                    std::scoped_lock lock(filterMutex);
                    filter.recenter();
                } else if (std::strncmp(buf, "PAUSE", 5) == 0) {
                    paused = true;
                } else if (std::strncmp(buf, "RESUME", 6) == 0) {
                    paused = false;
                } else if (std::strncmp(buf, "TOGGLE", 6) == 0) {
                    paused = !paused.load();
                } else if (std::strncmp(buf, "OUT", 3) == 0) {
                    unsigned s0, s1, s2;
                    double g0, g1, g2, sm;
                    if (std::sscanf(buf + 3, "%u %u %u %lf %lf %lf %lf", &s0, &s1, &s2, &g0, &g1, &g2, &sm) == 7) {
                        const auto unitSign = [](double v) { return v < 0.0 ? -1.0 : 1.0; };
                        std::scoped_lock lock(filterMutex);
                        outputSource = {s0 % 3, s1 % 3, s2 % 3};
                        outputSign = {unitSign(g0), unitSign(g1), unitSign(g2)};
                        live.smoothing = std::clamp(sm, 0.01, 1.0);
                        filter.setConfig(live);
                    }
                } else if (std::strncmp(buf, "DRIFT", 5) == 0) {
                    // Manual yaw drift correction (deg/min of observed drift). The GUI
                    // only sends this on an explicit Apply/Reset, or to zero it while
                    // measuring. Out-of-range or malformed values are ignored.
                    char* end = nullptr;
                    const double v = std::strtod(buf + 5, &end);
                    if (end != buf + 5 && std::isfinite(v) && v >= -5.0 && v <= 5.0) {
                        std::scoped_lock lock(filterMutex);
                        live.yawDriftDegreesPerMinute = v;
                        filter.setConfig(live);
                    }
                }
                // LEVEL (PR #22) is accepted and ignored: relative pose is now the default.
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (ctrl >= 0) ::close(ctrl);
    hid.disconnect();
    std::printf("\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const std::string command = argc > 1 ? argv[1] : "help";

    if (command == "version" || command == "--version" || command == "-v") { std::printf("sony-head-tracker %s\n", narrow(sony::kVersion).c_str()); return 0; }
    if (command == "help" || command == "--help" || command == "-h") { printUsage(); return 0; }

    sony::Logger::instance().setSink([](sony::LogLevel, const std::wstring& line) { std::fprintf(stderr, "%s\n", sony::wideToUtf8(line).c_str()); });

    sony::HidBackend hid;
    if (command == "probe") return runProbe(hid);
    if (command == "dump") {
        unsigned seconds = 0;
        for (int i = 2; i + 1 < argc; ++i) if (std::string_view(argv[i]) == "--seconds") seconds = static_cast<unsigned>(std::strtoul(argv[i + 1], nullptr, 10));
        return runDump(hid, seconds);
    }
    if (command == "bridge") return runBridge(hid, argc, argv);

    std::fprintf(stderr, "Unknown command '%s'.\n\n", command.c_str());
    printUsage();
    return 1;
}
