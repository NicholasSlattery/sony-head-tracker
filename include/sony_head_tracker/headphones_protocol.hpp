// headphones_protocol.hpp
// Portable Sony headphone control protocol: RFCOMM framing, command builders
// for both control generations (v1 = WH-1000XM4 and earlier, v2 = XM5 and
// newer) and a pure parser that folds replies and unsolicited notifications
// into one DeviceState. No platform, threading or I/O lives here, so every
// byte layout can be unit tested on any OS.
//
// Protocol facts (frame format, opcodes and byte layouts) are documented in
// docs/HEADPHONE-CONTROLS.md together with their provenance. See
// THIRD_PARTY_NOTICES.txt.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sony::headphones {

using Bytes = std::vector<std::uint8_t>;

enum class Generation : std::uint8_t { unknown, v1, v2 };
const char* generationName(Generation generation);

// RFCOMM service class UUIDs advertised in SDP, as big-endian bytes.
inline constexpr std::array<std::uint8_t, 16> kServiceUuidV1{
    0x96, 0xcc, 0x20, 0x3e, 0x50, 0x68, 0x46, 0xad, 0xb3, 0x2d, 0xe3, 0x16, 0xf5, 0xe0, 0x69, 0xba};
inline constexpr std::array<std::uint8_t, 16> kServiceUuidV2{
    0x95, 0x6c, 0x7b, 0x26, 0xd4, 0x9a, 0x4b, 0xa8, 0xb0, 0x3f, 0xb1, 0x7d, 0x39, 0x3c, 0xb6, 0xe2};

// ---------------------------------------------------------------- framing --
// Wire frame: 0x3e ESC(type seq len32be payload checksum) 0x3c, where ESC
// replaces 0x3c/0x3d/0x3e with 0x3d followed by 0x2c/0x2d/0x2e and the
// checksum is the 8-bit sum of every unescaped byte before it.
enum class DataType : std::uint8_t {
    data = 0x00,
    ack = 0x01,
    command = 0x0c,   // command table 1
    command2 = 0x0e,  // command table 2 (v2 multipoint / source management)
};

struct Frame {
    std::uint8_t type{};
    std::uint8_t seq{};
    Bytes payload;
};

inline constexpr std::size_t kMaxFrameBytes = 2048;

Bytes encodeFrame(std::uint8_t type, std::uint8_t seq, std::span<const std::uint8_t> payload);
inline Bytes encodeFrame(DataType type, std::uint8_t seq, std::span<const std::uint8_t> payload) {
    return encodeFrame(static_cast<std::uint8_t>(type), seq, payload);
}
// Decodes the bytes between the start and end markers. Returns nullopt for a
// bad escape, short frame, length mismatch or checksum failure.
std::optional<Frame> decodeFrameBody(std::span<const std::uint8_t> escapedBody, std::string* error = nullptr);

// Incremental stream decoder: tolerates fragmented reads, several frames per
// read, leading garbage and truncated frames (it resyncs on the next start
// marker, which can never appear inside a frame because it is escaped).
class FrameDecoder {
public:
    std::size_t feed(std::span<const std::uint8_t> bytes, std::vector<Frame>& out);
    std::size_t rejectedFrames() const { return rejected_; }
    void reset();

private:
    Bytes body_;
    bool inFrame_{};
    std::size_t rejected_{};
};

// ------------------------------------------------------------------ state --
enum class CellStatus : std::uint8_t {
    unsupported,   // the headset never answered this battery layout
    unknown,       // supported but not read yet
    notReporting,  // e.g. earbud docked or switched off, case lid closed
    valid,
};

struct BatteryCell {
    CellStatus status{CellStatus::unsupported};
    int level{};             // 0..100, meaningful only when status == valid
    bool charging{};
    std::uint64_t updatedMs{};
};

struct BatteryState {
    bool dual{};             // earbuds: left/right (+case) instead of overall
    BatteryCell overall;
    BatteryCell left;
    BatteryCell right;
    BatteryCell caseCell;
};

enum class NoiseMode : std::uint8_t { off, noiseCancelling, ambient };
const char* noiseModeName(NoiseMode mode);

struct NoiseState {
    NoiseMode mode{NoiseMode::off};
    int ambientLevel{1};
    bool voiceFocus{};
    // v1 echoes these setting types back in writes.
    std::uint8_t v1NcSettingType{2};
    std::uint8_t v1AsmSettingType{1};
    // v2 inquired type the headset answered (0x17, or 0x19 on WH-1000XM6).
    std::uint8_t v2InquiredType{0x17};
};

enum class EqLayout : std::uint8_t { fiveBandClearBass, tenBand };

struct EqState {
    std::uint8_t preset{};
    EqLayout layout{EqLayout::fiveBandClearBass};
    std::vector<int> bands;        // five-band: -10..10, ten-band: raw 0..12
    std::optional<int> clearBass;  // -10..10, five-band layout only
    bool bandsKnown{};             // false when the reply carried only the preset
};

inline constexpr std::uint8_t kEqPresetManual = 0xa0;
struct EqPresetInfo { std::uint8_t id; const char* name; };
std::span<const EqPresetInfo> knownEqPresets();
std::string eqPresetName(std::uint8_t id);
std::span<const int> eqBandFrequencies(EqLayout layout);
int eqBandMin(EqLayout layout);
int eqBandMax(EqLayout layout);
int eqBandNeutral(EqLayout layout);

enum class Codec : std::uint8_t { unknown, sbc, aac, ldac, aptx, aptxHd, lc3, other };
const char* codecName(Codec codec);
Codec codecFromByte(std::uint8_t value);

struct AutoPowerOffOption { std::uint8_t code0; std::uint8_t code1; const char* name; };
std::span<const AutoPowerOffOption> autoPowerOffOptions();
// Index into autoPowerOffOptions(), or -1 for an unlisted device code.
int autoPowerOffIndex(std::uint8_t code0, std::uint8_t code1);

struct Source {
    std::string address;      // "XX:XX:XX:XX:XX:XX" as the headset reports it
    std::string name;
    int slot{};               // 0 = paired only, 1/2 = connected
    int classOfDevice{-1};
    bool playing{};
};

struct MultipointState {
    bool table2Advertised{};
    bool functionsRead{};
    std::vector<std::uint8_t> functions;
    std::optional<std::vector<Source>> sources;
    std::optional<bool> pinned;             // true = playback fixed to one source
    std::optional<int> lastSwitchResult;    // 0 = success, see sourceResultText
    bool settingSlotSearched{};
    int settingSlot{-1};                    // general-settings slot 0xd1..0xd4
    std::optional<bool> twoDeviceEnabled;
};
const char* sourceResultText(int result);

struct LegacyState {
    std::optional<int> vpt;            // 0 = off, 1..4 presets
    std::optional<int> soundPosition;  // 0 = off, see legacySoundPositions()
};
struct LegacyOption { int value; const char* name; };
std::span<const LegacyOption> legacyVptPresets();
std::span<const LegacyOption> legacySoundPositions();

struct DeviceState {
    Generation generation{Generation::unknown};
    Bytes initReply;
    std::optional<std::string> firmware;
    std::optional<Codec> codec;
    std::uint8_t codecRaw{};
    BatteryState battery;
    std::optional<NoiseState> noise;
    std::optional<EqState> eq;
    std::optional<bool> dsee;
    std::optional<int> autoPowerOff;   // index, -1 = unlisted code
    std::optional<std::pair<std::uint8_t, std::uint8_t>> autoPowerOffRaw;
    std::optional<bool> speakToChat;
    std::optional<bool> adaptiveVolume;
    MultipointState multipoint;
    LegacyState legacy;
};

// Bits returned by applyPayload so callers know what to republish.
enum Change : unsigned {
    changeNone = 0,
    changeInit = 1u << 0,
    changeFirmware = 1u << 1,
    changeCodec = 1u << 2,
    changeBattery = 1u << 3,
    changeNoise = 1u << 4,
    changeEq = 1u << 5,
    changeDsee = 1u << 6,
    changeAutoPowerOff = 1u << 7,
    changeSpeakToChat = 1u << 8,
    changeAdaptiveVolume = 1u << 9,
    changeMultipoint = 1u << 10,
    changeLegacy = 1u << 11,
};

// Folds one reply (RET) or notification (NTFY) into state. Replies and
// notifications share layouts, so a headset button press and an explicit
// refresh always land in the same fields. Unknown or malformed payloads are
// ignored and return changeNone.
unsigned applyPayload(Generation generation, DataType type, std::span<const std::uint8_t> payload,
                      DeviceState& state, std::uint64_t nowMs);

// --------------------------------------------------------------- commands --
// Every query names the reply it expects: payload[0] == command and, when
// subtype >= 0, payload[1] == subtype, on the given data type.
struct Request {
    DataType type{DataType::command};
    Bytes payload;
    std::uint8_t replyCommand{};
    int replySubtype{-1};
};

namespace cmd {
enum class BatteryKind : std::uint8_t { overall, dual, dualAlt, caseCell };

Request init(Generation g);
Request firmware(Generation g);
Request codec(Generation g);
std::optional<Request> battery(Generation g, BatteryKind kind);
Request noise(Generation g, std::uint8_t v2InquiredType = 0x17);
Bytes setNoise(Generation g, const NoiseState& desired, int ambientMax);
Request eq(Generation g, EqLayout layout);
Bytes setEqPreset(Generation g, EqLayout layout, std::uint8_t preset);
Bytes setEqBands(Generation g, EqLayout layout, std::optional<int> clearBass, std::span<const int> bands);
Request dsee(Generation g);
Bytes setDsee(Generation g, bool enabled);
Request autoPowerOff(Generation g);
Bytes setAutoPowerOff(Generation g, int optionIndex);
Request speakToChat(Generation g);
Bytes setSpeakToChat(Generation g, bool enabled);
Request adaptiveVolume();   // v2 only
Bytes setAdaptiveVolume(bool enabled);
Request legacyVpt();        // v1 only
Request legacySoundPosition();
Bytes setLegacyVpt(int preset);
Bytes setLegacySoundPosition(int position);
// v2 table 2 (multipoint)
Request supportFunctions();
Request sources(bool withClassOfDevice);
Request pinState();
Request setPinned(bool pinned);              // replies with a notification
Request switchSource(std::string_view address);
// v2 table 1 general settings (two-device switch)
Request generalSettingCapability(std::uint8_t slot);
Request generalSetting(std::uint8_t slot);
Bytes setGeneralSetting(std::uint8_t slot, bool on);
Bytes commitMultipoint();
} // namespace cmd

// v2 table 2 function ids from the support-function list.
inline constexpr std::uint8_t kFnSourcesClassic = 0x30;
inline constexpr std::uint8_t kFnSourceSwitch = 0x31;
inline constexpr std::uint8_t kFnSourcesWithCod = 0x32;
inline constexpr std::uint8_t kFnSourcesWithCodLe = 0x33;
bool hasFunction(const MultipointState& mp, std::uint8_t function);

// Parses a paired-source list (37 <type> <count> ... <playback slot>).
bool parseSources(std::span<const std::uint8_t> payload, bool withClassOfDevice, std::vector<Source>& out);

// Lower-case hex string ("3e 0c 00 ...") for diagnostics.
std::string hex(std::span<const std::uint8_t> bytes);
// Replaces any "XX:XX:XX:XX:XX:XX" Bluetooth address (ASCII or within hex
// dumps of ASCII) with a redacted token so diagnostics are safe to share.
std::string redactAddresses(std::string_view text);
bool sameAddress(std::string_view a, std::string_view b);

// Model hints derived from the Bluetooth name (only used to pick probe order
// and the two known WH-1000XM6 layout differences; every feature is still
// confirmed by a reply).
bool looksLikeEarbuds(std::string_view name);
bool isWh1000Xm6(std::string_view name);

} // namespace sony::headphones
