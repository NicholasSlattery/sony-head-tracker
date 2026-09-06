// airpods-probe.cpp
// Experimental, standalone: opens Apple's accessory protocol (AAP) channel on a
// paired pair of AirPods and captures head-tracking packets to a log file.
//
// WHY THIS EXISTS AS A SEPARATE BINARY
// Nobody on this project owns AirPods. This tool is written to be run by a remote
// tester who does, so every step reports what it tried and what it got, and the
// raw bytes are written to a file that can be attached to a GitHub issue. It is
// deliberately not linked into sony-head-tracker: it shares no code with the
// shipped app and cannot affect it. Once we can decode a real capture, the decode
// moves into the app as a second backend beside hidraw.
//
// WHY THIS WORKS ON LINUX AND NOT ON WINDOWS
// AAP rides a raw Bluetooth Classic L2CAP channel on PSM 0x1001. Windows exposes
// no user-mode API for custom L2CAP channels (a kernel-mode profile driver is the
// only route, which this project will not ship), but BlueZ exposes L2CAP as an
// ordinary socket, so an unprivileged process can just connect. See
// README > Compatibility.
//
// PROTOCOL CREDIT
// The packet constants and field offsets below were reverse engineered by the
// LibrePods project (https://github.com/librepods-org/librepods) and pabloaul's
// rtbuddy Wireshark dissector. LibrePods is GPL-3.0 and this file is MIT: no
// LibrePods code is copied here. Only the wire facts (byte sequences, opcode
// numbers, field offsets) are used, and this implementation is our own.
//
// NO NEW BUILD DEPENDENCIES
// The handful of BlueZ socket definitions we need are declared inline rather than
// pulled from libbluetooth-dev, so this builds with nothing but a C++20 compiler,
// matching the rest of the Linux build.
//
//   c++ -std=c++20 -O2 -Wall -Wextra -o airpods-probe tools/airpods-probe.cpp
//   ./airpods-probe --list
//   ./airpods-probe --seconds 30

#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <csignal>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// BlueZ socket definitions.
// Declared here rather than included from <bluetooth/bluetooth.h> so the probe
// needs no libbluetooth-dev. These are stable kernel ABI constants.
// ---------------------------------------------------------------------------
constexpr int kAfBluetooth = 31;   // AF_BLUETOOTH
constexpr int kBtProtoL2cap = 0;   // BTPROTO_L2CAP
constexpr std::uint8_t kAddrTypeBrEdr = 0;  // BDADDR_BREDR
constexpr std::uint16_t kAapPsm = 0x1001;   // Apple accessory protocol

struct BdAddr {
    std::array<std::uint8_t, 6> b{};
};

// The kernel's struct sockaddr_l2. Field order and packing are ABI, do not touch.
struct SockAddrL2 {
    std::uint16_t l2_family;
    std::uint16_t l2_psm;        // little-endian
    BdAddr        l2_bdaddr;
    std::uint16_t l2_cid;
    std::uint8_t  l2_bdaddr_type;
};

// ---------------------------------------------------------------------------
// AAP wire constants.
// Every packet is framed with a 4-byte header, then a 2-byte little-endian
// opcode, then payload.
// ---------------------------------------------------------------------------
constexpr std::uint8_t kHeader[4] = {0x04, 0x00, 0x04, 0x00};
constexpr std::uint8_t kOpcodeHeadTracking = 0x17;

// Sent immediately on connect; the AirPods reply with a packet starting 01 00 04 00.
const std::vector<std::uint8_t> kHandshake = {
    0x00, 0x00, 0x04, 0x00, 0x01, 0x00, 0x02, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// Enables the extended feature set (battery, ear detection, head tracking, ...).
const std::vector<std::uint8_t> kSetSpecificFeatures = {
    0x04, 0x00, 0x04, 0x00, 0x4D, 0x00, 0xD7, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
// Subscribe to all notification classes.
const std::vector<std::uint8_t> kRequestNotifications = {
    0x04, 0x00, 0x04, 0x00, 0x0F, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Starts the head-orientation stream. Two variants are known; different models
// and firmware reportedly accept different ones, so --alt selects the second.
const std::vector<std::uint8_t> kStartHeadTracking = {
    0x04, 0x00, 0x04, 0x00, 0x17, 0x00,
    0x00, 0x00, 0x10, 0x00, 0x10, 0x00, 0x08, 0xA1, 0x02, 0x42,
    0x0B, 0x08, 0x0E, 0x10, 0x02, 0x1A, 0x05, 0x01, 0x40, 0x9C, 0x00, 0x00};
const std::vector<std::uint8_t> kStartHeadTrackingAlt = {
    0x04, 0x00, 0x04, 0x00, 0x17, 0x00,
    0x00, 0x00, 0x10, 0x00, 0x0F, 0x00, 0x08, 0x73, 0x42, 0x0B,
    0x08, 0x10, 0x10, 0x02, 0x1A, 0x05, 0x01, 0x40, 0x9C, 0x00, 0x00};

volatile std::sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

std::string hex(const std::uint8_t* data, std::size_t n) {
    static const char* digits = "0123456789ABCDEF";
    std::string out;
    out.reserve(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        if (i) out.push_back(' ');
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 0x0F]);
    }
    return out;
}

// Parses "AA:BB:CC:DD:EE:FF". The kernel wants the address byte-reversed.
bool parseAddress(std::string_view text, BdAddr& out) {
    unsigned v[6]{};
    if (std::sscanf(std::string(text).c_str(), "%2x:%2x:%2x:%2x:%2x:%2x",
                    &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; ++i) out.b[static_cast<std::size_t>(5 - i)] = static_cast<std::uint8_t>(v[i]);
    return true;
}

struct PairedDevice {
    std::string address;
    std::string name;
};

// Reads paired devices from bluetoothctl. Using the CLI rather than the D-Bus API
// keeps the probe dependency-free, and every tester already has bluetoothctl.
std::vector<PairedDevice> pairedDevices() {
    std::vector<PairedDevice> devices;
    // "devices Paired" is the modern spelling; "paired-devices" is the older one.
    for (const char* cmd : {"bluetoothctl devices Paired 2>/dev/null",
                            "bluetoothctl paired-devices 2>/dev/null"}) {
        FILE* pipe = ::popen(cmd, "r");
        if (!pipe) continue;
        char line[512];
        while (std::fgets(line, sizeof line, pipe)) {
            // Format: "Device AA:BB:CC:DD:EE:FF Name With Spaces"
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            if (s.rfind("Device ", 0) != 0 || s.size() < 7 + 17) continue;
            PairedDevice d;
            d.address = s.substr(7, 17);
            if (s.size() > 7 + 17 + 1) d.name = s.substr(7 + 17 + 1);
            devices.push_back(std::move(d));
        }
        ::pclose(pipe);
        if (!devices.empty()) break;
    }
    return devices;
}

bool looksLikeAirPods(const std::string& name) {
    std::string low;
    low.reserve(name.size());
    for (unsigned char c : name) low.push_back(static_cast<char>(std::tolower(c)));
    return low.find("airpods") != std::string::npos || low.find("beats") != std::string::npos;
}

// ---------------------------------------------------------------------------
// Field decoding.
// The offsets below are LibrePods' empirical finding for AirPods Pro 2. They may
// well be wrong for other models, which is exactly why --scan exists: it prints
// every 16-bit field in the packet so a capture can be re-derived from scratch
// rather than trusted.
// ---------------------------------------------------------------------------
constexpr std::size_t kOffsetOrientation1 = 43;  // int16 LE, purpose unconfirmed
constexpr std::size_t kOffsetOrientation2 = 45;  // int16 LE
constexpr std::size_t kOffsetOrientation3 = 47;  // int16 LE
constexpr std::size_t kOffsetAccelHorizontal = 51;
constexpr std::size_t kOffsetAccelVertical = 53;

std::int16_t readInt16(const std::vector<std::uint8_t>& p, std::size_t at) {
    if (at + 1 >= p.size()) return 0;
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(p[at]) |
                                     (static_cast<std::uint16_t>(p[at + 1]) << 8));
}

bool isHeadTracking(const std::vector<std::uint8_t>& p) {
    return p.size() >= 6 && std::memcmp(p.data(), kHeader, 4) == 0 &&
           p[4] == kOpcodeHeadTracking;
}

// ---------------------------------------------------------------------------
// Offline analysis.
//
// This is the half of the tool that works without hardware. A capture from a
// tester is replayed here and every 16-bit offset is scored by how much it moves
// across the capture: header and padding bytes are constant, and the fields that
// actually carry head orientation are the ones that swing while the tester turns
// their head. That ranking is what lets the orientation format be derived from a
// log rather than trusted from another project's offsets, which matter because
// they were found on one AirPods model and may not hold for others.
// ---------------------------------------------------------------------------

struct FieldStats {
    std::size_t offset{};
    double min{}, max{}, mean{}, stddev{};
    double meanAbsDelta{};   // average change between consecutive samples
    std::size_t samples{};
    [[nodiscard]] double range() const { return max - min; }
    // Ranking score. Raw variance alone is actively misleading here: a 16-bit read
    // straddling two adjacent fields produces garbage that swings the entire int16
    // range, so misaligned offsets outrank the real ones. A genuine sensor field
    // moves smoothly between consecutive samples while a misaligned read jumps
    // wildly, so dividing spread by per-sample jitter separates them cleanly.
    [[nodiscard]] double score() const { return stddev / (1.0 + meanAbsDelta); }
};

// Pulls the hex payload out of the "RX <ms>ms len=<n> AA BB ..." lines the
// capture writes. Anything else in the file is ignored, so comments are free.
std::vector<std::vector<std::uint8_t>> readCapture(const std::string& path, std::string& error) {
    std::vector<std::vector<std::uint8_t>> packets;
    std::ifstream in(path);
    if (!in) { error = "cannot open '" + path + "': " + std::strerror(errno); return packets; }

    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("RX ", 0) != 0) continue;
        const auto hexStart = line.find(' ', line.find("len="));
        if (hexStart == std::string::npos) continue;

        std::vector<std::uint8_t> packet;
        unsigned byte = 0;
        int nibbles = 0;
        for (std::size_t i = hexStart; i < line.size(); ++i) {
            const char c = line[i];
            int v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else { nibbles = 0; byte = 0; continue; }
            byte = (byte << 4) | static_cast<unsigned>(v);
            if (++nibbles == 2) {
                packet.push_back(static_cast<std::uint8_t>(byte));
                nibbles = 0;
                byte = 0;
            }
        }
        if (!packet.empty()) packets.push_back(std::move(packet));
    }
    return packets;
}

int runAnalysis(const std::string& path) {
    std::string error;
    const auto packets = readCapture(path, error);
    if (!error.empty()) { std::fprintf(stderr, "error: %s\n", error.c_str()); return 1; }
    if (packets.empty()) {
        std::fprintf(stderr, "error: no 'RX' packet lines found in %s\n", path.c_str());
        return 1;
    }

    std::vector<std::vector<std::uint8_t>> tracking;
    for (const auto& p : packets) if (isHeadTracking(p)) tracking.push_back(p);

    std::printf("Capture: %s\n%zu packets, %zu head-tracking.\n", path.c_str(), packets.size(), tracking.size());
    if (tracking.empty()) {
        std::printf(
            "\nNo head-tracking (opcode 0x%02X) packets in this capture.\n"
            "Opcodes actually present:\n", kOpcodeHeadTracking);
        std::vector<std::pair<unsigned, std::size_t>> counts;
        for (const auto& p : packets) {
            if (p.size() < 5) continue;
            const unsigned op = p[4];
            auto it = std::find_if(counts.begin(), counts.end(),
                                   [op](const auto& c) { return c.first == op; });
            if (it == counts.end()) counts.emplace_back(op, 1); else ++it->second;
        }
        std::sort(counts.begin(), counts.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });
        for (const auto& [op, n] : counts) std::printf("  opcode 0x%02X  x%zu\n", op, n);
        return 0;
    }

    // Use the most common length; a short runt would otherwise truncate the scan.
    std::vector<std::pair<std::size_t, std::size_t>> lengths;
    for (const auto& p : tracking) {
        auto it = std::find_if(lengths.begin(), lengths.end(),
                               [&](const auto& l) { return l.first == p.size(); });
        if (it == lengths.end()) lengths.emplace_back(p.size(), 1); else ++it->second;
    }
    std::sort(lengths.begin(), lengths.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    const std::size_t modal = lengths.front().first;
    std::printf("Packet length: %zu bytes", modal);
    if (lengths.size() > 1) std::printf(" (%zu other lengths also seen)", lengths.size() - 1);
    std::printf("\n\n");

    std::vector<FieldStats> stats;
    // Step by one byte, not two. A 16-bit field can start at any offset, and the
    // orientation values are known to sit at odd ones (43/45/47 on AirPods Pro 2),
    // so an even-only stride would miss precisely what this scan is looking for.
    for (std::size_t at = 6; at + 1 < modal; ++at) {
        FieldStats f{};
        f.offset = at;
        double sum = 0, sumSq = 0, deltaSum = 0;
        double previous = 0;
        bool first = true;
        for (const auto& p : tracking) {
            if (p.size() != modal) continue;
            const double v = readInt16(p, at);
            if (first) { f.min = f.max = v; first = false; }
            else deltaSum += std::fabs(v - previous);
            previous = v;
            f.min = std::min(f.min, v);
            f.max = std::max(f.max, v);
            sum += v;
            sumSq += v * v;
            ++f.samples;
        }
        if (f.samples > 1) deltaSum /= static_cast<double>(f.samples - 1);
        f.meanAbsDelta = deltaSum;
        if (f.samples == 0) continue;
        const double n = static_cast<double>(f.samples);
        f.mean = sum / n;
        const double variance = std::max(0.0, sumSq / n - f.mean * f.mean);
        f.stddev = std::sqrt(variance);
        stats.push_back(f);
    }

    std::sort(stats.begin(), stats.end(),
              [](const FieldStats& a, const FieldStats& b) { return a.score() > b.score(); });

    std::printf("16-bit little-endian fields at every byte offset, best candidates first.\n"
                "'jitter' is the average change between consecutive samples. A real sensor\n"
                "field has a wide range and LOW jitter; a 16-bit read straddling two fields\n"
                "also has a wide range but huge jitter, so it is ranked down rather than\n"
                "mistaken for a signal.\n\n");
    std::printf("  offset       min       max     range     stddev     jitter    score\n");
    std::printf("  ------  --------  --------  --------  ---------  ---------  -------\n");
    for (const auto& f : stats) {
        const char* note = "";
        if (f.stddev == 0.0) note = "constant";
        else if (f.stddev < 5.0) note = "near-constant";
        else if (f.score() > 5.0 && f.range() > 200.0) note = "<- candidate";
        std::printf("  [%4zu]  %8.0f  %8.0f  %8.0f  %9.1f  %9.1f  %7.1f  %s\n",
                    f.offset, f.min, f.max, f.range(), f.stddev, f.meanAbsDelta, f.score(), note);
    }

    std::printf("\nFor comparison, the offsets LibrePods uses on AirPods Pro 2:\n"
                "  orientation [%zu] [%zu] [%zu], acceleration [%zu] [%zu]\n",
                kOffsetOrientation1, kOffsetOrientation2, kOffsetOrientation3,
                kOffsetAccelHorizontal, kOffsetAccelVertical);
    std::printf("If the strong candidates above are not those offsets, this model\n"
                "lays its packet out differently and the decode has to follow this capture.\n");
    return 0;
}

// ---------------------------------------------------------------------------

class Logfile {
public:
    explicit Logfile(const std::string& path) : out_(path, std::ios::trunc) {}
    [[nodiscard]] bool ok() const { return out_.good(); }
    void line(const std::string& s) {
        if (out_) out_ << s << '\n';
    }
    void flush() { out_.flush(); }

private:
    std::ofstream out_;
};

int fail(const char* what) {
    std::fprintf(stderr, "error: %s failed: %s\n", what, std::strerror(errno));
    return 1;
}

void printUsage() {
    std::printf(
        "airpods-probe (experimental) - capture AirPods head-tracking packets\n\n"
        "Opens Apple's accessory protocol on L2CAP PSM 0x1001 and logs what the\n"
        "AirPods send back, so the head-orientation format can be decoded.\n\n"
        "Usage:\n"
        "  airpods-probe --list                 list paired devices and exit\n"
        "  airpods-probe --analyse FILE         score a capture's fields, no hardware needed\n"
        "  airpods-probe [options]\n\n"
        "Options:\n"
        "  --addr AA:BB:CC:DD:EE:FF   target device (default: first paired AirPods)\n"
        "  --seconds N                stop after N seconds (default 30, 0 = until Ctrl+C)\n"
        "  --out PATH                 capture log (default airpods-capture.log)\n"
        "  --alt                      use the alternate start-head-tracking packet\n"
        "  --scan                     print every 16-bit field, not just the known ones\n"
        "  --no-start                 connect and listen without starting head tracking\n"
        "  --analyse FILE             replay a capture and rank its 16-bit fields by how\n"
        "                             much they move, to locate the orientation values\n"
        "  --help\n\n"
        "The AirPods must be connected (playing audio is the surest way) before\n"
        "running this. Attach the capture log to the GitHub issue.\n");
}

} // namespace

int main(int argc, char** argv) {
    // Line-buffer stdout so progress and error text stay in order. Without this,
    // stdout is block-buffered into a pipe while stderr is not, and a tester
    // piping the output to a file sees the failure printed before the step that
    // failed, which makes a remote diagnosis much harder than it needs to be.
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    std::string address;
    std::string outPath = "airpods-capture.log";
    int seconds = 30;
    std::string analysePath;
    bool useAlt = false, scanAll = false, noStart = false, listOnly = false;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) { std::fprintf(stderr, "error: %s needs a value\n", name); std::exit(2); }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") { printUsage(); return 0; }
        else if (a == "--list") listOnly = true;
        else if (a == "--analyse" || a == "--analyze") analysePath = next("--analyse");
        else if (a == "--addr") address = next("--addr");
        else if (a == "--out") outPath = next("--out");
        else if (a == "--seconds") seconds = std::atoi(next("--seconds"));
        else if (a == "--alt") useAlt = true;
        else if (a == "--scan") scanAll = true;
        else if (a == "--no-start") noStart = true;
        else { std::fprintf(stderr, "error: unknown option %s\n", argv[i]); printUsage(); return 2; }
    }

    // Analysis is pure offline replay: no Bluetooth, no device, no permissions.
    if (!analysePath.empty()) return runAnalysis(analysePath);

    const auto devices = pairedDevices();
    if (listOnly) {
        if (devices.empty()) {
            std::printf("No paired Bluetooth devices found (is bluetoothctl installed and bluetoothd running?)\n");
            return 1;
        }
        for (const auto& d : devices)
            std::printf("%s  %s%s\n", d.address.c_str(), d.name.c_str(),
                        looksLikeAirPods(d.name) ? "   <- looks like AirPods" : "");
        return 0;
    }

    std::string deviceName;
    if (address.empty()) {
        for (const auto& d : devices) {
            if (looksLikeAirPods(d.name)) { address = d.address; deviceName = d.name; break; }
        }
        if (address.empty()) {
            std::fprintf(stderr,
                "error: no paired AirPods found.\n"
                "Pair and connect them first, then retry, or name the device explicitly:\n"
                "  airpods-probe --list\n"
                "  airpods-probe --addr AA:BB:CC:DD:EE:FF\n");
            return 1;
        }
    } else {
        for (const auto& d : devices)
            if (d.address == address) { deviceName = d.name; break; }
    }

    BdAddr target;
    if (!parseAddress(address, target)) {
        std::fprintf(stderr, "error: '%s' is not a Bluetooth address (want AA:BB:CC:DD:EE:FF)\n", address.c_str());
        return 2;
    }

    Logfile log(outPath);
    if (!log.ok()) {
        std::fprintf(stderr, "error: cannot write capture log '%s': %s\n", outPath.c_str(), std::strerror(errno));
        return 1;
    }

    std::printf("Target: %s%s%s\n", address.c_str(),
                deviceName.empty() ? "" : "  ", deviceName.c_str());
    std::printf("Capture log: %s\n\n", outPath.c_str());
    log.line("# airpods-probe capture");
    log.line("# device: " + address + " " + deviceName);
    log.line("# start packet: " + std::string(useAlt ? "alternate" : "primary"));

    const int fd = ::socket(kAfBluetooth, SOCK_SEQPACKET, kBtProtoL2cap);
    if (fd < 0) {
        if (errno == EAFNOSUPPORT || errno == EPROTONOSUPPORT) {
            std::fprintf(stderr,
                "error: this kernel has no Bluetooth L2CAP support (AF_BLUETOOTH unavailable).\n"
                "Load the bluetooth module or use a kernel with CONFIG_BT enabled.\n");
            return 1;
        }
        return fail("socket");
    }

    SockAddrL2 addr{};
    addr.l2_family = static_cast<std::uint16_t>(kAfBluetooth);
    addr.l2_psm = kAapPsm;              // little-endian host == wire order here
    addr.l2_bdaddr = target;
    addr.l2_bdaddr_type = kAddrTypeBrEdr;

    std::printf("Connecting to L2CAP PSM 0x%04X ...\n", kAapPsm);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0) {
        const int e = errno;
        std::fprintf(stderr, "error: connect failed: %s\n", std::strerror(e));
        switch (e) {
        case ECONNREFUSED:
            std::fprintf(stderr,
                "The device refused the channel. Either it does not speak Apple's accessory\n"
                "protocol at all (any non-Apple headset answers exactly like this), or the\n"
                "AirPods are not currently listening. If these really are AirPods: play audio\n"
                "through them, then retry immediately.\n");
            break;
        case EHOSTDOWN: case ENETDOWN: case EHOSTUNREACH:
            std::fprintf(stderr, "The AirPods are not connected. Connect them in your Bluetooth settings first.\n");
            break;
        case EACCES: case EPERM:
            std::fprintf(stderr, "Permission denied opening the L2CAP channel. Try again with sudo and report that this was needed.\n");
            break;
        case EINVAL:
            std::fprintf(stderr, "The kernel rejected the address. Check --addr, or report this output.\n");
            break;
        default:
            break;
        }
        ::close(fd);
        return 1;
    }
    std::printf("Connected.\n");
    log.line("# connected");

    auto send = [&](const std::vector<std::uint8_t>& packet, const char* what) -> bool {
        const ssize_t n = ::send(fd, packet.data(), packet.size(), 0);
        if (n < 0) {
            std::fprintf(stderr, "error: sending %s failed: %s\n", what, std::strerror(errno));
            return false;
        }
        std::printf("  -> %-22s %s\n", what, hex(packet.data(), packet.size()).c_str());
        log.line(std::string("TX ") + what + " " + hex(packet.data(), packet.size()));
        return true;
    };

    if (!send(kHandshake, "handshake")) { ::close(fd); return 1; }
    if (!send(kSetSpecificFeatures, "set-specific-features")) { ::close(fd); return 1; }
    if (!send(kRequestNotifications, "request-notifications")) { ::close(fd); return 1; }
    if (!noStart) {
        if (!send(useAlt ? kStartHeadTrackingAlt : kStartHeadTracking, "start-head-tracking")) { ::close(fd); return 1; }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    std::printf("\nListening%s. Move your head around; roll it side to side too.\n",
                seconds > 0 ? (" for " + std::to_string(seconds) + "s").c_str() : " until Ctrl+C");
    std::printf("Press Ctrl+C to stop early.\n\n");

    const auto started = std::chrono::steady_clock::now();
    std::vector<std::uint8_t> buffer(1024);
    std::size_t total = 0, headTracking = 0;

    while (!g_stop) {
        if (seconds > 0) {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            if (elapsed >= std::chrono::seconds(seconds)) break;
        }
        pollfd pfd{fd, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, 500);
        if (ready < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return fail("poll");
        }
        if (ready == 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP)) {
            std::fprintf(stderr, "\nThe AirPods closed the connection.\n");
            log.line("# disconnected by peer");
            break;
        }

        const ssize_t n = ::recv(fd, buffer.data(), buffer.size(), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return fail("recv");
        }
        if (n == 0) { std::fprintf(stderr, "\nConnection closed.\n"); break; }

        std::vector<std::uint8_t> packet(buffer.begin(), buffer.begin() + n);
        ++total;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started).count();

        log.line("RX " + std::to_string(ms) + "ms len=" + std::to_string(packet.size()) +
                 " " + hex(packet.data(), packet.size()));

        if (isHeadTracking(packet)) {
            ++headTracking;
            // Print sparsely: the stream runs at tens of packets a second and the
            // tester needs a readable terminal, while the log keeps everything.
            if (headTracking % 10 == 1) {
                std::printf("head-tracking #%zu len=%zu  o1=%6d o2=%6d o3=%6d  accelH=%6d accelV=%6d\n",
                            headTracking, packet.size(),
                            readInt16(packet, kOffsetOrientation1),
                            readInt16(packet, kOffsetOrientation2),
                            readInt16(packet, kOffsetOrientation3),
                            readInt16(packet, kOffsetAccelHorizontal),
                            readInt16(packet, kOffsetAccelVertical));
                if (scanAll) {
                    std::string fields;
                    for (std::size_t at = 6; at + 1 < packet.size(); ++at)  // any offset, see runAnalysis
                        fields += " [" + std::to_string(at) + "]=" + std::to_string(readInt16(packet, at));
                    std::printf("   fields:%s\n", fields.c_str());
                }
            }
        } else if (total <= 20 || (packet.size() >= 5 && packet[4] != kOpcodeHeadTracking)) {
            const unsigned opcode = packet.size() >= 5 ? packet[4] : 0;
            std::printf("packet len=%zu opcode=0x%02X  %s\n", packet.size(), opcode,
                        hex(packet.data(), std::min<std::size_t>(packet.size(), 32)).c_str());
        }
    }

    log.line("# packets=" + std::to_string(total) + " headTracking=" + std::to_string(headTracking));
    log.flush();
    ::close(fd);

    std::printf("\nDone. %zu packets, %zu head-tracking.\n", total, headTracking);
    if (headTracking == 0) {
        std::printf(
            "\nNo head-tracking packets arrived. That is useful information, not a crash.\n"
            "Worth trying, in order:\n"
            "  1. airpods-probe --alt          (the other known start packet)\n"
            "  2. Make sure spatial audio / head tracking is enabled for these AirPods\n"
            "     (it may need to be switched on once from an Apple device).\n"
            "  3. Play audio through them while the probe runs.\n"
            "Please attach %s either way: the packets they DID send tell us a lot.\n",
            outPath.c_str());
    } else {
        std::printf("\nPlease attach %s to the GitHub issue.\n", outPath.c_str());
    }
    return 0;
}
