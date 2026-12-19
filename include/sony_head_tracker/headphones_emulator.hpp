// headphones_emulator.hpp
// An in-process simulated Sony headset that speaks the control protocol over
// the Transport interface. Used by the unit tests (fragmented frames, missing
// replies, invalid lengths, mid-query disconnects, unsolicited notifications)
// and by UI previews. It never touches a real device.
#pragma once

#include "sony_head_tracker/headphones_session.hpp"

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace sony::headphones {

struct EmulatorConfig {
    Generation generation{Generation::v2};
    std::string name{"WH-1000XM5"};
    std::string address{"AC:80:0A:11:22:33"};
    std::string firmware{"2.0.1"};
    bool dualBattery{};
    bool table2{true};
    bool hasNoise{true}, hasEq{true}, hasDsee{true}, hasApo{true}, hasS2c{true}, hasAdaptive{true};
    bool hasLegacy{};               // v1 VPT / sound position
    bool tenBandEq{};
    std::set<std::uint8_t> unsupportedPresets{};
    std::size_t fragment{0};        // > 0: deliver at most this many bytes per receive
    bool garbageBetweenFrames{};
};

class HeadsetEmulator {
public:
    explicit HeadsetEmulator(EmulatorConfig config = {});

    // A Transport view of this headset (each open() gets a fresh one).
    std::unique_ptr<Transport> openTransport();

    // Test controls.
    void injectNotification(DataType type, Bytes payload);   // as if a button or phone changed it
    void injectRawBytes(Bytes bytes);
    void dropRepliesFor(std::uint8_t command);                // never answer this opcode
    void disconnectAfterNextRequest();                        // link dies mid-query
    void dropLink();                                          // link dies now

    // What the host sent (payloads of data frames, in order).
    std::vector<Bytes> received() const;
    std::size_t countReceived(std::uint8_t command) const;
    std::size_t acksFromHost() const;

    // Mutable simulated state (guarded; use the helpers).
    struct State {
        int battery{80}, left{70}, right{0}, caseLevel{55};
        bool charging{};
        std::uint8_t codec{0x10};
        bool ncOn{true}, ambient{}, voice{};
        int level{12};
        std::uint8_t preset{0x00};
        std::vector<int> bands{0, 0, 0, 0, 0};
        int clearBass{0};
        std::vector<int> tenBands{6, 6, 6, 6, 6, 6, 6, 6, 6, 6};
        bool dsee{};
        std::uint8_t apo0{0x10}, apo1{0x00};
        bool s2c{true}, adaptive{};
        bool pinned{}, twoDevice{true};
        int playingSlot{2};
        int vpt{}, soundPosition{};
        struct Peer { std::string address, name; int slot; int cod; };
        std::vector<Peer> peers{{"F0:9F:C2:01:02:03", "Pixel", 2, 0x5a020c}, {"00:1A:7D:DA:71:13", "Desk PC", 1, 0x2a010c}, {"11:22:33:44:55:66", "Tablet", 0, 0xffffff}};
    };
    State state() const;
    template <class F> void modify(F&& f) { std::lock_guard lock(mutex_); f(state_); }
    const EmulatorConfig& config() const { return config_; }

private:
    class Link;
    friend class Link;
    int linkSend(const std::uint8_t* data, std::size_t size);
    int linkReceive(std::uint8_t* data, std::size_t size, int timeoutMs);
    void linkClose();
    void handleLocked(DataType type, const Bytes& payload);
    void replyLocked(DataType type, Bytes payload);
    std::vector<Bytes> answerV1Locked(const Bytes& p);
    std::vector<Bytes> answerV2Locked(const Bytes& p);
    std::vector<Bytes> answerTable2Locked(const Bytes& p);

    EmulatorConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    State state_;
    FrameDecoder decoder_;
    std::deque<std::uint8_t> outbound_;
    std::vector<Bytes> received_;
    std::size_t hostAcks_{};
    std::set<std::uint8_t> dropped_;
    bool closed_{};
    bool dieAfterRequest_{};
    std::uint8_t seq_{};
};

// A Platform backed by one emulator, with in-memory settings.
class EmulatorPlatform final : public Platform {
public:
    explicit EmulatorPlatform(std::shared_ptr<HeadsetEmulator> headset, std::string localAddress = "00:1A:7D:DA:71:13");
    std::vector<PairedHeadset> pairedHeadsets() override;
    LocalAdapter localAdapter() override;
    ServiceProbe probeServices(const std::string& address) override;
    std::unique_ptr<Transport> open(const std::string& address, Generation generation, const ServiceProbe& probe,
                                    std::string& error) override;
    std::string loadSetting(std::string_view key) override;
    void saveSetting(std::string_view key, std::string_view value) override;
    std::uint64_t nowMs() override;

    bool connectedAtOs{true};
    int opens{};

private:
    std::shared_ptr<HeadsetEmulator> headset_;
    std::string localAddress_;
    std::mutex settingsMutex_;
    std::map<std::string, std::string, std::less<>> settings_;
};

} // namespace sony::headphones
