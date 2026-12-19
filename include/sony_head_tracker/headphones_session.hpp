// headphones_session.hpp
// Portable control-channel engine for Sony headphones.
//
//  * Transport / Platform: the only OS-specific seams (RFCOMM socket, paired
//    device list, local adapter, settings storage).
//  * ProtocolSession: synchronous request/reply over one transport. Serializes
//    requests, acknowledges headset frames, tolerates notifications arriving
//    before replies and applies every frame to a DeviceState.
//  * Controller: owns one worker thread with a bounded, coalescing job queue.
//    It never touches the motion path; the UI reads immutable snapshots.
//
// The control link is deliberately independent from head tracking: a failed or
// lost control connection never stops motion streaming.
#pragma once

#include "sony_head_tracker/headphones_protocol.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace sony::headphones {

// ------------------------------------------------------------- platform --
class Transport {
public:
    virtual ~Transport() = default;
    // Returns bytes written, or < 0 when the link is gone.
    virtual int send(const std::uint8_t* data, std::size_t size) = 0;
    // Returns > 0 bytes read, 0 on timeout, < 0 when the link is gone.
    virtual int receive(std::uint8_t* data, std::size_t size, int timeoutMs) = 0;
    // Must be safe to call from another thread to abort a blocking call.
    virtual void close() = 0;
};

struct PairedHeadset {
    std::string address;      // "XX:XX:XX:XX:XX:XX"
    std::string name;         // UTF-8
    bool connected{};         // the OS reports an active link
    bool likelySony{};
    std::uint32_t classOfDevice{};
};

struct LocalAdapter {
    bool present{};
    std::string name;
    std::string address;
    std::string manufacturer;
    std::uint32_t subversion{};
};

struct ServiceProbe {
    bool queried{};     // an SDP query ran (false = fell back to connect attempts)
    bool v1{};
    bool v2{};
    int v1Channel{};
    int v2Channel{};
    std::string error;
};

class Platform {
public:
    virtual ~Platform() = default;
    virtual std::vector<PairedHeadset> pairedHeadsets() = 0;
    virtual LocalAdapter localAdapter() = 0;
    virtual ServiceProbe probeServices(const std::string& address) = 0;
    // Opens the control channel for the given generation; nullptr on failure.
    virtual std::unique_ptr<Transport> open(const std::string& address, Generation generation,
                                            const ServiceProbe& probe, std::string& error) = 0;
    // Aborts an open() blocked in another thread (safe to call any time).
    virtual void cancelOpen() {}
    virtual std::string loadSetting(std::string_view key) = 0;
    virtual void saveSetting(std::string_view key, std::string_view value) = 0;
    virtual std::uint64_t nowMs() = 0;
};

// ------------------------------------------------------ protocol session --
enum class TxResult { ok, timeout, disconnected };

class ProtocolSession {
public:
    using FrameSink = std::function<void(DataType, const Bytes&)>;
    using LogSink = std::function<void(const std::string&)>;

    ProtocolSession(Transport& transport, FrameSink sink, LogSink log = {});

    // Sends a command and waits for the headset's ACK.
    TxResult command(DataType type, std::span<const std::uint8_t> payload, int timeoutMs);
    // Sends a request and waits for its matching reply (or notification).
    TxResult query(const Request& request, int timeoutMs, Bytes* reply = nullptr);
    // Reads and applies whatever arrives within timeoutMs.
    TxResult pump(int timeoutMs);
    bool alive() const { return alive_; }
    std::size_t rejectedFrames() const { return decoder_.rejectedFrames(); }

private:
    struct Match { bool wantAck{}; bool wantReply{}; DataType type{}; std::uint8_t command{}; int subtype{-1}; };
    TxResult transmit(DataType type, std::span<const std::uint8_t> payload);
    TxResult wait(const Match& match, int timeoutMs, Bytes* reply);
    bool handle(const Frame& frame, const Match& match, bool& ackSeen, Bytes* reply);

    Transport& transport_;
    FrameSink sink_;
    LogSink log_;
    FrameDecoder decoder_;
    std::deque<Frame> backlog_;
    std::uint8_t seq_{};
    bool alive_{true};
};

// -------------------------------------------------------------- snapshot --
enum class LinkState { idle, connecting, probing, connected, failed };
const char* linkStateName(LinkState state);

struct Capabilities {
    bool battery{}, batteryDual{}, batteryCase{};
    bool firmware{}, codec{};
    bool noise{}, ambientLevel{}, voiceFocus{};
    bool eq{}, eqTenBand{};
    bool dsee{};
    bool autoPowerOff{}, speakToChat{}, adaptiveVolume{};
    bool table2{}, sources{}, pinState{}, sourceSwitch{}, twoDeviceSetting{};
    bool legacyVpt{}, legacySoundPosition{};
};
std::string describeCapabilities(const Capabilities& caps);

enum class Outcome { none, pending, confirmed, mismatch, rejected, unconfirmed };

struct Snapshot {
    std::uint64_t revision{};
    std::uint64_t session{};
    LinkState link{LinkState::idle};
    std::string address;
    std::string name;
    ServiceProbe services;
    Generation generation{Generation::unknown};
    DeviceState state;
    Capabilities caps;
    std::vector<PairedHeadset> paired;
    LocalAdapter adapter;
    int ambientMax{20};
    // Last user action and what the headset said about it.
    std::string action;
    Outcome outcome{Outcome::none};
    std::string message;
    bool messageIsError{};
    // Persistent preferences.
    bool autoReconnect{};
    std::string lastAddress;
    bool speakToChatOffOnConnect{};     // per-device opt-in for the selected device
    // Equalizer undo and presets the headset rejected this session.
    std::optional<EqState> eqUndo;
    std::vector<std::uint8_t> rejectedPresets;
    std::uint64_t lastRefreshMs{};
    std::uint64_t nowMs{};
    std::vector<std::string> log;       // redacted protocol log (newest last)
};

// Redacted, shareable multipoint and capability diagnostics.
std::string diagnosticsReport(const Snapshot& snapshot);
// Compact one-line status for the main window.
std::string summaryLine(const Snapshot& snapshot);

// ------------------------------------------------------------ controller --
struct ControllerTiming {
    int ackTimeoutMs{1500};
    int queryTimeoutMs{1500};
    int probeTimeoutMs{1200};
    int pumpMs{200};
    int pollIntervalMs{30000};
    int reconnectIntervalMs{15000};
    int staleAfterMs{120000};
};

class Controller {
public:
    explicit Controller(std::unique_ptr<Platform> platform, ControllerTiming timing = {});
    ~Controller();
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    Snapshot snapshot() const;
    // Called on the worker thread after every published change.
    void setListener(std::function<void()> listener);

    void refreshDevices();
    void connect(const std::string& address);
    void disconnect();
    void refresh();
    void refreshSources();
    void setAutoReconnect(bool enabled);
    void setSpeakToChatOffOnConnect(bool enabled);

    // Writes. Each one is gated on a confirmed capability here and again on
    // the worker, shows pending state, then reads the value back.
    void setNoise(NoiseMode mode, int ambientLevel, bool voiceFocus);
    void setEqPreset(std::uint8_t preset);
    void setEqBands(std::optional<int> clearBass, std::vector<int> bands);   // coalesced
    void undoEq();
    void setDsee(bool enabled);
    void setAutoPowerOff(int optionIndex);
    void setSpeakToChat(bool enabled);
    void setAdaptiveVolume(bool enabled);
    void switchSource(const std::string& address, bool alsoPin);
    void setPinned(bool pinned);
    void setTwoDevice(bool enabled);
    void setLegacyVpt(int preset);
    void setLegacySoundPosition(int position);

    std::size_t queuedJobs() const;
    bool idle() const;   // no queued or running job (tests)

private:
    struct Job {
        std::string key;   // non-empty jobs replace a queued job with the same key
        std::uint64_t session{};
        bool needsLink{};
        std::function<void()> run;
    };
    void post(Job job);
    void workerMain();
    void publish();
    void setMessage(std::string action, Outcome outcome, std::string message, bool error);
    void logLine(const std::string& line);
    bool linkUp() const;

    // Worker-only helpers.
    void doRefreshDevices();
    void doConnect(const std::string& address, bool automatic);
    void doDisconnect(const std::string& reason, bool error);
    void probeAll();
    void pollStatus();
    void readBattery();
    void readMultipoint(bool discovery);
    bool runQuery(const Request& request, int timeoutMs = 0);
    bool runCommand(DataType type, const Bytes& payload);
    void onFrame(DataType type, const Bytes& payload);
    void recomputeCaps();
    void saveCapabilityCache();
    void loadPrefs(const std::string& address);
    Capabilities cachedCapsFor(const std::string& address, const std::string& firmware, bool& valid);
    bool requireLink(const char* action);
    void maybeAutoReconnect();
    void writeAndVerify(const char* action, DataType type, const Bytes& payload, const Request& readback,
                        const std::function<bool(const DeviceState&)>& verified);
    DeviceState stateCopy() const;
    Capabilities capsCopy() const;
    void afterIo();

    std::unique_ptr<Platform> platform_;
    ControllerTiming timing_;

    mutable std::mutex mutex_;          // guards snap_, jobs_, listener_
    std::condition_variable wake_;
    Snapshot snap_;
    std::deque<Job> jobs_;
    std::function<void()> listener_;
    bool running_{true};
    bool busy_{};

    std::mutex transportMutex_;         // guards transport_ pointer for close()
    std::unique_ptr<Transport> transport_;
    std::unique_ptr<ProtocolSession> session_;
    std::atomic<std::uint64_t> sessionId_{0};
    std::atomic<bool> userDisconnected_{false};
    std::uint64_t lastPollMs_{};
    std::uint64_t lastReconnectMs_{};
    std::string deviceName_;            // worker copy of the selected device name
    int dualKind_{};                    // 0 unknown, 1 = dual, 2 = alternate dual sub-type
    bool dseeRecheck_{};
    bool sourcesRecheck_{};
    std::uint64_t lastEqWriteMs_{};

    std::thread worker_;
};

} // namespace sony::headphones
