// headphones_session.cpp
// Portable control-channel engine: synchronous protocol session plus the
// worker-thread Controller that the headphone UI talks to.
#include "sony_head_tracker/headphones_session.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <sstream>

namespace sony::headphones {

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaxJobs = 32;
constexpr std::size_t kMaxLogLines = 160;
constexpr std::size_t kAddressLength = 17;

bool isAddressBytes(std::span<const std::uint8_t> p, std::size_t i) {
    if (i + kAddressLength > p.size()) return false;
    for (std::size_t k = 0; k < kAddressLength; ++k) {
        const auto c = p[i + k];
        if (k % 3 == 2) { if (c != ':' && c != '-') return false; }
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

// Hex line safe to share: Bluetooth addresses are masked and paired-source
// lists (which carry peer names) are summarized instead of dumped.
std::string formatLogLine(bool outgoing, DataType type, std::span<const std::uint8_t> payload) {
    std::string line = outgoing ? "> " : "< ";
    line += type == DataType::command2 ? "T2 " : (type == DataType::ack ? "ACK" : "T1 ");
    if (type == DataType::command2 && payload.size() >= 3 && (payload[0] == 0x37 || payload[0] == 0x39) &&
        (payload[1] == 0x00 || payload[1] == 0x02)) {
        line += hex(payload.first(3)) + " ... (" + std::to_string(payload[2]) + " source(s), names and addresses suppressed)";
        return line;
    }
    Bytes masked(payload.begin(), payload.end());
    for (std::size_t i = 0; i < masked.size(); ++i) {
        if (isAddressBytes(masked, i)) {
            for (std::size_t k = 0; k < kAddressLength; ++k) if (k % 3 != 2) masked[i + k] = 'X';
            i += kAddressLength - 1;
        }
    }
    line += hex(masked);
    return line;
}

unsigned capsToMask(const Capabilities& c) {
    const bool bits[] = {c.battery, c.batteryDual, c.batteryCase, c.firmware, c.codec, c.noise, c.ambientLevel,
                         c.voiceFocus, c.eq, c.eqTenBand, c.dsee, c.autoPowerOff, c.speakToChat, c.adaptiveVolume,
                         c.table2, c.sources, c.pinState, c.sourceSwitch, c.twoDeviceSetting, c.legacyVpt,
                         c.legacySoundPosition};
    unsigned mask = 0;
    for (std::size_t i = 0; i < std::size(bits); ++i) if (bits[i]) mask |= 1u << i;
    return mask;
}

Capabilities maskToCaps(unsigned m) {
    Capabilities c;
    bool* bits[] = {&c.battery, &c.batteryDual, &c.batteryCase, &c.firmware, &c.codec, &c.noise, &c.ambientLevel,
                    &c.voiceFocus, &c.eq, &c.eqTenBand, &c.dsee, &c.autoPowerOff, &c.speakToChat, &c.adaptiveVolume,
                    &c.table2, &c.sources, &c.pinState, &c.sourceSwitch, &c.twoDeviceSetting, &c.legacyVpt,
                    &c.legacySoundPosition};
    for (std::size_t i = 0; i < std::size(bits); ++i) *bits[i] = (m >> i) & 1u;
    return c;
}

Capabilities deriveCaps(const DeviceState& s) {
    Capabilities c;
    const auto& b = s.battery;
    c.batteryDual = b.dual;
    c.batteryCase = b.caseCell.status != CellStatus::unsupported;
    c.battery = b.overall.status != CellStatus::unsupported || c.batteryDual;
    c.firmware = s.firmware.has_value();
    c.codec = s.codec.has_value();
    c.noise = s.noise.has_value();
    c.ambientLevel = c.noise;
    c.voiceFocus = c.noise;
    c.eq = s.eq.has_value();
    c.eqTenBand = c.eq && s.eq->layout == EqLayout::tenBand;
    c.dsee = s.dsee.has_value();
    c.autoPowerOff = s.autoPowerOff.has_value();
    c.speakToChat = s.speakToChat.has_value();
    c.adaptiveVolume = s.adaptiveVolume.has_value();
    c.table2 = s.multipoint.table2Advertised;
    c.sources = s.multipoint.sources.has_value();
    c.pinState = s.multipoint.pinned.has_value();
    c.sourceSwitch = c.table2 && hasFunction(s.multipoint, kFnSourceSwitch);
    c.twoDeviceSetting = s.multipoint.twoDeviceEnabled.has_value();
    c.legacyVpt = s.legacy.vpt.has_value();
    c.legacySoundPosition = s.legacy.soundPosition.has_value();
    return c;
}

const char* sourceKind(int classOfDevice) {
    if (classOfDevice < 0 || classOfDevice == 0xffffff) return "device";
    switch ((classOfDevice >> 8) & 0x1f) {
    case 1: return "computer";
    case 2: return "phone";
    case 4: return "audio device";
    default: return "device";
    }
}

std::string batteryText(const BatteryCell& cell, const char* label, std::uint64_t now, int staleMs) {
    std::string out = label;
    out += ' ';
    switch (cell.status) {
    case CellStatus::valid:
        out += std::to_string(cell.level) + "%";
        if (cell.charging) out += " charging";
        if (now > cell.updatedMs + static_cast<std::uint64_t>(staleMs)) out += " (stale)";
        break;
    case CellStatus::notReporting: out += "not reporting"; break;
    case CellStatus::unknown: out += "unknown"; break;
    default: out += "n/a"; break;
    }
    return out;
}

} // namespace

const char* linkStateName(LinkState state) {
    switch (state) {
    case LinkState::connecting: return "Connecting";
    case LinkState::probing: return "Reading headset";
    case LinkState::connected: return "Connected";
    case LinkState::failed: return "Not connected";
    default: return "Not connected";
    }
}

std::string describeCapabilities(const Capabilities& c) {
    std::vector<const char*> names;
    if (c.battery) names.push_back(c.batteryDual ? (c.batteryCase ? "battery L/R/case" : "battery L/R") : "battery");
    if (c.codec) names.push_back("codec");
    if (c.firmware) names.push_back("firmware");
    if (c.noise) names.push_back("noise control");
    if (c.eq) names.push_back(c.eqTenBand ? "10-band EQ" : "EQ + Clear Bass");
    if (c.dsee) names.push_back("DSEE");
    if (c.autoPowerOff) names.push_back("auto power-off");
    if (c.speakToChat) names.push_back("Speak-to-Chat");
    if (c.adaptiveVolume) names.push_back("adaptive volume");
    if (c.sources) names.push_back("source list");
    if (c.sourceSwitch) names.push_back("source switching");
    if (c.twoDeviceSetting) names.push_back("two-device switch");
    if (c.legacyVpt) names.push_back("VPT surround");
    if (c.legacySoundPosition) names.push_back("sound position");
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) { if (i) out += ", "; out += names[i]; }
    return out.empty() ? "none confirmed yet" : out;
}

// ------------------------------------------------------ ProtocolSession --
ProtocolSession::ProtocolSession(Transport& transport, FrameSink sink, LogSink log)
    : transport_(transport), sink_(std::move(sink)), log_(std::move(log)) {}

TxResult ProtocolSession::transmit(DataType type, std::span<const std::uint8_t> payload) {
    if (!alive_) return TxResult::disconnected;
    const auto bytes = encodeFrame(type, seq_, payload);
    if (log_) log_(formatLogLine(true, type, payload));
    if (transport_.send(bytes.data(), bytes.size()) < 0) { alive_ = false; return TxResult::disconnected; }
    seq_ ^= 1;   // the headset's ACK overrides this with the sequence it expects next
    return TxResult::ok;
}

bool ProtocolSession::handle(const Frame& frame, const Match& match, bool& ackSeen, Bytes* reply) {
    const auto type = static_cast<DataType>(frame.type);
    if (type == DataType::ack) {
        seq_ = frame.seq;
        ackSeen = true;
        return match.wantAck && !match.wantReply;
    }
    if (type != DataType::command && type != DataType::command2) return false;
    // Acknowledge every data frame or the headset keeps retransmitting it.
    const auto ack = encodeFrame(DataType::ack, static_cast<std::uint8_t>(frame.seq ^ 1), {});
    if (transport_.send(ack.data(), ack.size()) < 0) alive_ = false;
    if (log_) log_(formatLogLine(false, type, frame.payload));
    if (sink_) sink_(type, frame.payload);
    if (match.wantReply && type == match.type && !frame.payload.empty() && frame.payload[0] == match.command &&
        (match.subtype < 0 || (frame.payload.size() >= 2 && frame.payload[1] == match.subtype))) {
        if (reply) *reply = frame.payload;
        return true;
    }
    return false;
}

TxResult ProtocolSession::wait(const Match& match, int timeoutMs, Bytes* reply) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
    bool ackSeen = false;
    std::uint8_t buffer[1024];
    for (;;) {
        while (!backlog_.empty()) {
            Frame frame = std::move(backlog_.front());
            backlog_.pop_front();
            if (handle(frame, match, ackSeen, reply)) return TxResult::ok;
            if (!alive_) return TxResult::disconnected;
        }
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) return (match.wantAck || match.wantReply) ? TxResult::timeout : TxResult::ok;
        const int n = transport_.receive(buffer, sizeof(buffer), static_cast<int>(std::min<long long>(remaining, 250)));
        if (n < 0) { alive_ = false; return TxResult::disconnected; }
        if (n == 0) continue;
        std::vector<Frame> frames;
        decoder_.feed(std::span<const std::uint8_t>(buffer, static_cast<std::size_t>(n)), frames);
        for (auto& f : frames) backlog_.push_back(std::move(f));
    }
}

TxResult ProtocolSession::command(DataType type, std::span<const std::uint8_t> payload, int timeoutMs) {
    if (auto r = transmit(type, payload); r != TxResult::ok) return r;
    Match match;
    match.wantAck = true;
    return wait(match, timeoutMs, nullptr);
}

TxResult ProtocolSession::query(const Request& request, int timeoutMs, Bytes* reply) {
    if (auto r = transmit(request.type, request.payload); r != TxResult::ok) return r;
    Match match;
    match.wantReply = true;
    match.type = request.type;
    match.command = request.replyCommand;
    match.subtype = request.replySubtype;
    return wait(match, timeoutMs, reply);
}

TxResult ProtocolSession::pump(int timeoutMs) {
    if (!alive_) return TxResult::disconnected;
    return wait(Match{}, timeoutMs, nullptr);
}

// ---------------------------------------------------------- reporting --
std::string summaryLine(const Snapshot& s) {
    if (s.link == LinkState::connecting) return "Headphones: connecting";
    if (s.link == LinkState::probing) return "Headphones: reading " + (s.name.empty() ? std::string("headset") : s.name);
    if (s.link != LinkState::connected) return "Headphones: not connected";
    std::string out = s.name.empty() ? std::string("Headphones") : s.name;
    const auto& b = s.state.battery;
    auto cell = [&](const BatteryCell& c, const char* label) {
        std::string t = label;
        if (c.status == CellStatus::valid) t += std::to_string(c.level) + "%" + (c.charging ? "+" : "");
        else t += "--";
        return t;
    };
    if (b.dual) {
        out += " | " + cell(b.left, "L ") + " " + cell(b.right, "R ");
        if (b.caseCell.status == CellStatus::valid) out += " " + cell(b.caseCell, "Case ");
    } else if (b.overall.status == CellStatus::valid) {
        out += " | " + cell(b.overall, "");
    }
    if (s.state.codec) out += std::string(" | ") + codecName(*s.state.codec);
    if (s.state.noise) out += std::string(" | ") + noiseModeName(s.state.noise->mode);
    return out;
}

std::string diagnosticsReport(const Snapshot& s) {
    std::ostringstream o;
    o << "Sony Head Tracker headphone diagnostics (names and addresses suppressed)\n";
    o << "Link: " << linkStateName(s.link) << "\n";
    o << "Control protocol: " << generationName(s.generation)
      << (s.generation == Generation::v2 ? (s.state.multipoint.table2Advertised ? " (table 2 advertised)" : " (no table 2)") : "")
      << "\n";
    o << "SDP: " << (s.services.queried ? "" : "not queried; ") << "v1 " << (s.services.v1 ? "yes" : "no") << ", v2 "
      << (s.services.v2 ? "yes" : "no") << "\n";
    o << "Firmware: " << s.state.firmware.value_or("-") << "\n";
    o << "Codec: " << (s.state.codec ? codecName(*s.state.codec) : "-") << "\n";
    const auto& b = s.state.battery;
    if (b.dual) {
        o << "Battery: " << batteryText(b.left, "L", s.nowMs, 120000) << ", " << batteryText(b.right, "R", s.nowMs, 120000)
          << ", " << batteryText(b.caseCell, "case", s.nowMs, 120000) << "\n";
    } else {
        o << "Battery: " << batteryText(b.overall, "", s.nowMs, 120000) << "\n";
    }
    o << "Capabilities: " << describeCapabilities(s.caps) << "\n";
    const auto& mp = s.state.multipoint;
    o << "Two-device operation: " << (mp.twoDeviceEnabled ? (*mp.twoDeviceEnabled ? "on" : "off") : "unknown") << "\n";
    o << "Playback pin: " << (mp.pinned ? (*mp.pinned ? "pinned" : "free") : "unknown") << "\n";
    if (mp.sources) {
        o << "Sources (" << mp.sources->size() << "):\n";
        int index = 1;
        for (const auto& src : *mp.sources) {
            const bool local = s.adapter.present && sameAddress(src.address, s.adapter.address);
            o << "  " << index++ << ". " << (local ? "this computer" : sourceKind(src.classOfDevice))
              << (src.slot ? ", connected (slot " + std::to_string(src.slot) + ")" : std::string(", paired only"))
              << (src.playing ? ", playing" : "") << "\n";
        }
    } else {
        o << "Sources: unknown\n";
    }
    if (mp.functionsRead) o << "Table 2 functions: " << hex(mp.functions) << "\n";
    o << "Init reply: " << (s.state.initReply.empty() ? std::string("-") : hex(s.state.initReply)) << "\n";
    if (s.adapter.present) o << "Local adapter: " << (s.adapter.manufacturer.empty() ? "unknown vendor" : s.adapter.manufacturer) << "\n";
    o << "Recent protocol log:\n";
    const std::size_t start = s.log.size() > 60 ? s.log.size() - 60 : 0;
    for (std::size_t i = start; i < s.log.size(); ++i) o << "  " << s.log[i] << "\n";
    return redactAddresses(o.str());
}

// ----------------------------------------------------------- Controller --
Controller::Controller(std::unique_ptr<Platform> platform, ControllerTiming timing)
    : platform_(std::move(platform)), timing_(timing) {
    snap_.autoReconnect = platform_->loadSetting("autoReconnect") == "1";
    snap_.lastAddress = platform_->loadSetting("lastAddress");
    worker_ = std::thread([this] { workerMain(); });
    post(Job{"devices", 0, false, [this] { doRefreshDevices(); }});
}

Controller::~Controller() {
    {
        std::lock_guard lock(mutex_);
        running_ = false;
        jobs_.clear();
    }
    {
        std::lock_guard lock(transportMutex_);
        if (transport_) transport_->close();
    }
    platform_->cancelOpen();
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

Snapshot Controller::snapshot() const {
    std::lock_guard lock(mutex_);
    Snapshot copy = snap_;
    copy.nowMs = platform_->nowMs();
    return copy;
}

void Controller::setListener(std::function<void()> listener) {
    std::lock_guard lock(mutex_);
    listener_ = std::move(listener);
}

std::size_t Controller::queuedJobs() const {
    std::lock_guard lock(mutex_);
    return jobs_.size();
}

bool Controller::idle() const {
    std::lock_guard lock(mutex_);
    return jobs_.empty() && !busy_;
}

void Controller::post(Job job) {
    {
        std::lock_guard lock(mutex_);
        if (!running_) return;
        if (!job.key.empty()) {
            for (auto& queued : jobs_) {
                if (queued.key == job.key) { queued = std::move(job); wake_.notify_all(); return; }
            }
        }
        if (jobs_.size() >= kMaxJobs) {
            snap_.message = "Busy: the headset has too many pending requests";
            snap_.messageIsError = true;
            ++snap_.revision;
            return;
        }
        jobs_.push_back(std::move(job));
    }
    wake_.notify_all();
}

void Controller::publish() {
    std::function<void()> listener;
    {
        std::lock_guard lock(mutex_);
        ++snap_.revision;
        snap_.nowMs = platform_->nowMs();
        listener = listener_;
    }
    if (listener) listener();
}

void Controller::setMessage(std::string action, Outcome outcome, std::string message, bool error) {
    {
        std::lock_guard lock(mutex_);
        snap_.action = std::move(action);
        snap_.outcome = outcome;
        snap_.message = std::move(message);
        snap_.messageIsError = error;
    }
    publish();
}

void Controller::logLine(const std::string& line) {
    std::lock_guard lock(mutex_);
    snap_.log.push_back(line);
    if (snap_.log.size() > kMaxLogLines) snap_.log.erase(snap_.log.begin(), snap_.log.begin() + static_cast<std::ptrdiff_t>(snap_.log.size() - kMaxLogLines));
}

bool Controller::linkUp() const {
    std::lock_guard lock(mutex_);
    return snap_.link == LinkState::connected;
}

DeviceState Controller::stateCopy() const {
    std::lock_guard lock(mutex_);
    return snap_.state;
}

Capabilities Controller::capsCopy() const {
    std::lock_guard lock(mutex_);
    return snap_.caps;
}

void Controller::workerMain() {
    for (;;) {
        Job job;
        bool have = false;
        {
            std::unique_lock lock(mutex_);
            if (jobs_.empty() && running_) {
                const auto wait = session_ ? std::chrono::milliseconds(0) : std::chrono::milliseconds(500);
                wake_.wait_for(lock, wait, [this] { return !running_ || !jobs_.empty(); });
            }
            if (!running_) break;
            if (!jobs_.empty()) {
                job = std::move(jobs_.front());
                jobs_.pop_front();
                have = true;
                busy_ = true;
            }
        }
        if (have) {
            const bool stale = job.needsLink && (!session_ || job.session != sessionId_.load());
            if (!stale && job.run) job.run();
            afterIo();
            std::lock_guard lock(mutex_);
            busy_ = false;
            continue;
        }
        if (session_) {
            if (session_->pump(timing_.pumpMs) == TxResult::disconnected) {
                doDisconnect("The control link to the headset was lost. Head tracking is unaffected.", true);
                continue;
            }
            afterIo();
            if (session_ && platform_->nowMs() >= lastPollMs_ + static_cast<std::uint64_t>(timing_.pollIntervalMs)) pollStatus();
        } else {
            maybeAutoReconnect();
        }
    }
    session_.reset();
    std::lock_guard lock(transportMutex_);
    if (transport_) { transport_->close(); transport_.reset(); }
}

void Controller::afterIo() {
    if (session_ && !session_->alive()) {
        doDisconnect("The control link to the headset was lost. Head tracking is unaffected.", true);
        return;
    }
    if (!session_) return;
    if (dseeRecheck_) {
        dseeRecheck_ = false;
        if (capsCopy().dsee) runQuery(cmd::dsee(stateCopy().generation));
    }
    if (sourcesRecheck_) {
        sourcesRecheck_ = false;
        readMultipoint(false);
    }
}

void Controller::onFrame(DataType type, const Bytes& payload) {
    unsigned changes;
    {
        std::lock_guard lock(mutex_);
        const auto previousCodec = snap_.state.codec;
        changes = applyPayload(snap_.state.generation, type, payload, snap_.state, platform_->nowMs());
        if ((changes & changeCodec) && previousCodec && previousCodec != snap_.state.codec) dseeRecheck_ = true;
        if (type == DataType::command2 && !payload.empty() && payload[0] == 0x3d) sourcesRecheck_ = true;
        if (changes) snap_.caps = deriveCaps(snap_.state);
    }
    if (changes) publish();
}

void Controller::recomputeCaps() {
    {
        std::lock_guard lock(mutex_);
        snap_.caps = deriveCaps(snap_.state);
    }
    publish();
}

bool Controller::runQuery(const Request& request, int timeoutMs) {
    if (!session_ || !session_->alive()) return false;
    return session_->query(request, timeoutMs > 0 ? timeoutMs : timing_.queryTimeoutMs, nullptr) == TxResult::ok;
}

bool Controller::runCommand(DataType type, const Bytes& payload) {
    if (!session_ || !session_->alive()) return false;
    return session_->command(type, payload, timing_.ackTimeoutMs) == TxResult::ok;
}

bool Controller::requireLink(const char* action) {
    if (session_ && session_->alive()) return true;
    setMessage(action, Outcome::rejected, "Connect the headset's control link first.", true);
    return false;
}

// ---------------------------------------------------------- public API --
void Controller::refreshDevices() { post(Job{"devices", 0, false, [this] { doRefreshDevices(); }}); }

void Controller::connect(const std::string& address) {
    userDisconnected_ = false;
    post(Job{"connect", 0, false, [this, address] { doConnect(address, false); }});
}

void Controller::disconnect() {
    userDisconnected_ = true;
    {
        std::lock_guard lock(transportMutex_);
        if (transport_) transport_->close();   // abort a blocking read right away
    }
    platform_->cancelOpen();                   // or a connect still in progress
    post(Job{"disconnect", 0, false, [this] { doDisconnect("Disconnected. Head tracking is unaffected.", false); }});
}

void Controller::refresh() {
    post(Job{"refresh", sessionId_.load(), true, [this] {
        probeAll();
        {
            std::lock_guard lock(mutex_);
            snap_.lastRefreshMs = platform_->nowMs();
        }
        setMessage("Refresh", Outcome::confirmed, "Read the current settings from the headset.", false);
    }});
}

void Controller::refreshSources() {
    post(Job{"sources", sessionId_.load(), true, [this] {
        readMultipoint(false);
        setMessage("Refresh sources", Outcome::confirmed, "Source list refreshed.", false);
    }});
}

void Controller::setAutoReconnect(bool enabled) {
    {
        std::lock_guard lock(mutex_);
        snap_.autoReconnect = enabled;
    }
    platform_->saveSetting("autoReconnect", enabled ? "1" : "0");
    if (enabled) userDisconnected_ = false;
    lastReconnectMs_ = 0;
    publish();
    wake_.notify_all();
}

void Controller::setSpeakToChatOffOnConnect(bool enabled) {
    std::string address;
    {
        std::lock_guard lock(mutex_);
        address = snap_.address;
        if (address.empty()) return;
        snap_.speakToChatOffOnConnect = enabled;
    }
    platform_->saveSetting("s2cOffOnConnect." + address, enabled ? "1" : "0");
    publish();
}

void Controller::writeAndVerify(const char* action, DataType type, const Bytes& payload, const Request& readback,
                                const std::function<bool(const DeviceState&)>& verified) {
    if (!requireLink(action)) return;
    setMessage(action, Outcome::pending, "Waiting for the headset to confirm...", false);
    const bool acked = runCommand(type, payload);
    if (!session_ || !session_->alive()) return;
    const bool read = runQuery(readback);
    if (!session_ || !session_->alive()) return;
    if (!acked && !read) { setMessage(action, Outcome::unconfirmed, "The headset did not acknowledge the change.", true); return; }
    if (!read) { setMessage(action, Outcome::unconfirmed, "Sent, but the headset did not report the new value.", true); return; }
    if (verified(stateCopy())) setMessage(action, Outcome::confirmed, "Confirmed by the headset.", false);
    else setMessage(action, Outcome::mismatch, "The headset kept a different value.", true);
}

void Controller::setNoise(NoiseMode mode, int ambientLevel, bool voiceFocus) {
    if (!snapshot().caps.noise) { setMessage("Noise control", Outcome::rejected, "This headset has not confirmed noise control.", true); return; }
    post(Job{"noise", sessionId_.load(), true, [this, mode, ambientLevel, voiceFocus] {
        const auto s = stateCopy();
        if (!capsCopy().noise || !s.noise) return;
        NoiseState desired = *s.noise;
        desired.mode = mode;
        int max = 20;
        { std::lock_guard lock(mutex_); max = snap_.ambientMax; }
        desired.ambientLevel = std::clamp(ambientLevel, 1, max);
        desired.voiceFocus = voiceFocus;
        writeAndVerify("Noise control", DataType::command, cmd::setNoise(s.generation, desired, max),
                       cmd::noise(s.generation, s.noise->v2InquiredType), [desired](const DeviceState& now) {
                           if (!now.noise || now.noise->mode != desired.mode) return false;
                           if (desired.mode != NoiseMode::ambient) return true;
                           return now.noise->ambientLevel == desired.ambientLevel && now.noise->voiceFocus == desired.voiceFocus;
                       });
    }});
}

void Controller::setEqPreset(std::uint8_t preset) {
    if (!snapshot().caps.eq) { setMessage("Equalizer", Outcome::rejected, "This headset has not confirmed an equalizer.", true); return; }
    post(Job{"eq", sessionId_.load(), true, [this, preset] {
        const auto s = stateCopy();
        if (!capsCopy().eq || !s.eq) return;
        {
            std::lock_guard lock(mutex_);
            snap_.eqUndo = *s.eq;
        }
        lastEqWriteMs_ = platform_->nowMs();
        writeAndVerify("Equalizer preset", DataType::command, cmd::setEqPreset(s.generation, s.eq->layout, preset),
                       cmd::eq(s.generation, s.eq->layout),
                       [preset](const DeviceState& now) { return now.eq && now.eq->preset == preset; });
        std::lock_guard lock(mutex_);
        if (snap_.outcome == Outcome::mismatch &&
            std::find(snap_.rejectedPresets.begin(), snap_.rejectedPresets.end(), preset) == snap_.rejectedPresets.end()) {
            snap_.rejectedPresets.push_back(preset);
            snap_.message = eqPresetName(preset) + " is not supported by this headset; it has been removed from the list.";
        }
    }});
}

void Controller::setEqBands(std::optional<int> clearBass, std::vector<int> bands) {
    if (!snapshot().caps.eq) { setMessage("Equalizer", Outcome::rejected, "This headset has not confirmed an equalizer.", true); return; }
    post(Job{"eq", sessionId_.load(), true, [this, clearBass, bands] {
        const auto s = stateCopy();
        if (!capsCopy().eq || !s.eq) return;
        const auto layout = s.eq->layout;
        const auto now = platform_->nowMs();
        if (now > lastEqWriteMs_ + 3000) {   // a new burst of slider moves: remember where it started
            std::lock_guard lock(mutex_);
            snap_.eqUndo = *s.eq;
        }
        lastEqWriteMs_ = now;
        std::vector<int> clamped = bands;
        for (auto& b : clamped) b = std::clamp(b, eqBandMin(layout), eqBandMax(layout));
        const auto bass = layout == EqLayout::tenBand ? std::nullopt : clearBass;
        writeAndVerify("Equalizer", DataType::command, cmd::setEqBands(s.generation, layout, bass, clamped),
                       cmd::eq(s.generation, layout), [clamped, bass](const DeviceState& st) {
                           if (!st.eq || !st.eq->bandsKnown) return false;
                           if (st.eq->bands.size() < clamped.size()) return false;
                           for (std::size_t i = 0; i < clamped.size(); ++i) if (st.eq->bands[i] != clamped[i]) return false;
                           return !bass || st.eq->clearBass == bass;
                       });
    }});
}

void Controller::undoEq() {
    post(Job{"eq", sessionId_.load(), true, [this] {
        std::optional<EqState> undo;
        const auto s = stateCopy();
        {
            std::lock_guard lock(mutex_);
            undo = snap_.eqUndo;
            if (s.eq) snap_.eqUndo = *s.eq;   // undo again toggles back
        }
        if (!undo || !s.eq || !capsCopy().eq) { setMessage("Equalizer", Outcome::rejected, "Nothing to undo.", true); return; }
        if (undo->preset == kEqPresetManual && undo->bandsKnown) {
            const auto bass = undo->layout == EqLayout::tenBand ? std::nullopt : undo->clearBass;
            const auto target = *undo;
            writeAndVerify("Undo equalizer", DataType::command, cmd::setEqBands(s.generation, undo->layout, bass, undo->bands),
                           cmd::eq(s.generation, undo->layout), [target](const DeviceState& st) {
                               return st.eq && st.eq->preset == target.preset && st.eq->bands == target.bands;
                           });
        } else {
            const auto preset = undo->preset;
            writeAndVerify("Undo equalizer", DataType::command, cmd::setEqPreset(s.generation, undo->layout, preset),
                           cmd::eq(s.generation, undo->layout),
                           [preset](const DeviceState& st) { return st.eq && st.eq->preset == preset; });
        }
    }});
}

void Controller::setDsee(bool enabled) {
    if (!snapshot().caps.dsee) { setMessage("DSEE", Outcome::rejected, "This headset has not confirmed DSEE.", true); return; }
    post(Job{"dsee", sessionId_.load(), true, [this, enabled] {
        const auto s = stateCopy();
        if (!capsCopy().dsee) return;
        writeAndVerify("DSEE", DataType::command, cmd::setDsee(s.generation, enabled), cmd::dsee(s.generation),
                       [enabled](const DeviceState& st) { return st.dsee == enabled; });
    }});
}

void Controller::setAutoPowerOff(int optionIndex) {
    if (!snapshot().caps.autoPowerOff) { setMessage("Auto power-off", Outcome::rejected, "This headset has not confirmed auto power-off.", true); return; }
    if (optionIndex < 0 || optionIndex >= static_cast<int>(autoPowerOffOptions().size())) return;
    post(Job{"apo", sessionId_.load(), true, [this, optionIndex] {
        const auto s = stateCopy();
        if (!capsCopy().autoPowerOff) return;
        writeAndVerify("Auto power-off", DataType::command, cmd::setAutoPowerOff(s.generation, optionIndex),
                       cmd::autoPowerOff(s.generation),
                       [optionIndex](const DeviceState& st) { return st.autoPowerOff == optionIndex; });
    }});
}

void Controller::setSpeakToChat(bool enabled) {
    if (!snapshot().caps.speakToChat) { setMessage("Speak-to-Chat", Outcome::rejected, "This headset has not confirmed Speak-to-Chat.", true); return; }
    post(Job{"s2c", sessionId_.load(), true, [this, enabled] {
        const auto s = stateCopy();
        if (!capsCopy().speakToChat) return;
        writeAndVerify("Speak-to-Chat", DataType::command, cmd::setSpeakToChat(s.generation, enabled),
                       cmd::speakToChat(s.generation), [enabled](const DeviceState& st) { return st.speakToChat == enabled; });
    }});
}

void Controller::setAdaptiveVolume(bool enabled) {
    if (!snapshot().caps.adaptiveVolume) { setMessage("Adaptive volume", Outcome::rejected, "This headset has not confirmed adaptive volume.", true); return; }
    post(Job{"adaptive", sessionId_.load(), true, [this, enabled] {
        if (!capsCopy().adaptiveVolume || stateCopy().generation != Generation::v2) return;
        writeAndVerify("Adaptive volume", DataType::command, cmd::setAdaptiveVolume(enabled), cmd::adaptiveVolume(),
                       [enabled](const DeviceState& st) { return st.adaptiveVolume == enabled; });
    }});
}

void Controller::switchSource(const std::string& address, bool alsoPin) {
    if (!snapshot().caps.sourceSwitch) { setMessage("Switch playback", Outcome::rejected, "This headset has not confirmed source switching.", true); return; }
    post(Job{"", sessionId_.load(), true, [this, address, alsoPin] {
        const char* action = alsoPin ? "Switch and pin" : "Switch playback";
        if (!requireLink(action) || !capsCopy().sourceSwitch) return;
        std::string target;
        {
            std::lock_guard lock(mutex_);
            auto& mp = snap_.state.multipoint;
            if (mp.sources)
                for (const auto& src : *mp.sources)
                    if (src.slot != 0 && sameAddress(src.address, address)) target = src.address;
            mp.lastSwitchResult.reset();
        }
        if (target.size() != 17) { setMessage(action, Outcome::rejected, "That source is not connected to the headset.", true); return; }
        setMessage(action, Outcome::pending, "Asking the headset to switch playback...", false);
        runQuery(cmd::switchSource(target), 4000);   // one attempt only; never repeated
        if (!session_ || !session_->alive()) return;
        int result;
        {
            std::lock_guard lock(mutex_);
            result = snap_.state.multipoint.lastSwitchResult.value_or(-1);
        }
        if (result == 0 && alsoPin) {
            runQuery(cmd::setPinned(true), 4000);
            runQuery(cmd::pinState());
        }
        readMultipoint(false);
        if (!session_ || !session_->alive()) return;
        const auto st = stateCopy();
        bool playing = false;
        if (st.multipoint.sources)
            for (const auto& src : *st.multipoint.sources)
                if (src.playing && sameAddress(src.address, target)) playing = true;
        if (playing && (!alsoPin || st.multipoint.pinned == true))
            setMessage(action, Outcome::confirmed, alsoPin ? "Playback switched and pinned." : "Playback switched.", false);
        else if (result > 0)
            setMessage(action, Outcome::rejected, sourceResultText(result), true);
        else if (playing)
            setMessage(action, Outcome::mismatch, "Playback switched, but the pin was not confirmed.", true);
        else
            setMessage(action, Outcome::unconfirmed,
                       std::string(sourceResultText(result)) + ". The playing source did not change; not retrying.", true);
    }});
}

void Controller::setPinned(bool pinned) {
    if (!snapshot().caps.pinState) { setMessage("Pin playback", Outcome::rejected, "This headset has not confirmed playback pinning.", true); return; }
    post(Job{"pin", sessionId_.load(), true, [this, pinned] {
        const char* action = pinned ? "Pin playback" : "Release pin";
        if (!requireLink(action) || !capsCopy().pinState) return;
        setMessage(action, Outcome::pending, "Waiting for the headset to confirm...", false);
        runQuery(cmd::setPinned(pinned), 4000);
        const bool read = runQuery(cmd::pinState());
        if (!session_ || !session_->alive()) return;
        const auto st = stateCopy();
        if (read && st.multipoint.pinned == pinned)
            setMessage(action, Outcome::confirmed, pinned ? "Playback is pinned to its current source." : "Playback pin released.", false);
        else if (st.multipoint.lastSwitchResult && *st.multipoint.lastSwitchResult > 0)
            setMessage(action, Outcome::rejected, sourceResultText(*st.multipoint.lastSwitchResult), true);
        else
            setMessage(action, read ? Outcome::mismatch : Outcome::unconfirmed, "The headset did not confirm the pin state.", true);
    }});
}

void Controller::setTwoDevice(bool enabled) {
    if (!snapshot().caps.twoDeviceSetting) { setMessage("Two-device operation", Outcome::rejected, "This headset has not confirmed the two-device setting.", true); return; }
    post(Job{"twodevice", sessionId_.load(), true, [this, enabled] {
        const char* action = "Two-device operation";
        if (!requireLink(action) || !capsCopy().twoDeviceSetting) return;
        std::string address;
        int slot;
        {
            std::lock_guard lock(mutex_);
            slot = snap_.state.multipoint.settingSlot;
            address = snap_.address;
        }
        if (slot < 0xd1 || slot > 0xd4) return;
        setMessage(action, Outcome::pending, "Applying; the headset may briefly drop its connections...", false);
        runCommand(DataType::command, cmd::setGeneralSetting(static_cast<std::uint8_t>(slot), enabled));
        if (session_ && session_->alive()) runCommand(DataType::command, cmd::commitMultipoint());
        if (session_ && session_->alive()) session_->pump(1500);
        bool read = session_ && session_->alive() && runQuery(cmd::generalSetting(static_cast<std::uint8_t>(slot)));
        if (!read) {
            // The headset may restart its links to apply the setting: reconnect once and read back.
            doDisconnect("Reconnecting to read back the two-device setting...", false);
            std::this_thread::sleep_for(std::chrono::milliseconds(3000));
            doConnect(address, true);
            read = session_ && session_->alive();
        }
        const auto st = stateCopy();
        if (read && st.multipoint.twoDeviceEnabled == enabled)
            setMessage(action, Outcome::confirmed, enabled ? "Two-device operation is on." : "Two-device operation is off.", false);
        else if (read)
            setMessage(action, Outcome::mismatch, "The headset reports a different two-device setting.", true);
        else
            setMessage(action, Outcome::unconfirmed, "Could not reconnect to confirm the setting. Refresh after the headset reconnects.", true);
    }});
}

void Controller::setLegacyVpt(int preset) {
    if (!snapshot().caps.legacyVpt) { setMessage("Surround (VPT)", Outcome::rejected, "This headset has not confirmed VPT surround.", true); return; }
    post(Job{"legacy", sessionId_.load(), true, [this, preset] {
        const auto s = stateCopy();
        if (!capsCopy().legacyVpt || s.generation != Generation::v1) return;
        if (preset != 0 && s.legacy.soundPosition.value_or(0) != 0) {
            runCommand(DataType::command, cmd::setLegacySoundPosition(0));   // mutual exclusion
            runQuery(cmd::legacySoundPosition());
        }
        writeAndVerify("Surround (VPT)", DataType::command, cmd::setLegacyVpt(preset), cmd::legacyVpt(),
                       [preset](const DeviceState& st) {
                           return st.legacy.vpt == preset && (preset == 0 || st.legacy.soundPosition.value_or(0) == 0);
                       });
    }});
}

void Controller::setLegacySoundPosition(int position) {
    if (!snapshot().caps.legacySoundPosition) { setMessage("Sound position", Outcome::rejected, "This headset has not confirmed sound position.", true); return; }
    post(Job{"legacy", sessionId_.load(), true, [this, position] {
        const auto s = stateCopy();
        if (!capsCopy().legacySoundPosition || s.generation != Generation::v1) return;
        if (position != 0 && s.legacy.vpt.value_or(0) != 0) {
            runCommand(DataType::command, cmd::setLegacyVpt(0));   // mutual exclusion
            runQuery(cmd::legacyVpt());
        }
        writeAndVerify("Sound position", DataType::command, cmd::setLegacySoundPosition(position), cmd::legacySoundPosition(),
                       [position](const DeviceState& st) {
                           return st.legacy.soundPosition == position && (position == 0 || st.legacy.vpt.value_or(0) == 0);
                       });
    }});
}

// --------------------------------------------------------- worker jobs --
void Controller::doRefreshDevices() {
    auto paired = platform_->pairedHeadsets();
    auto adapter = platform_->localAdapter();
    {
        std::lock_guard lock(mutex_);
        snap_.paired = std::move(paired);
        snap_.adapter = std::move(adapter);
    }
    publish();
}

void Controller::loadPrefs(const std::string& address) {
    const bool s2c = platform_->loadSetting("s2cOffOnConnect." + address) == "1";
    std::lock_guard lock(mutex_);
    snap_.speakToChatOffOnConnect = s2c;
}

void Controller::doDisconnect(const std::string& reason, bool error) {
    session_.reset();
    {
        std::lock_guard lock(transportMutex_);
        if (transport_) { transport_->close(); transport_.reset(); }
    }
    ++sessionId_;   // drop jobs queued for the old session; nothing replays on reconnect
    dualKind_ = 0;
    {
        std::lock_guard lock(mutex_);
        snap_.link = error ? LinkState::failed : LinkState::idle;
        snap_.session = sessionId_.load();
        snap_.state = DeviceState{};
        snap_.caps = Capabilities{};
        snap_.generation = Generation::unknown;
        snap_.eqUndo.reset();
        snap_.rejectedPresets.clear();
        snap_.message = reason;
        snap_.messageIsError = error;
        snap_.outcome = Outcome::none;
    }
    lastReconnectMs_ = platform_->nowMs();
    publish();
}

void Controller::doConnect(const std::string& address, bool automatic) {
    if (session_) doDisconnect("Switching headset...", false);
    std::string name;
    {
        std::lock_guard lock(mutex_);
        for (const auto& p : snap_.paired) if (sameAddress(p.address, address)) name = p.name;
        snap_.link = LinkState::connecting;
        snap_.address = address;
        snap_.name = name;
        snap_.message = automatic ? "Reconnecting to the last headset..." : "Connecting to the control service...";
        snap_.messageIsError = false;
        snap_.outcome = Outcome::none;
    }
    deviceName_ = name;
    loadPrefs(address);
    publish();

    const auto services = platform_->probeServices(address);
    std::vector<Generation> order;
    if (services.v1) order.push_back(Generation::v1);
    if (services.v2) order.push_back(Generation::v2);
    if (order.empty()) order = {Generation::v1, Generation::v2};   // SDP unavailable or inconclusive

    std::unique_ptr<Transport> transport;
    Generation generation = Generation::unknown;
    std::string error;
    for (auto g : order) {
        if (userDisconnected_ && !automatic) break;
        transport = platform_->open(address, g, services, error);
        if (transport) { generation = g; break; }
    }
    {
        std::lock_guard lock(mutex_);
        snap_.services = services;
    }
    if (!transport) {
        {
            std::lock_guard lock(mutex_);
            snap_.link = LinkState::failed;
            snap_.message = (services.queried && !services.v1 && !services.v2)
                ? "This headset does not advertise a Sony control service. Head tracking is unaffected."
                : "Could not open the control link" + (error.empty() ? std::string() : " (" + error + ")") +
                  ". Head tracking is unaffected.";
            snap_.messageIsError = true;
        }
        lastReconnectMs_ = platform_->nowMs();
        publish();
        return;
    }
    {
        std::lock_guard lock(transportMutex_);
        transport_ = std::move(transport);
    }
    if (userDisconnected_ && !automatic) { doDisconnect("Disconnected. Head tracking is unaffected.", false); return; }
    session_ = std::make_unique<ProtocolSession>(
        *transport_, [this](DataType t, const Bytes& p) { onFrame(t, p); }, [this](const std::string& l) { logLine(l); });
    ++sessionId_;
    {
        std::lock_guard lock(mutex_);
        snap_.session = sessionId_.load();
        snap_.generation = generation;
        snap_.state = DeviceState{};
        snap_.state.generation = generation;
        snap_.caps = Capabilities{};
        snap_.link = LinkState::probing;
        snap_.message = "Reading the headset...";
        snap_.eqUndo.reset();
        snap_.rejectedPresets.clear();
    }
    publish();
    if (!automatic) {
        platform_->saveSetting("lastAddress", address);
        std::lock_guard lock(mutex_);
        snap_.lastAddress = address;
    }

    probeAll();
    if (!session_ || !session_->alive()) {
        if (session_) doDisconnect("The headset closed the control link while it was being read.", true);
        return;
    }
    {
        std::lock_guard lock(mutex_);
        if (snap_.state.initReply.empty()) {
            // Without the init reply nothing else is trustworthy.
        }
        snap_.link = LinkState::connected;
        snap_.lastRefreshMs = platform_->nowMs();
        snap_.message = "Connected. Settings are read-only until you change one.";
        snap_.messageIsError = false;
    }
    lastPollMs_ = platform_->nowMs();
    publish();

    // Explicit per-device opt-in only; the default never writes on connect.
    bool s2cOff, s2cOn;
    {
        std::lock_guard lock(mutex_);
        s2cOff = snap_.speakToChatOffOnConnect && snap_.caps.speakToChat;
        s2cOn = snap_.state.speakToChat.value_or(false);
    }
    if (s2cOff && s2cOn) {
        const auto g = generation;
        writeAndVerify("Speak-to-Chat (on connect)", DataType::command, cmd::setSpeakToChat(g, false), cmd::speakToChat(g),
                       [](const DeviceState& st) { return st.speakToChat == false; });
    }
}

Capabilities Controller::cachedCapsFor(const std::string& address, const std::string& firmware, bool& valid) {
    valid = false;
    const auto value = platform_->loadSetting("caps." + address);
    const auto bar = value.rfind('|');
    if (bar == std::string::npos || firmware.empty() || value.substr(0, bar) != firmware) return {};
    try {
        const auto mask = static_cast<unsigned>(std::stoul(value.substr(bar + 1), nullptr, 16));
        valid = true;
        return maskToCaps(mask);
    } catch (...) {
        return {};
    }
}

void Controller::saveCapabilityCache() {
    std::string address, firmware;
    Capabilities caps;
    {
        std::lock_guard lock(mutex_);
        address = snap_.address;
        firmware = snap_.state.firmware.value_or("");
        caps = snap_.caps;
    }
    if (address.empty() || firmware.empty()) return;
    char mask[16];
    std::snprintf(mask, sizeof(mask), "%x", capsToMask(caps));
    platform_->saveSetting("caps." + address, firmware + "|" + mask);
}

void Controller::probeAll() {
    if (!session_) return;
    const auto g = stateCopy().generation;
    const int t = timing_.probeTimeoutMs;
    if (!runQuery(cmd::init(g), timing_.queryTimeoutMs * 2)) {
        if (session_ && session_->alive())
            setMessage("Connect", Outcome::unconfirmed, "The control channel opened but the headset did not answer its handshake.", true);
        return;
    }
    runQuery(cmd::firmware(g), t);
    std::string address, firmware;
    {
        std::lock_guard lock(mutex_);
        address = snap_.address;
        firmware = snap_.state.firmware.value_or("");
    }
    // Cached capabilities are trusted only for the same headset and firmware;
    // anything else is a full re-probe.
    bool cacheValid = false;
    const auto cached = cachedCapsFor(address, firmware, cacheValid);
    auto want = [&](bool flag) { return !cacheValid || flag; };
    recomputeCaps();

    if (want(cached.codec)) runQuery(cmd::codec(g), t);
    readBattery();
    recomputeCaps();

    if (want(cached.noise)) {
        const std::uint8_t first = (g == Generation::v2 && isWh1000Xm6(deviceName_)) ? 0x19 : 0x17;
        runQuery(cmd::noise(g, first), t);
        if (g == Generation::v2 && !stateCopy().noise) runQuery(cmd::noise(g, first == 0x17 ? 0x19 : 0x17), t);
    }
    if (want(cached.eq)) {
        const auto firstLayout = (g == Generation::v2 && (isWh1000Xm6(deviceName_) || (cacheValid && cached.eqTenBand)))
            ? EqLayout::tenBand : EqLayout::fiveBandClearBass;
        runQuery(cmd::eq(g, firstLayout), t);
        if (g == Generation::v2 && !stateCopy().eq)
            runQuery(cmd::eq(g, firstLayout == EqLayout::tenBand ? EqLayout::fiveBandClearBass : EqLayout::tenBand), t);
    }
    recomputeCaps();
    if (want(cached.dsee)) runQuery(cmd::dsee(g), t);
    if (want(cached.autoPowerOff)) runQuery(cmd::autoPowerOff(g), t);
    if (want(cached.speakToChat)) runQuery(cmd::speakToChat(g), t);
    if (g == Generation::v2 && want(cached.adaptiveVolume)) runQuery(cmd::adaptiveVolume(), t);
    if (g == Generation::v1) {
        if (want(cached.legacyVpt)) runQuery(cmd::legacyVpt(), t);
        if (want(cached.legacySoundPosition)) runQuery(cmd::legacySoundPosition(), t);
    }
    recomputeCaps();
    if (g == Generation::v2 && (!cacheValid || cached.table2 || cached.twoDeviceSetting)) readMultipoint(true);
    recomputeCaps();
    if (session_ && session_->alive()) saveCapabilityCache();
}

void Controller::readBattery() {
    if (!session_) return;
    const auto g = stateCopy().generation;
    const int t = timing_.probeTimeoutMs;
    auto ask = [&](cmd::BatteryKind kind) {
        auto request = cmd::battery(g, kind);
        return request && runQuery(*request, t);
    };
    if (dualKind_ == 1 || dualKind_ == 2) {
        ask(dualKind_ == 1 ? cmd::BatteryKind::dual : cmd::BatteryKind::dualAlt);
        if (capsCopy().batteryCase) ask(cmd::BatteryKind::caseCell);
        return;
    }
    if (dualKind_ == 3) { ask(cmd::BatteryKind::overall); return; }

    auto probeDual = [&]() {
        if (ask(cmd::BatteryKind::dual)) { dualKind_ = 1; }
        else if (g == Generation::v2 && ask(cmd::BatteryKind::dualAlt)) { dualKind_ = 2; }
        else return false;
        ask(cmd::BatteryKind::caseCell);
        return true;
    };
    // Earbuds first try the per-bud layout: some answer the overall inquiry
    // with a combined value that would hide the individual levels.
    if (looksLikeEarbuds(deviceName_) && probeDual()) return;
    if (ask(cmd::BatteryKind::overall)) { dualKind_ = 3; return; }
    if (!looksLikeEarbuds(deviceName_)) probeDual();
}

void Controller::readMultipoint(bool discovery) {
    if (!session_) return;
    auto s = stateCopy();
    if (s.generation != Generation::v2) return;
    const int t = timing_.probeTimeoutMs;
    if (s.multipoint.table2Advertised) {
        if (!s.multipoint.functionsRead) {
            runQuery(cmd::supportFunctions(), t);
            s = stateCopy();
        }
        const auto& mp = s.multipoint;
        const bool withCod = hasFunction(mp, kFnSourcesWithCod) || hasFunction(mp, kFnSourcesWithCodLe);
        if (withCod || hasFunction(mp, kFnSourcesClassic)) runQuery(cmd::sources(withCod), t);
        if (hasFunction(mp, kFnSourceSwitch)) runQuery(cmd::pinState(), t);
    }
    bool searched;
    {
        std::lock_guard lock(mutex_);
        searched = snap_.state.multipoint.settingSlotSearched;
    }
    if (!searched && discovery) {
        for (std::uint8_t slot = 0xd1; slot <= 0xd4; ++slot) {
            if (!session_ || !session_->alive()) return;
            runQuery(cmd::generalSettingCapability(slot), t);
            if (stateCopy().multipoint.settingSlot > 0) break;
        }
        std::lock_guard lock(mutex_);
        snap_.state.multipoint.settingSlotSearched = true;
    }
    const int slot = stateCopy().multipoint.settingSlot;
    if (slot > 0) runQuery(cmd::generalSetting(static_cast<std::uint8_t>(slot)), t);
    recomputeCaps();
}

void Controller::pollStatus() {
    lastPollMs_ = platform_->nowMs();
    if (!linkUp()) return;
    const auto caps = capsCopy();
    const auto g = stateCopy().generation;
    readBattery();
    if (caps.codec) runQuery(cmd::codec(g));
    if (caps.noise) runQuery(cmd::noise(g, stateCopy().noise ? stateCopy().noise->v2InquiredType : 0x17));
    if (caps.sources || caps.pinState) readMultipoint(false);
    {
        std::lock_guard lock(mutex_);
        snap_.lastRefreshMs = platform_->nowMs();
    }
    publish();
}

void Controller::maybeAutoReconnect() {
    std::string address;
    bool enabled;
    {
        std::lock_guard lock(mutex_);
        enabled = snap_.autoReconnect;
        address = snap_.lastAddress;
    }
    if (!enabled || address.empty() || userDisconnected_) return;
    const auto now = platform_->nowMs();
    if (lastReconnectMs_ != 0 && now < lastReconnectMs_ + static_cast<std::uint64_t>(timing_.reconnectIntervalMs)) return;
    lastReconnectMs_ = now;
    auto paired = platform_->pairedHeadsets();
    bool present = false;
    for (const auto& p : paired) if (sameAddress(p.address, address) && p.connected) present = true;
    {
        std::lock_guard lock(mutex_);
        snap_.paired = std::move(paired);
    }
    // Only ever the remembered headset, and only while the OS already has it
    // connected: no pairing, no switching to another device.
    if (present) doConnect(address, true);
}

} // namespace sony::headphones
