// headphones_protocol.cpp
// Portable framing, command builders and reply/notification parsing for the
// Sony headphone control channel. Original implementation; protocol facts and
// their provenance are listed in docs/HEADPHONE-CONTROLS.md.
#include "sony_head_tracker/headphones_protocol.hpp"

#include <algorithm>
#include <cctype>

namespace sony::headphones {

namespace {

constexpr std::uint8_t kStartMarker = 0x3e;
constexpr std::uint8_t kEndMarker = 0x3c;
constexpr std::uint8_t kEscapeMarker = 0x3d;
constexpr std::uint8_t kEscapeXor = 0x10;   // 0x3c..0x3e <-> 0x2c..0x2e
constexpr std::size_t kAddressLength = 17;

// v1 opcodes
namespace v1 {
constexpr std::uint8_t initReply = 0x01, fwRet = 0x05, batteryRet = 0x11, batteryNtfy = 0x13;
constexpr std::uint8_t codecRet = 0x19, codecNtfy = 0x1b;
constexpr std::uint8_t vptRet = 0x47, vptNtfy = 0x49;
constexpr std::uint8_t eqRet = 0x57, eqNtfy = 0x59;
constexpr std::uint8_t ncRet = 0x67, ncNtfy = 0x69;
constexpr std::uint8_t dseeRet = 0xe7, dseeNtfy = 0xe9;
constexpr std::uint8_t sysRet = 0xf7, sysNtfy = 0xf9;
constexpr std::uint8_t subApo = 0x04, subS2c = 0x05;
constexpr std::uint8_t manualPreset = 0xff;
} // namespace v1

// v2 table 1 opcodes
namespace v2 {
constexpr std::uint8_t initReply = 0x01, fwRet = 0x05, codecRet = 0x13, codecNtfy = 0x15;
constexpr std::uint8_t batteryRet = 0x23, batteryNtfy = 0x25;
constexpr std::uint8_t apoRet = 0x27, apoNtfy = 0x29;
constexpr std::uint8_t eqRet = 0x57, eqNtfy = 0x59;
constexpr std::uint8_t ncRet = 0x67, ncNtfy = 0x69;
constexpr std::uint8_t gsCapRet = 0xd1, gsRet = 0xd7, gsNtfy = 0xd9;
constexpr std::uint8_t dseeRet = 0xe7, dseeNtfy = 0xe9;
constexpr std::uint8_t sysRet = 0xf7, sysNtfy = 0xf9;
constexpr std::uint8_t subAdaptive = 0x0a, subS2c = 0x0c;
constexpr std::uint8_t battSingle = 0x00, battDualAlt = 0x01, battDual = 0x09, battCase = 0x0a;
constexpr std::uint8_t eqTenBand = 0x04;
constexpr std::size_t initTable2Index = 7;
} // namespace v2

// v2 table 2 opcodes
namespace t2 {
constexpr std::uint8_t fnRet = 0x07, periRet = 0x37, periNtfy = 0x39, periExtNtfy = 0x3d;
constexpr std::uint8_t typeClassic = 0x00, typeSwitch = 0x01, typeWithCod = 0x02;
} // namespace t2

bool printable(std::uint8_t c) { return c >= 0x20 && c < 0x7f; }

std::string asciiFrom(std::span<const std::uint8_t> bytes) {
    std::string out;
    for (auto c : bytes) {
        if (c == 0) break;
        if (printable(c)) out.push_back(static_cast<char>(c));
    }
    return out;
}

bool isHexDigit(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

bool isAddressAt(std::string_view text, std::size_t i) {
    if (i + kAddressLength > text.size()) return false;
    for (std::size_t k = 0; k < kAddressLength; ++k) {
        const char c = text[i + k];
        if (k % 3 == 2) { if (c != ':' && c != '-') return false; }
        else if (!isHexDigit(c)) return false;
    }
    return true;
}

void setCell(BatteryCell& cell, int level, bool charging, bool zeroMeansAbsent, std::uint64_t now) {
    level = std::clamp(level, 0, 100);
    if (level == 0 && zeroMeansAbsent) {
        cell.status = CellStatus::notReporting;
        cell.charging = false;
    } else {
        cell.status = CellStatus::valid;
        cell.level = level;
        cell.charging = charging;
    }
    cell.updatedMs = now;
}

unsigned applyDual(BatteryState& battery, std::span<const std::uint8_t> p, std::uint64_t now) {
    // <cmd> <sub> <Llvl> <Lchg> <Rlvl> <Rchg> [trailing bytes of unknown meaning]
    if (p.size() < 6) return changeNone;
    battery.dual = true;
    setCell(battery.left, p[2], p[3] == 1, true, now);
    setCell(battery.right, p[4], p[5] == 1, true, now);
    return changeBattery;
}

unsigned applyCase(BatteryState& battery, std::span<const std::uint8_t> p, std::uint64_t now) {
    if (p.size() < 4) return changeNone;
    // The case reports 0 while it is out of contact with the buds.
    if (p[2] == 0) {
        if (battery.caseCell.status == CellStatus::valid || battery.caseCell.status == CellStatus::unknown ||
            battery.caseCell.status == CellStatus::unsupported)
            battery.caseCell.status = CellStatus::notReporting;
        battery.caseCell.updatedMs = now;
    } else {
        setCell(battery.caseCell, p[2], p[3] == 1, false, now);
    }
    return changeBattery;
}

unsigned applyOverall(BatteryState& battery, std::span<const std::uint8_t> p, std::uint64_t now) {
    if (p.size() < 4) return changeNone;
    setCell(battery.overall, p[2], p[3] == 1, false, now);
    return changeBattery;
}

unsigned applyFirmware(DeviceState& s, std::span<const std::uint8_t> p) {
    // 05 02 <length> <ascii...>
    if (p.size() <= 3) return changeNone;
    std::size_t length = p[2];
    std::span<const std::uint8_t> text = p.subspan(3);
    if (length > 0 && length < text.size()) text = text.first(length);
    auto value = asciiFrom(text);
    if (value.empty()) return changeNone;
    s.firmware = value;
    return changeFirmware;
}

unsigned applyCodec(DeviceState& s, std::uint8_t raw) {
    s.codecRaw = raw;
    s.codec = codecFromByte(raw);
    return changeCodec;
}

unsigned applyEqFive(DeviceState& s, std::span<const std::uint8_t> p, bool isV1) {
    // 57 <type> <preset> [06 <bass+10> <b1..b5 +10>]
    if (p.size() < 3) return changeNone;
    EqState eq = s.eq.value_or(EqState{});
    if (eq.layout != EqLayout::fiveBandClearBass) eq = EqState{};
    eq.layout = EqLayout::fiveBandClearBass;
    eq.preset = (isV1 && p[2] == v1::manualPreset) ? kEqPresetManual : p[2];
    if (p.size() >= 10 && p[3] >= 6) {
        eq.clearBass = std::clamp(static_cast<int>(p[4]) - 10, -10, 10);
        eq.bands.assign(5, 0);
        for (int i = 0; i < 5; ++i) eq.bands[static_cast<std::size_t>(i)] = std::clamp(static_cast<int>(p[5 + i]) - 10, -10, 10);
        eq.bandsKnown = true;
    }
    s.eq = eq;
    return changeEq;
}

unsigned applyEqTen(DeviceState& s, std::span<const std::uint8_t> p) {
    // 57 04 <preset> <count> <b1..bN raw 0..12>
    if (p.size() < 4) return changeNone;
    const std::size_t count = p[3];
    if (count == 0 || count > 16 || p.size() < 4 + count) return changeNone;
    EqState eq;
    eq.layout = EqLayout::tenBand;
    eq.preset = p[2];
    for (std::size_t i = 0; i < count; ++i) eq.bands.push_back(std::clamp(static_cast<int>(p[4 + i]), 0, 12));
    eq.bandsKnown = true;
    s.eq = eq;
    return changeEq;
}

unsigned applyNoiseV2(DeviceState& s, std::span<const std::uint8_t> p) {
    // 67 <inquired> 01 <effect on> <0=NC 1=ambient> <voice> <level>
    if (p.size() < 7 || p[2] != 0x01) return changeNone;   // XM6 answers 0x17 with zeros
    NoiseState n = s.noise.value_or(NoiseState{});
    n.v2InquiredType = p[1];
    if (p[3] == 0) n.mode = NoiseMode::off;
    else n.mode = p[4] != 0 ? NoiseMode::ambient : NoiseMode::noiseCancelling;
    n.voiceFocus = p[5] != 0;
    if (p[6] > 0) n.ambientLevel = p[6];
    s.noise = n;
    return changeNoise;
}

unsigned applyNoiseV1(DeviceState& s, std::span<const std::uint8_t> p) {
    // 67 02 <effect> <nc setting type> <nc value> <asm setting type> <asm id> <level>
    if (p.size() < 8 || p[1] != 0x02) return changeNone;
    NoiseState n = s.noise.value_or(NoiseState{});
    const bool enabled = p[2] != 0;
    if (p[3] <= 2) n.v1NcSettingType = p[3];
    if (p[5] <= 1) n.v1AsmSettingType = p[5];
    const int level = p[7];
    const bool ambient = enabled && p[4] == 0 && level > 0;
    n.mode = !enabled ? NoiseMode::off : (ambient ? NoiseMode::ambient : NoiseMode::noiseCancelling);
    if (level > 0) n.ambientLevel = level;
    n.voiceFocus = ambient && p[6] != 0;
    s.noise = n;
    return changeNoise;
}

unsigned applyTable1V1(DeviceState& s, std::span<const std::uint8_t> p, std::uint64_t now) {
    switch (p[0]) {
    case v1::initReply:
        s.initReply.assign(p.begin(), p.end());
        return changeInit;
    case v1::fwRet:
        return p.size() > 1 && p[1] == 0x02 ? applyFirmware(s, p) : changeNone;
    case v1::batteryRet:
    case v1::batteryNtfy:
        if (p.size() < 2) return changeNone;
        if (p[1] == 0x00) return applyOverall(s.battery, p, now);
        if (p[1] == 0x01) return applyDual(s.battery, p, now);
        if (p[1] == 0x02) return applyCase(s.battery, p, now);
        return changeNone;
    case v1::codecRet:
    case v1::codecNtfy:
        return p.size() >= 3 ? applyCodec(s, p[2]) : changeNone;
    case v1::vptRet:
    case v1::vptNtfy:
        if (p.size() < 3) return changeNone;
        if (p[1] == 0x01) { s.legacy.vpt = p[2]; return changeLegacy; }
        if (p[1] == 0x02) { s.legacy.soundPosition = p[2]; return changeLegacy; }
        return changeNone;
    case v1::eqRet:
    case v1::eqNtfy:
        return p.size() > 1 && p[1] == 0x01 ? applyEqFive(s, p, true) : changeNone;
    case v1::ncRet:
    case v1::ncNtfy:
        return applyNoiseV1(s, p);
    case v1::dseeRet:
    case v1::dseeNtfy:
        if (p.size() >= 4 && p[1] == 0x02) { s.dsee = p[3] != 0; return changeDsee; }
        return changeNone;
    case v1::sysRet:
    case v1::sysNtfy:
        if (p.size() >= 5 && p[1] == v1::subApo) {
            s.autoPowerOffRaw = std::make_pair(p[3], p[4]);
            s.autoPowerOff = autoPowerOffIndex(p[3], p[4]);
            return changeAutoPowerOff;
        }
        if (p.size() >= 4 && p[1] == v1::subS2c && p[2] == 0x01) {
            s.speakToChat = p[3] != 0;
            return changeSpeakToChat;
        }
        return changeNone;
    default:
        return changeNone;
    }
}

unsigned applyTable1V2(DeviceState& s, std::span<const std::uint8_t> p, std::uint64_t now) {
    switch (p[0]) {
    case v2::initReply:
        s.initReply.assign(p.begin(), p.end());
        s.multipoint.table2Advertised = p.size() > v2::initTable2Index && p[v2::initTable2Index] == 0x00;
        return changeInit | changeMultipoint;
    case v2::fwRet:
        return applyFirmware(s, p);
    case v2::codecRet:
    case v2::codecNtfy:
        return p.size() >= 3 ? applyCodec(s, p[2]) : changeNone;
    case v2::batteryRet:
    case v2::batteryNtfy:
        if (p.size() < 2) return changeNone;
        if (p[1] == v2::battSingle) return applyOverall(s.battery, p, now);
        if (p[1] == v2::battDual || p[1] == v2::battDualAlt) return applyDual(s.battery, p, now);
        if (p[1] == v2::battCase) return applyCase(s.battery, p, now);
        return changeNone;
    case v2::apoRet:
    case v2::apoNtfy:
        if (p.size() >= 4 && p[1] == 0x05) {
            s.autoPowerOffRaw = std::make_pair(p[2], p[3]);
            s.autoPowerOff = autoPowerOffIndex(p[2], p[3]);
            return changeAutoPowerOff;
        }
        return changeNone;
    case v2::eqRet:
    case v2::eqNtfy:
        if (p.size() < 2) return changeNone;
        if (p[1] == 0x00) return applyEqFive(s, p, false);
        if (p[1] == v2::eqTenBand) return applyEqTen(s, p);
        return changeNone;
    case v2::ncRet:
    case v2::ncNtfy:
        return applyNoiseV2(s, p);
    case v2::gsCapRet:
        // d1 <slot> <type 00=boolean> <format> <name length> <name> ...
        if (p.size() >= 5 && p[2] == 0x00) {
            const std::size_t length = p[4];
            if (5 + length <= p.size()) {
                const std::string name(p.begin() + 5, p.begin() + 5 + static_cast<std::ptrdiff_t>(length));
                if (name == "MULTIPOINT_SETTING") {
                    s.multipoint.settingSlot = p[1];
                    return changeMultipoint;
                }
            }
        }
        return changeNone;
    case v2::gsRet:
    case v2::gsNtfy:
        // d7 <slot> <type 00=boolean> <value 00=on 01=off>
        if (p.size() >= 4 && p[2] == 0x00 && s.multipoint.settingSlot == p[1]) {
            s.multipoint.twoDeviceEnabled = p[3] == 0x00;
            return changeMultipoint;
        }
        return changeNone;
    case v2::dseeRet:
    case v2::dseeNtfy:
        if (p.size() >= 3 && p[1] == 0x01) { s.dsee = p[2] != 0; return changeDsee; }
        return changeNone;
    case v2::sysRet:
    case v2::sysNtfy:
        if (p.size() >= 3 && p[1] == v2::subAdaptive) { s.adaptiveVolume = p[2] == 0; return changeAdaptiveVolume; }
        if (p.size() >= 3 && p[1] == v2::subS2c) { s.speakToChat = p[2] == 0; return changeSpeakToChat; }
        return changeNone;
    default:
        return changeNone;
    }
}

unsigned applyTable2(DeviceState& s, std::span<const std::uint8_t> p) {
    auto& mp = s.multipoint;
    switch (p[0]) {
    case t2::fnRet: {
        // 07 00 <n> (<function> <priority>) x n
        if (p.size() < 3) return changeNone;
        const std::size_t count = p[2];
        mp.functions.clear();
        for (std::size_t i = 0; i < count && 3 + i * 2 < p.size(); ++i) mp.functions.push_back(p[3 + i * 2]);
        mp.functionsRead = true;
        return changeMultipoint;
    }
    case t2::periRet:
    case t2::periNtfy:
        if (p.size() < 3) return changeNone;
        if (p[1] == t2::typeSwitch) {
            // RET 37 01 <1=free 0=fixed>; NTFY 39 01 <value> [<result>]
            if (p[0] == t2::periNtfy && p.size() >= 4 && p[3] != 0) {
                mp.lastSwitchResult = p[3];
                return changeMultipoint;
            }
            mp.pinned = p[2] == 0x00;
            if (p[0] == t2::periNtfy) mp.lastSwitchResult = 0;
            return changeMultipoint;
        }
        if (p[1] == t2::typeClassic || p[1] == t2::typeWithCod) {
            std::vector<Source> list;
            if (parseSources(p, p[1] == t2::typeWithCod, list)) {
                mp.sources = std::move(list);
                return changeMultipoint;
            }
        }
        return changeNone;
    case t2::periExtNtfy:
        // 3d 01 <result> <address>
        if (p.size() >= 3 && p[1] == t2::typeSwitch) {
            mp.lastSwitchResult = p[2];
            return changeMultipoint;
        }
        return changeNone;
    default:
        return changeNone;
    }
}

Request query(DataType type, Bytes payload, std::uint8_t reply, int subtype) {
    return Request{type, std::move(payload), reply, subtype};
}

} // namespace

// ---------------------------------------------------------------- names --
const char* generationName(Generation generation) {
    switch (generation) {
    case Generation::v1: return "v1";
    case Generation::v2: return "v2";
    default: return "unknown";
    }
}

const char* noiseModeName(NoiseMode mode) {
    switch (mode) {
    case NoiseMode::noiseCancelling: return "Noise cancelling";
    case NoiseMode::ambient: return "Ambient sound";
    default: return "Off";
    }
}

std::span<const EqPresetInfo> knownEqPresets() {
    static constexpr EqPresetInfo presets[] = {
        {0x00, "Off"}, {0x10, "Bright"}, {0x11, "Excited"}, {0x12, "Mellow"}, {0x13, "Relaxed"},
        {0x14, "Vocal"}, {0x15, "Treble boost"}, {0x16, "Bass boost"}, {0x17, "Speech"},
        {kEqPresetManual, "Manual"}, {0xa1, "Custom 1"}, {0xa2, "Custom 2"},
    };
    return presets;
}

std::string eqPresetName(std::uint8_t id) {
    for (const auto& p : knownEqPresets()) if (p.id == id) return p.name;
    static const char digits[] = "0123456789abcdef";
    return std::string("Preset 0x") + digits[id >> 4] + digits[id & 15];
}

std::span<const int> eqBandFrequencies(EqLayout layout) {
    static constexpr int five[] = {400, 1000, 2500, 6300, 16000};
    static constexpr int ten[] = {31, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
    if (layout == EqLayout::tenBand) return ten;
    return five;
}
int eqBandMin(EqLayout layout) { return layout == EqLayout::tenBand ? 0 : -10; }
int eqBandMax(EqLayout layout) { return layout == EqLayout::tenBand ? 12 : 10; }
int eqBandNeutral(EqLayout layout) { return layout == EqLayout::tenBand ? 6 : 0; }

const char* codecName(Codec codec) {
    switch (codec) {
    case Codec::sbc: return "SBC";
    case Codec::aac: return "AAC";
    case Codec::ldac: return "LDAC";
    case Codec::aptx: return "aptX";
    case Codec::aptxHd: return "aptX HD";
    case Codec::lc3: return "LC3";
    case Codec::other: return "Other";
    default: return "Unknown";
    }
}

Codec codecFromByte(std::uint8_t value) {
    switch (value) {
    case 0x00: return Codec::unknown;
    case 0x01: return Codec::sbc;
    case 0x02: return Codec::aac;
    case 0x10: return Codec::ldac;
    case 0x20: return Codec::aptx;
    case 0x21: return Codec::aptxHd;
    case 0x30: return Codec::lc3;
    default: return Codec::other;
    }
}

std::span<const AutoPowerOffOption> autoPowerOffOptions() {
    static constexpr AutoPowerOffOption options[] = {
        {0x11, 0x00, "Off"},
        {0x00, 0x00, "After 5 minutes"},
        {0x01, 0x01, "After 30 minutes"},
        {0x02, 0x02, "After 1 hour"},
        {0x03, 0x03, "After 3 hours"},
        {0x10, 0x00, "When taken off"},
    };
    return options;
}

int autoPowerOffIndex(std::uint8_t code0, std::uint8_t code1) {
    const auto options = autoPowerOffOptions();
    for (std::size_t i = 0; i < options.size(); ++i)
        if (options[i].code0 == code0 && options[i].code1 == code1) return static_cast<int>(i);
    return -1;
}

const char* sourceResultText(int result) {
    switch (result) {
    case 0: return "Done";
    case 1: return "The headset refused the change";
    case 2: return "Busy with a call";
    case 3: return "That source has no audio connection";
    case 4: return "Busy with a voice assistant";
    default: return "No confirmation from the headset";
    }
}

std::span<const LegacyOption> legacyVptPresets() {
    static constexpr LegacyOption options[] = {
        {0, "Off"}, {1, "Outdoor stage"}, {2, "Arena"}, {3, "Concert hall"}, {4, "Club"}};
    return options;
}

std::span<const LegacyOption> legacySoundPositions() {
    static constexpr LegacyOption options[] = {
        {0, "Off"}, {1, "Front left"}, {2, "Front right"}, {3, "Front"}, {17, "Rear left"}, {18, "Rear right"}};
    return options;
}

// ---------------------------------------------------------------- framing --
Bytes encodeFrame(std::uint8_t type, std::uint8_t seq, std::span<const std::uint8_t> payload) {
    Bytes body;
    body.reserve(payload.size() + 7);
    body.push_back(type);
    body.push_back(seq);
    const auto size = static_cast<std::uint32_t>(payload.size());
    body.push_back(static_cast<std::uint8_t>(size >> 24));
    body.push_back(static_cast<std::uint8_t>(size >> 16));
    body.push_back(static_cast<std::uint8_t>(size >> 8));
    body.push_back(static_cast<std::uint8_t>(size));
    body.insert(body.end(), payload.begin(), payload.end());
    std::uint8_t sum = 0;
    for (auto b : body) sum = static_cast<std::uint8_t>(sum + b);
    body.push_back(sum);

    Bytes out;
    out.reserve(body.size() * 2 + 2);
    out.push_back(kStartMarker);
    for (auto b : body) {
        if (b == kStartMarker || b == kEndMarker || b == kEscapeMarker) {
            out.push_back(kEscapeMarker);
            out.push_back(static_cast<std::uint8_t>(b ^ kEscapeXor));
        } else {
            out.push_back(b);
        }
    }
    out.push_back(kEndMarker);
    return out;
}

std::optional<Frame> decodeFrameBody(std::span<const std::uint8_t> escaped, std::string* error) {
    auto fail = [&](const char* why) -> std::optional<Frame> { if (error) *error = why; return std::nullopt; };
    Bytes raw;
    raw.reserve(escaped.size());
    for (std::size_t i = 0; i < escaped.size(); ++i) {
        const auto b = escaped[i];
        if (b != kEscapeMarker) { raw.push_back(b); continue; }
        if (i + 1 >= escaped.size()) return fail("dangling escape");
        const auto next = static_cast<std::uint8_t>(escaped[++i] ^ kEscapeXor);
        if (next != kStartMarker && next != kEndMarker && next != kEscapeMarker) return fail("invalid escape");
        raw.push_back(next);
    }
    if (raw.size() < 7) return fail("short frame");
    const std::uint32_t size = (std::uint32_t{raw[2]} << 24) | (std::uint32_t{raw[3]} << 16) |
                               (std::uint32_t{raw[4]} << 8) | std::uint32_t{raw[5]};
    if (size != raw.size() - 7) return fail("length mismatch");
    std::uint8_t sum = 0;
    for (std::size_t i = 0; i + 1 < raw.size(); ++i) sum = static_cast<std::uint8_t>(sum + raw[i]);
    if (sum != raw.back()) return fail("checksum mismatch");
    Frame frame;
    frame.type = raw[0];
    frame.seq = raw[1];
    frame.payload.assign(raw.begin() + 6, raw.end() - 1);
    return frame;
}

std::size_t FrameDecoder::feed(std::span<const std::uint8_t> bytes, std::vector<Frame>& out) {
    std::size_t produced = 0;
    for (auto b : bytes) {
        if (b == kStartMarker) {
            if (inFrame_ && !body_.empty()) ++rejected_;   // truncated frame
            body_.clear();
            inFrame_ = true;
            continue;
        }
        if (!inFrame_) continue;   // garbage between frames
        if (b == kEndMarker) {
            inFrame_ = false;
            if (auto frame = decodeFrameBody(body_)) { out.push_back(std::move(*frame)); ++produced; }
            else ++rejected_;
            body_.clear();
            continue;
        }
        body_.push_back(b);
        if (body_.size() > kMaxFrameBytes * 2) {   // never terminated
            ++rejected_;
            body_.clear();
            inFrame_ = false;
        }
    }
    return produced;
}

void FrameDecoder::reset() {
    body_.clear();
    inFrame_ = false;
}

// ---------------------------------------------------------------- parsing --
bool parseSources(std::span<const std::uint8_t> p, bool withClassOfDevice, std::vector<Source>& out) {
    // 37 <type> <count> { <address 17 ASCII> <slot> [<cod 3 BE>] <name len> <name> } x count <playback slot>
    if (p.size() < 4) return false;
    std::size_t pos = 2;
    const std::size_t count = p[pos++];
    std::vector<Source> list;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t fixed = kAddressLength + 1 + (withClassOfDevice ? 3 : 0) + 1;
        if (pos + fixed > p.size()) return false;
        Source source;
        source.address.assign(p.begin() + static_cast<std::ptrdiff_t>(pos), p.begin() + static_cast<std::ptrdiff_t>(pos + kAddressLength));
        pos += kAddressLength;
        source.slot = p[pos++];
        if (withClassOfDevice) {
            source.classOfDevice = (p[pos] << 16) | (p[pos + 1] << 8) | p[pos + 2];
            pos += 3;
        }
        const std::size_t nameLength = p[pos++];
        if (pos + nameLength > p.size()) return false;
        source.name = asciiFrom(p.subspan(pos, nameLength));
        pos += nameLength;
        list.push_back(std::move(source));
    }
    if (pos + 1 != p.size()) return false;
    const int playbackSlot = p[pos];
    for (auto& source : list) source.playing = source.slot != 0 && source.slot == playbackSlot;
    out = std::move(list);
    return true;
}

unsigned applyPayload(Generation generation, DataType type, std::span<const std::uint8_t> payload,
                      DeviceState& state, std::uint64_t nowMs) {
    if (payload.empty()) return changeNone;
    if (type == DataType::command2) return generation == Generation::v2 ? applyTable2(state, payload) : changeNone;
    if (type != DataType::command) return changeNone;
    if (generation == Generation::v1) return applyTable1V1(state, payload, nowMs);
    if (generation == Generation::v2) return applyTable1V2(state, payload, nowMs);
    return changeNone;
}

bool hasFunction(const MultipointState& mp, std::uint8_t function) {
    return std::find(mp.functions.begin(), mp.functions.end(), function) != mp.functions.end();
}

// --------------------------------------------------------------- commands --
namespace cmd {

Request init(Generation) { return query(DataType::command, {0x00, 0x00}, 0x01, -1); }

Request firmware(Generation) { return query(DataType::command, {0x04, 0x02}, 0x05, 0x02); }

Request codec(Generation g) {
    if (g == Generation::v1) return query(DataType::command, {0x18, 0x00}, v1::codecRet, 0x00);
    return query(DataType::command, {0x12, 0x02}, v2::codecRet, 0x02);
}

std::optional<Request> battery(Generation g, BatteryKind kind) {
    if (g == Generation::v1) {
        // Never use the v2 0x22 opcode here: on v1 it powers the headset off.
        switch (kind) {
        case BatteryKind::overall: return query(DataType::command, {0x10, 0x00}, v1::batteryRet, 0x00);
        case BatteryKind::dual: return query(DataType::command, {0x10, 0x01}, v1::batteryRet, 0x01);
        case BatteryKind::caseCell: return query(DataType::command, {0x10, 0x02}, v1::batteryRet, 0x02);
        default: return std::nullopt;
        }
    }
    std::uint8_t sub = v2::battSingle;
    switch (kind) {
    case BatteryKind::overall: sub = v2::battSingle; break;
    case BatteryKind::dual: sub = v2::battDual; break;
    case BatteryKind::dualAlt: sub = v2::battDualAlt; break;
    case BatteryKind::caseCell: sub = v2::battCase; break;
    }
    return query(DataType::command, {0x22, sub}, v2::batteryRet, sub);
}

Request noise(Generation g, std::uint8_t v2InquiredType) {
    if (g == Generation::v1) return query(DataType::command, {0x66, 0x02}, v1::ncRet, 0x02);
    return query(DataType::command, {0x66, v2InquiredType}, v2::ncRet, v2InquiredType);
}

Bytes setNoise(Generation g, const NoiseState& d, int ambientMax) {
    const int level = std::clamp(d.ambientLevel, 1, std::max(1, ambientMax));
    if (g == Generation::v1) {
        // 68 02 <effect> <nc type> <nc value> <asm type> <asm id> <level>
        const bool on = d.mode != NoiseMode::off;
        const bool nc = d.mode == NoiseMode::noiseCancelling;
        const std::uint8_t effect = on ? 0x11 : 0x00;   // 0x11 = adjustment complete
        const std::uint8_t ncValue = nc ? (d.v1NcSettingType == 2 ? 0x02 : 0x01) : 0x00;
        const std::uint8_t asmId = (d.mode == NoiseMode::ambient && d.voiceFocus) ? 0x01 : 0x00;
        const std::uint8_t asmLevel = d.mode == NoiseMode::ambient ? static_cast<std::uint8_t>(level) : 0x00;
        return {0x68, 0x02, effect, d.v1NcSettingType, ncValue, d.v1AsmSettingType, asmId, asmLevel};
    }
    // 68 17 01 <effect on> <0=NC 1=ambient> <voice> <level 1..>
    const std::uint8_t effect = d.mode == NoiseMode::off ? 0x00 : 0x01;
    const std::uint8_t kind = d.mode == NoiseMode::ambient ? 0x01 : 0x00;
    const std::uint8_t voice = (d.mode == NoiseMode::ambient && d.voiceFocus) ? 0x01 : 0x00;
    return {0x68, 0x17, 0x01, effect, kind, voice, static_cast<std::uint8_t>(level)};
}

Request eq(Generation g, EqLayout layout) {
    if (g == Generation::v1) return query(DataType::command, {0x56, 0x01}, v1::eqRet, 0x01);
    const std::uint8_t sub = layout == EqLayout::tenBand ? v2::eqTenBand : 0x00;
    return query(DataType::command, {0x56, sub}, v2::eqRet, sub);
}

Bytes setEqPreset(Generation g, EqLayout layout, std::uint8_t preset) {
    if (g == Generation::v1) return {0x58, 0x01, preset == kEqPresetManual ? v1::manualPreset : preset, 0x00};
    return {0x58, static_cast<std::uint8_t>(layout == EqLayout::tenBand ? v2::eqTenBand : 0x00), preset, 0x00};
}

Bytes setEqBands(Generation g, EqLayout layout, std::optional<int> clearBass, std::span<const int> bands) {
    if (g == Generation::v2 && layout == EqLayout::tenBand) {
        Bytes out{0x58, v2::eqTenBand, kEqPresetManual, static_cast<std::uint8_t>(bands.size())};
        for (int b : bands) out.push_back(static_cast<std::uint8_t>(std::clamp(b, 0, 12)));
        return out;
    }
    auto enc = [](int v) { return static_cast<std::uint8_t>(std::clamp(v, -10, 10) + 10); };
    Bytes out{0x58, static_cast<std::uint8_t>(g == Generation::v1 ? 0x01 : 0x00),
              g == Generation::v1 ? v1::manualPreset : kEqPresetManual, 0x06, enc(clearBass.value_or(0))};
    for (std::size_t i = 0; i < 5; ++i) out.push_back(enc(i < bands.size() ? bands[i] : 0));
    return out;
}

Request dsee(Generation g) {
    if (g == Generation::v1) return query(DataType::command, {0xe6, 0x02}, v1::dseeRet, 0x02);
    return query(DataType::command, {0xe6, 0x01}, v2::dseeRet, 0x01);
}

Bytes setDsee(Generation g, bool enabled) {
    const std::uint8_t v = enabled ? 0x01 : 0x00;
    if (g == Generation::v1) return {0xe8, 0x02, 0x00, v};
    return {0xe8, 0x01, v};
}

Request autoPowerOff(Generation g) {
    if (g == Generation::v1) return query(DataType::command, {0xf6, v1::subApo}, v1::sysRet, v1::subApo);
    return query(DataType::command, {0x26, 0x05}, v2::apoRet, 0x05);
}

Bytes setAutoPowerOff(Generation g, int optionIndex) {
    const auto options = autoPowerOffOptions();
    const auto& o = options[static_cast<std::size_t>(std::clamp(optionIndex, 0, static_cast<int>(options.size()) - 1))];
    if (g == Generation::v1) return {0xf8, v1::subApo, 0x01, o.code0, o.code1};
    return {0x28, 0x05, o.code0, o.code1};
}

Request speakToChat(Generation g) {
    if (g == Generation::v1) return query(DataType::command, {0xf6, v1::subS2c}, v1::sysRet, v1::subS2c);
    return query(DataType::command, {0xf6, v2::subS2c}, v2::sysRet, v2::subS2c);
}

Bytes setSpeakToChat(Generation g, bool enabled) {
    if (g == Generation::v1) return {0xf8, v1::subS2c, 0x01, static_cast<std::uint8_t>(enabled ? 0x01 : 0x00)};
    return {0xf8, v2::subS2c, static_cast<std::uint8_t>(enabled ? 0x00 : 0x01), 0x01};   // v2 is inverted
}

Request adaptiveVolume() { return query(DataType::command, {0xf6, v2::subAdaptive}, v2::sysRet, v2::subAdaptive); }
Bytes setAdaptiveVolume(bool enabled) { return {0xf8, v2::subAdaptive, static_cast<std::uint8_t>(enabled ? 0x00 : 0x01)}; }

Request legacyVpt() { return query(DataType::command, {0x46, 0x01}, v1::vptRet, 0x01); }
Request legacySoundPosition() { return query(DataType::command, {0x46, 0x02}, v1::vptRet, 0x02); }
Bytes setLegacyVpt(int preset) { return {0x48, 0x01, static_cast<std::uint8_t>(std::clamp(preset, 0, 15))}; }
Bytes setLegacySoundPosition(int position) { return {0x48, 0x02, static_cast<std::uint8_t>(position)}; }

Request supportFunctions() { return query(DataType::command2, {0x06, 0x00}, t2::fnRet, 0x00); }

Request sources(bool withClassOfDevice) {
    const std::uint8_t type = withClassOfDevice ? t2::typeWithCod : t2::typeClassic;
    return query(DataType::command2, {0x36, type}, t2::periRet, type);
}

Request pinState() { return query(DataType::command2, {0x36, t2::typeSwitch}, t2::periRet, t2::typeSwitch); }

Request setPinned(bool pinned) {
    return query(DataType::command2, {0x38, t2::typeSwitch, static_cast<std::uint8_t>(pinned ? 0x00 : 0x01)},
                 t2::periNtfy, t2::typeSwitch);
}

Request switchSource(std::string_view address) {
    Bytes payload{0x3c, t2::typeSwitch};
    payload.insert(payload.end(), address.begin(), address.end());
    return query(DataType::command2, std::move(payload), t2::periExtNtfy, t2::typeSwitch);
}

Request generalSettingCapability(std::uint8_t slot) {
    return query(DataType::command, {0xd0, slot, 0x01}, v2::gsCapRet, slot);
}
Request generalSetting(std::uint8_t slot) { return query(DataType::command, {0xd6, slot}, v2::gsRet, slot); }
Bytes setGeneralSetting(std::uint8_t slot, bool on) {
    return {0xd8, slot, 0x00, static_cast<std::uint8_t>(on ? 0x00 : 0x01)};
}
Bytes commitMultipoint() { return {0x98, 0x00, 0x06, 0x01}; }

} // namespace cmd

// ------------------------------------------------------------- utilities --
std::string hex(std::span<const std::uint8_t> bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 3);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i) out.push_back(' ');
        out.push_back(digits[bytes[i] >> 4]);
        out.push_back(digits[bytes[i] & 15]);
    }
    return out;
}

std::string redactAddresses(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (isAddressAt(text, i)) { out += "XX:XX:XX:XX:XX:XX"; i += kAddressLength; }
        else out.push_back(text[i++]);
    }
    return out;
}

bool sameAddress(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char x = static_cast<char>(std::toupper(static_cast<unsigned char>(a[i])));
        char y = static_cast<char>(std::toupper(static_cast<unsigned char>(b[i])));
        if (x == '-') x = ':';
        if (y == '-') y = ':';
        if (x != y) return false;
    }
    return true;
}

static std::string lower(std::string_view s) {
    std::string out;
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

bool looksLikeEarbuds(std::string_view name) {
    const auto n = lower(name);
    return n.find("wf-") != std::string::npos || n.find("linkbuds") != std::string::npos ||
           n.find("ult fit") != std::string::npos;
}

bool isWh1000Xm6(std::string_view name) {
    const auto n = lower(name);
    return n.find("wh-1000xm6") != std::string::npos || n.find("wh1000xm6") != std::string::npos;
}

} // namespace sony::headphones
