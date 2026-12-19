// headphones_emulator.cpp
// Simulated Sony headset for tests and previews. It acknowledges every data
// frame, answers the queries a real headset of the configured generation
// answers (and stays silent for unsupported ones), applies writes and echoes
// them as notifications, like the hardware does.
#include "sony_head_tracker/headphones_emulator.hpp"

#include <algorithm>
#include <chrono>

namespace sony::headphones {

class HeadsetEmulator::Link final : public Transport {
public:
    explicit Link(HeadsetEmulator& owner) : owner_(owner) {}
    int send(const std::uint8_t* data, std::size_t size) override { return owner_.linkSend(data, size); }
    int receive(std::uint8_t* data, std::size_t size, int timeoutMs) override { return owner_.linkReceive(data, size, timeoutMs); }
    void close() override { owner_.linkClose(); }

private:
    HeadsetEmulator& owner_;
};

HeadsetEmulator::HeadsetEmulator(EmulatorConfig config) : config_(std::move(config)) {
    if (config_.dualBattery) { state_.left = 70; state_.right = 0; }
}

std::unique_ptr<Transport> HeadsetEmulator::openTransport() {
    std::lock_guard lock(mutex_);
    closed_ = false;
    outbound_.clear();
    decoder_.reset();
    seq_ = 0;
    return std::make_unique<Link>(*this);
}

void HeadsetEmulator::injectNotification(DataType type, Bytes payload) {
    std::lock_guard lock(mutex_);
    replyLocked(type, std::move(payload));
    cv_.notify_all();
}

void HeadsetEmulator::injectRawBytes(Bytes bytes) {
    std::lock_guard lock(mutex_);
    outbound_.insert(outbound_.end(), bytes.begin(), bytes.end());
    cv_.notify_all();
}

void HeadsetEmulator::dropRepliesFor(std::uint8_t command) {
    std::lock_guard lock(mutex_);
    dropped_.insert(command);
}

void HeadsetEmulator::disconnectAfterNextRequest() {
    std::lock_guard lock(mutex_);
    dieAfterRequest_ = true;
}

void HeadsetEmulator::dropLink() { linkClose(); }

std::vector<Bytes> HeadsetEmulator::received() const {
    std::lock_guard lock(mutex_);
    return received_;
}

std::size_t HeadsetEmulator::countReceived(std::uint8_t command) const {
    std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(std::count_if(received_.begin(), received_.end(),
                                                  [command](const Bytes& p) { return !p.empty() && p[0] == command; }));
}

std::size_t HeadsetEmulator::acksFromHost() const {
    std::lock_guard lock(mutex_);
    return hostAcks_;
}

HeadsetEmulator::State HeadsetEmulator::state() const {
    std::lock_guard lock(mutex_);
    return state_;
}

int HeadsetEmulator::linkSend(const std::uint8_t* data, std::size_t size) {
    std::lock_guard lock(mutex_);
    if (closed_) return -1;
    std::vector<Frame> frames;
    decoder_.feed(std::span<const std::uint8_t>(data, size), frames);
    for (const auto& f : frames) {
        const auto type = static_cast<DataType>(f.type);
        if (type == DataType::ack) { ++hostAcks_; continue; }
        // ACK first, then any reply.
        const auto ack = encodeFrame(DataType::ack, static_cast<std::uint8_t>(f.seq ^ 1), {});
        outbound_.insert(outbound_.end(), ack.begin(), ack.end());
        received_.push_back(f.payload);
        if (dieAfterRequest_) { dieAfterRequest_ = false; closed_ = true; break; }
        handleLocked(type, f.payload);
    }
    cv_.notify_all();
    return static_cast<int>(size);
}

int HeadsetEmulator::linkReceive(std::uint8_t* data, std::size_t size, int timeoutMs) {
    std::unique_lock lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(std::max(0, timeoutMs)), [this] { return closed_ || !outbound_.empty(); });
    if (closed_) return -1;
    if (outbound_.empty()) return 0;
    std::size_t n = std::min(size, outbound_.size());
    if (config_.fragment > 0) n = std::min(n, config_.fragment);
    for (std::size_t i = 0; i < n; ++i) { data[i] = outbound_.front(); outbound_.pop_front(); }
    return static_cast<int>(n);
}

void HeadsetEmulator::linkClose() {
    std::lock_guard lock(mutex_);
    closed_ = true;
    cv_.notify_all();
}

void HeadsetEmulator::replyLocked(DataType type, Bytes payload) {
    if (config_.garbageBetweenFrames) { outbound_.push_back(0x00); outbound_.push_back(0x55); }
    const auto frame = encodeFrame(type, seq_, payload);
    seq_ ^= 1;
    outbound_.insert(outbound_.end(), frame.begin(), frame.end());
}

void HeadsetEmulator::handleLocked(DataType type, const Bytes& p) {
    if (p.empty() || dropped_.count(p[0])) return;
    std::vector<Bytes> replies;
    if (type == DataType::command2) {
        if (config_.generation == Generation::v2 && config_.table2) replies = answerTable2Locked(p);
        for (auto& r : replies) replyLocked(DataType::command2, std::move(r));
        return;
    }
    replies = config_.generation == Generation::v1 ? answerV1Locked(p) : answerV2Locked(p);
    for (auto& r : replies) replyLocked(DataType::command, std::move(r));
}

namespace {
Bytes withAscii(Bytes head, const std::string& s) {
    head.insert(head.end(), s.begin(), s.end());
    return head;
}
template <class T> std::uint8_t u8(T v) { return static_cast<std::uint8_t>(v); }
} // namespace

std::vector<Bytes> HeadsetEmulator::answerV1Locked(const Bytes& p) {
    auto& s = state_;
    const auto c = config_;
    auto ncReply = [&](std::uint8_t cmd) {
        // 67 02 <effect> <nc type> <nc value> <asm type> <voice> <level>; NC is "level 0"
        const bool on = s.ncOn || s.ambient;
        return Bytes{cmd, 0x02, u8(on ? 0x01 : 0x00), 0x02, u8(s.ncOn && !s.ambient ? 0x02 : 0x00), 0x01,
                     u8(s.ambient && s.voice), u8(s.ambient ? s.level : 0)};
    };
    auto eqReply = [&](std::uint8_t cmd) {
        Bytes r{cmd, 0x01, u8(s.preset == kEqPresetManual ? 0xff : s.preset), 0x06, u8(s.clearBass + 10)};
        for (int b : s.bands) r.push_back(u8(b + 10));
        return r;
    };
    switch (p[0]) {
    case 0x00: return {{0x01, 0x00, 0x00}};
    case 0x04: return {withAscii({0x05, 0x02, u8(c.firmware.size())}, c.firmware)};
    case 0x10:
        if (p.size() >= 2 && p[1] == 0x00) return {{0x11, 0x00, u8(s.battery), u8(s.charging)}};
        return {};
    case 0x18: return {{0x19, 0x00, s.codec}};
    case 0x46:
        if (!c.hasLegacy || p.size() < 2) return {};
        return {{0x47, p[1], u8(p[1] == 0x01 ? s.vpt : s.soundPosition)}};
    case 0x48:
        if (!c.hasLegacy || p.size() < 3) return {};
        if (p[1] == 0x01) { s.vpt = p[2]; if (s.vpt) s.soundPosition = 0; }
        else { s.soundPosition = p[2]; if (s.soundPosition) s.vpt = 0; }
        return {};
    case 0x56: return c.hasEq ? std::vector<Bytes>{eqReply(0x57)} : std::vector<Bytes>{};
    case 0x58:
        if (!c.hasEq || p.size() < 4) return {};
        if (p.size() >= 10) { s.preset = kEqPresetManual; s.clearBass = p[4] - 10; for (int i = 0; i < 5; ++i) s.bands[static_cast<std::size_t>(i)] = p[5 + static_cast<std::size_t>(i)] - 10; }
        else if (!c.unsupportedPresets.count(p[2])) s.preset = p[2] == 0xff ? kEqPresetManual : p[2];
        return {eqReply(0x59)};
    case 0x66: return c.hasNoise ? std::vector<Bytes>{ncReply(0x67)} : std::vector<Bytes>{};
    case 0x68:
        if (!c.hasNoise || p.size() < 8) return {};
        s.ncOn = p[2] != 0 && p[4] != 0;
        s.ambient = p[2] != 0 && p[4] == 0 && p[7] > 0;
        if (p[7] > 0) s.level = p[7];
        s.voice = p[6] != 0;
        return {ncReply(0x69)};
    case 0xe6: return c.hasDsee ? std::vector<Bytes>{{0xe7, 0x02, 0x00, u8(s.dsee)}} : std::vector<Bytes>{};
    case 0xe8: if (c.hasDsee && p.size() >= 4) s.dsee = p[3] != 0; return {};
    case 0xf6:
        if (p.size() >= 2 && p[1] == 0x04 && c.hasApo) return {{0xf7, 0x04, 0x01, s.apo0, s.apo1}};
        if (p.size() >= 2 && p[1] == 0x05 && c.hasS2c) return {{0xf7, 0x05, 0x01, u8(s.s2c)}};
        return {};
    case 0xf8:
        if (p.size() >= 5 && p[1] == 0x04 && c.hasApo) { s.apo0 = p[3]; s.apo1 = p[4]; }
        if (p.size() >= 4 && p[1] == 0x05 && c.hasS2c) s.s2c = p[3] != 0;
        return {};
    default: return {};
    }
}

std::vector<Bytes> HeadsetEmulator::answerV2Locked(const Bytes& p) {
    auto& s = state_;
    const auto c = config_;
    auto ncReply = [&](std::uint8_t cmd, std::uint8_t inquired) {
        return Bytes{cmd, inquired, 0x01, u8(s.ncOn || s.ambient), u8(s.ambient), u8(s.voice), u8(s.level)};
    };
    auto eqReply = [&](std::uint8_t cmd) {
        if (c.tenBandEq) {
            Bytes r{cmd, 0x04, s.preset, 0x0a};
            for (int b : s.tenBands) r.push_back(u8(b));
            return r;
        }
        Bytes r{cmd, 0x00, s.preset, 0x06, u8(s.clearBass + 10)};
        for (int b : s.bands) r.push_back(u8(b + 10));
        return r;
    };
    switch (p[0]) {
    case 0x00: return {{0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, u8(c.table2 ? 0x00 : 0x01)}};
    case 0x04: return {withAscii({0x05, 0x02, u8(c.firmware.size())}, c.firmware)};
    case 0x12: return {{0x13, 0x02, s.codec}};
    case 0x22:
        if (p.size() < 2) return {};
        if (!c.dualBattery && p[1] == 0x00) return {{0x23, 0x00, u8(s.battery), u8(s.charging)}};
        if (c.dualBattery && p[1] == 0x09) return {{0x23, 0x09, u8(s.left), 0x00, u8(s.right), 0x00, 0x64, 0x64}};
        if (c.dualBattery && p[1] == 0x0a) return {{0x23, 0x0a, u8(s.caseLevel), u8(s.charging), 0x1e}};
        return {};
    case 0x26: return c.hasApo ? std::vector<Bytes>{{0x27, 0x05, s.apo0, s.apo1}} : std::vector<Bytes>{};
    case 0x28:
        if (!c.hasApo || p.size() < 4) return {};
        s.apo0 = p[2]; s.apo1 = p[3];
        return {{0x29, 0x05, s.apo0, s.apo1}};
    case 0x56:
        if (!c.hasEq || p.size() < 2) return {};
        if ((p[1] == 0x04) != c.tenBandEq) return {};
        return {eqReply(0x57)};
    case 0x58:
        if (!c.hasEq || p.size() < 4) return {};
        if (c.tenBandEq && p[1] == 0x04 && p.size() >= 4 + static_cast<std::size_t>(p[3]) && p[3] > 0) {
            s.preset = p[2];
            s.tenBands.assign(p.begin() + 4, p.begin() + 4 + p[3]);
        } else if (p.size() >= 10) {
            s.preset = kEqPresetManual;
            s.clearBass = p[4] - 10;
            for (int i = 0; i < 5; ++i) s.bands[static_cast<std::size_t>(i)] = p[5 + static_cast<std::size_t>(i)] - 10;
        } else if (!c.unsupportedPresets.count(p[2])) {
            s.preset = p[2];
        }
        return {eqReply(0x59)};
    case 0x66:
        if (!c.hasNoise || p.size() < 2) return {};
        if (p[1] != 0x17) return {};
        return {ncReply(0x67, p[1])};
    case 0x68:
        if (!c.hasNoise || p.size() < 7) return {};
        s.ncOn = p[3] != 0 && p[4] == 0;
        s.ambient = p[3] != 0 && p[4] != 0;
        s.voice = p[5] != 0;
        if (p[6] > 0) s.level = p[6];
        return {ncReply(0x69, 0x17)};
    case 0xd0:
        if (!c.table2 || p.size() < 2 || p[1] != 0xd2) return {};
        return {withAscii(withAscii({0xd1, 0xd2, 0x00, 0x00, 18}, "MULTIPOINT_SETTING"), std::string("\x08") + "Connect2")};
    case 0xd6:
        if (!c.table2 || p.size() < 2 || p[1] != 0xd2) return {};
        return {{0xd7, 0xd2, 0x00, u8(s.twoDevice ? 0x00 : 0x01)}};
    case 0xd8:
        if (p.size() >= 4 && p[1] == 0xd2) s.twoDevice = p[3] == 0x00;
        return {};
    case 0x98: return {};
    case 0xe6: return c.hasDsee ? std::vector<Bytes>{{0xe7, 0x01, u8(s.dsee)}} : std::vector<Bytes>{};
    case 0xe8:
        if (!c.hasDsee || p.size() < 3) return {};
        s.dsee = p[2] != 0;
        return {{0xe9, 0x01, u8(s.dsee)}};
    case 0xf6:
        if (p.size() >= 2 && p[1] == 0x0a && c.hasAdaptive) return {{0xf7, 0x0a, u8(s.adaptive ? 0 : 1)}};
        if (p.size() >= 2 && p[1] == 0x0c && c.hasS2c) return {{0xf7, 0x0c, u8(s.s2c ? 0 : 1), 0x01}};
        return {};
    case 0xf8:
        if (p.size() >= 3 && p[1] == 0x0a && c.hasAdaptive) { s.adaptive = p[2] == 0; return {{0xf9, 0x0a, p[2]}}; }
        if (p.size() >= 3 && p[1] == 0x0c && c.hasS2c) { s.s2c = p[2] == 0; return {{0xf9, 0x0c, p[2], 0x01}}; }
        return {};
    default: return {};
    }
}

std::vector<Bytes> HeadsetEmulator::answerTable2Locked(const Bytes& p) {
    auto& s = state_;
    auto list = [&]() {
        Bytes r{0x37, 0x02, u8(s.peers.size())};
        for (const auto& peer : s.peers) {
            r.insert(r.end(), peer.address.begin(), peer.address.end());
            r.push_back(u8(peer.slot));
            r.push_back(u8((peer.cod >> 16) & 0xff));
            r.push_back(u8((peer.cod >> 8) & 0xff));
            r.push_back(u8(peer.cod & 0xff));
            r.push_back(u8(peer.name.size()));
            r.insert(r.end(), peer.name.begin(), peer.name.end());
        }
        r.push_back(u8(s.playingSlot));
        return r;
    };
    switch (p[0]) {
    case 0x06: return {{0x07, 0x00, 0x03, 0x30, 0x00, 0x31, 0x00, 0x32, 0x00}};
    case 0x36:
        if (p.size() < 2) return {};
        if (p[1] == 0x02) return {list()};
        if (p[1] == 0x01) return {{0x37, 0x01, u8(s.pinned ? 0x00 : 0x01)}};
        return {};
    case 0x38:
        if (p.size() < 3 || p[1] != 0x01) return {};
        s.pinned = p[2] == 0x00;
        return {{0x39, 0x01, p[2], 0x00}};
    case 0x3c: {
        if (p.size() < 19) return {};
        const std::string target(p.begin() + 2, p.begin() + 19);
        for (const auto& peer : s.peers) {
            if (peer.slot != 0 && sameAddress(peer.address, target)) {
                s.playingSlot = peer.slot;
                return {withAscii({0x3d, 0x01, 0x00}, target)};
            }
        }
        return {withAscii({0x3d, 0x01, 0x03}, target)};
    }
    default: return {};
    }
}

// ------------------------------------------------------------- platform --
EmulatorPlatform::EmulatorPlatform(std::shared_ptr<HeadsetEmulator> headset, std::string localAddress)
    : headset_(std::move(headset)), localAddress_(std::move(localAddress)) {}

std::vector<PairedHeadset> EmulatorPlatform::pairedHeadsets() {
    PairedHeadset h;
    h.address = headset_->config().address;
    h.name = headset_->config().name;
    h.connected = connectedAtOs;
    h.likelySony = true;
    h.classOfDevice = 0x240404;
    return {h};
}

LocalAdapter EmulatorPlatform::localAdapter() {
    LocalAdapter a;
    a.present = true;
    a.name = "TEST-PC";
    a.address = localAddress_;
    a.manufacturer = "Intel";
    return a;
}

ServiceProbe EmulatorPlatform::probeServices(const std::string&) {
    ServiceProbe p;
    p.queried = true;
    p.v1 = headset_->config().generation == Generation::v1;
    p.v2 = headset_->config().generation == Generation::v2;
    return p;
}

std::unique_ptr<Transport> EmulatorPlatform::open(const std::string& address, Generation generation, const ServiceProbe&,
                                                  std::string& error) {
    ++opens;
    if (!sameAddress(address, headset_->config().address) || generation != headset_->config().generation) {
        error = "no such service";
        return nullptr;
    }
    return headset_->openTransport();
}

std::string EmulatorPlatform::loadSetting(std::string_view key) {
    std::lock_guard lock(settingsMutex_);
    auto it = settings_.find(key);
    return it == settings_.end() ? std::string() : it->second;
}

void EmulatorPlatform::saveSetting(std::string_view key, std::string_view value) {
    std::lock_guard lock(settingsMutex_);
    settings_[std::string(key)] = std::string(value);
}

std::uint64_t EmulatorPlatform::nowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

} // namespace sony::headphones
