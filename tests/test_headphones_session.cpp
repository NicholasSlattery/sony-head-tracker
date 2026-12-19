// test_headphones_session.cpp
// ProtocolSession and Controller against the in-process headset emulator:
// fragmented frames, notifications before replies, missing replies, a
// mid-query disconnect, read-only connect, confirmed writes and no replay of
// queued writes after a reconnect.
#include "test_framework.hpp"

#include "sony_head_tracker/headphones_emulator.hpp"
#include "sony_head_tracker/headphones_session.hpp"

#include <chrono>
#include <functional>
#include <thread>

using namespace sony::headphones;

namespace {

bool waitUntil(const std::function<bool()>& pred, int ms = 4000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

ControllerTiming fastTiming() {
    ControllerTiming t;
    t.ackTimeoutMs = 300;
    t.queryTimeoutMs = 300;
    t.probeTimeoutMs = 60;
    t.pumpMs = 20;
    t.pollIntervalMs = 60000;
    t.reconnectIntervalMs = 50;
    return t;
}

struct Rig {
    std::shared_ptr<HeadsetEmulator> emu;
    EmulatorPlatform* platform{};
    std::unique_ptr<Controller> ctl;

    explicit Rig(EmulatorConfig cfg = {}, ControllerTiming timing = fastTiming()) {
        emu = std::make_shared<HeadsetEmulator>(cfg);
        auto p = std::make_unique<EmulatorPlatform>(emu);
        platform = p.get();
        ctl = std::make_unique<Controller>(std::move(p), timing);
    }
    bool connect() {
        ctl->connect(emu->config().address);
        return waitUntil([&] { return ctl->snapshot().link == LinkState::connected && ctl->idle(); });
    }
    std::size_t writes() const {
        std::size_t n = 0;
        for (const auto& p : emu->received()) {
            if (p.empty()) continue;
            switch (p[0]) {
            case 0x28: case 0x38: case 0x3c: case 0x48: case 0x58: case 0x68: case 0x98: case 0xd8: case 0xe8: case 0xf8: ++n; break;
            default: break;
            }
        }
        return n;
    }
};

} // namespace

TEST(hp_session_query_survives_fragments_and_notification_first) {
    EmulatorConfig cfg;
    cfg.fragment = 3;
    cfg.garbageBetweenFrames = true;
    HeadsetEmulator emu(cfg);
    auto t = emu.openTransport();
    DeviceState state;
    state.generation = Generation::v2;
    ProtocolSession session(*t, [&](DataType type, const Bytes& p) { applyPayload(Generation::v2, type, p, state, 1); });
    emu.injectNotification(DataType::command, Bytes{0x25, 0x00, 0x2a, 0x00});   // arrives before the reply
    Bytes reply;
    CHECK(session.query(cmd::codec(Generation::v2), 1000, &reply) == TxResult::ok);
    CHECK(reply == (Bytes{0x13, 0x02, 0x10}));
    CHECK(state.codec == Codec::ldac);
    CHECK(state.battery.overall.level == 42);
    CHECK(emu.acksFromHost() >= 2);   // every headset data frame is acknowledged
}

TEST(hp_session_missing_reply_times_out_without_killing_link) {
    HeadsetEmulator emu;
    emu.dropRepliesFor(0x12);
    auto t = emu.openTransport();
    ProtocolSession session(*t, {});
    CHECK(session.query(cmd::codec(Generation::v2), 150) == TxResult::timeout);
    CHECK(session.alive());
    CHECK(session.query(cmd::firmware(Generation::v2), 500) == TxResult::ok);
}

TEST(hp_session_mid_query_disconnect_is_reported) {
    HeadsetEmulator emu;
    auto t = emu.openTransport();
    ProtocolSession session(*t, {});
    emu.disconnectAfterNextRequest();
    CHECK(session.query(cmd::firmware(Generation::v2), 500) == TxResult::disconnected);
    CHECK(!session.alive());
    CHECK(session.pump(10) == TxResult::disconnected);
}

TEST(hp_session_invalid_frames_are_counted_and_skipped) {
    HeadsetEmulator emu;
    auto t = emu.openTransport();
    ProtocolSession session(*t, {});
    emu.injectRawBytes(Bytes{0x3e, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x09, 0x01, 0x02, 0x00, 0x3c});   // bad length
    CHECK(session.query(cmd::firmware(Generation::v2), 500) == TxResult::ok);
    CHECK(session.rejectedFrames() == 1);
}

TEST(hp_controller_connect_is_read_only_and_probes_capabilities) {
    Rig rig;
    CHECK(rig.connect());
    const auto s = rig.ctl->snapshot();
    CHECK(s.generation == Generation::v2);
    CHECK(s.caps.battery && s.caps.codec && s.caps.firmware && s.caps.noise && s.caps.eq && s.caps.dsee);
    CHECK(s.caps.autoPowerOff && s.caps.speakToChat && s.caps.adaptiveVolume);
    CHECK(s.caps.table2 && s.caps.sources && s.caps.pinState && s.caps.sourceSwitch && s.caps.twoDeviceSetting);
    CHECK(!s.caps.legacyVpt);
    CHECK(s.state.multipoint.sources->size() == 3);
    CHECK(rig.writes() == 0);   // nothing written on connect
    CHECK(summaryLine(s).find("WH-1000XM5") != std::string::npos);
}

TEST(hp_controller_external_change_updates_without_write_back) {
    Rig rig;
    CHECK(rig.connect());
    rig.emu->injectNotification(DataType::command, Bytes{0x69, 0x17, 0x01, 0x00, 0x00, 0x00, 0x05});   // turned off by button
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.state.noise && s.state.noise->mode == NoiseMode::off; }));
    rig.emu->injectNotification(DataType::command, Bytes{0x25, 0x00, 0x15, 0x01});
    CHECK(waitUntil([&] { return rig.ctl->snapshot().state.battery.overall.level == 21; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(rig.writes() == 0);
}

TEST(hp_controller_write_is_confirmed_by_read_back) {
    Rig rig;
    CHECK(rig.connect());
    rig.ctl->setNoise(NoiseMode::ambient, 7, true);
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.outcome == Outcome::confirmed && s.action == "Noise control"; }));
    const auto st = rig.emu->state();
    CHECK(st.ambient && st.level == 7 && st.voice);
    rig.ctl->setDsee(true);
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.action == "DSEE" && s.outcome == Outcome::confirmed; }));
    CHECK(rig.emu->state().dsee);
    rig.ctl->setAutoPowerOff(0);
    CHECK(waitUntil([&] { return rig.ctl->snapshot().state.autoPowerOff == 0 && rig.ctl->idle(); }));
    rig.ctl->setSpeakToChat(false);
    CHECK(waitUntil([&] { return rig.ctl->snapshot().state.speakToChat == false && rig.ctl->idle(); }));
    CHECK(!rig.emu->state().s2c);
}

TEST(hp_controller_eq_preset_rejection_and_undo) {
    EmulatorConfig cfg;
    cfg.unsupportedPresets = {0x17};
    Rig rig(cfg);
    CHECK(rig.connect());
    rig.ctl->setEqPreset(0x16);
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.state.eq && s.state.eq->preset == 0x16 && s.outcome == Outcome::confirmed; }));
    rig.ctl->setEqPreset(0x17);
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.outcome == Outcome::mismatch; }));
    const auto s = rig.ctl->snapshot();
    CHECK(s.rejectedPresets.size() == 1 && s.rejectedPresets[0] == 0x17);
    rig.ctl->setEqBands(3, {1, 2, 3, 4, 5});
    CHECK(waitUntil([&] { auto x = rig.ctl->snapshot(); return x.state.eq->preset == kEqPresetManual && x.outcome == Outcome::confirmed; }));
    CHECK(rig.emu->state().clearBass == 3);
    rig.ctl->undoEq();
    CHECK(waitUntil([&] { auto x = rig.ctl->snapshot(); return x.state.eq->preset == 0x16 && x.outcome == Outcome::confirmed; }));
}

TEST(hp_controller_coalesces_rapid_eq_changes) {
    Rig rig;
    CHECK(rig.connect());
    rig.emu->dropRepliesFor(0x56);   // slow the worker down so jobs queue up
    for (int i = 0; i < 10; ++i) rig.ctl->setEqBands(0, {i, 0, 0, 0, 0});
    CHECK(rig.ctl->queuedJobs() <= 2);
    CHECK(waitUntil([&] { return rig.ctl->idle(); }));
    CHECK(rig.emu->countReceived(0x58) <= 3);
    CHECK(rig.emu->state().bands[0] == 9);   // the latest value wins
}

TEST(hp_controller_ten_band_eq_on_xm6) {
    EmulatorConfig cfg;
    cfg.name = "WH-1000XM6";
    cfg.tenBandEq = true;
    Rig rig(cfg);
    CHECK(rig.connect());
    auto s = rig.ctl->snapshot();
    CHECK(s.caps.eqTenBand);
    std::vector<int> bands{0, 1, 2, 3, 4, 5, 6, 7, 8, 12};
    rig.ctl->setEqBands(std::nullopt, bands);
    CHECK(waitUntil([&] { return rig.ctl->snapshot().outcome == Outcome::confirmed; }));
    CHECK(rig.emu->state().tenBands == bands);
}

TEST(hp_controller_dual_battery_and_case) {
    EmulatorConfig cfg;
    cfg.name = "WF-1000XM5";
    cfg.dualBattery = true;
    Rig rig(cfg);
    CHECK(rig.connect());
    const auto b = rig.ctl->snapshot().state.battery;
    CHECK(b.dual);
    CHECK(b.left.status == CellStatus::valid && b.left.level == 70);
    CHECK(b.right.status == CellStatus::notReporting);
    CHECK(b.caseCell.status == CellStatus::valid && b.caseCell.level == 55);
    CHECK(rig.emu->countReceived(0x22) == 2);   // dual + case only: no single-battery probe for earbuds
}

TEST(hp_controller_switch_and_pin_verifies_playing_source) {
    Rig rig;
    CHECK(rig.connect());
    rig.ctl->switchSource("00:1A:7D:DA:71:13", true);   // this PC
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.action == "Switch and pin" && s.outcome != Outcome::pending && rig.ctl->idle(); }));
    auto s = rig.ctl->snapshot();
    CHECK(s.outcome == Outcome::confirmed);
    CHECK(s.state.multipoint.pinned == true);
    bool localPlaying = false;
    for (const auto& src : *s.state.multipoint.sources) if (src.playing && sameAddress(src.address, "00:1A:7D:DA:71:13")) localPlaying = true;
    CHECK(localPlaying);
    CHECK(rig.emu->countReceived(0x3c) == 1);   // exactly one switch command, never repeated
    rig.ctl->switchSource("11:22:33:44:55:66", false);   // paired but not connected: refused before sending
    CHECK(waitUntil([&] { return rig.ctl->snapshot().outcome == Outcome::rejected && rig.ctl->idle(); }));
    CHECK(rig.emu->countReceived(0x3c) == 1);
    rig.ctl->setPinned(false);
    CHECK(waitUntil([&] { auto x = rig.ctl->snapshot(); return x.state.multipoint.pinned == false && x.outcome == Outcome::confirmed; }));
}

TEST(hp_controller_two_device_toggle_reads_back) {
    Rig rig;
    CHECK(rig.connect());
    rig.ctl->setTwoDevice(false);
    CHECK(waitUntil([&] { auto s = rig.ctl->snapshot(); return s.action == "Two-device operation" && s.outcome == Outcome::confirmed; }, 8000));
    CHECK(!rig.emu->state().twoDevice);
    CHECK(rig.emu->countReceived(0x98) == 1);
}

TEST(hp_controller_queued_write_not_replayed_after_reconnect) {
    Rig rig;
    CHECK(rig.connect());
    rig.emu->dropRepliesFor(0x66);
    rig.ctl->refresh();   // keeps the worker busy waiting on unanswered queries
    rig.ctl->setDsee(true);
    rig.ctl->disconnect();
    CHECK(waitUntil([&] { return rig.ctl->snapshot().link == LinkState::idle && rig.ctl->idle(); }));
    CHECK(rig.connect());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(rig.emu->countReceived(0xe8) == 0);
    CHECK(!rig.emu->state().dsee);
}

TEST(hp_controller_link_loss_keeps_running_and_auto_reconnects_same_headset) {
    Rig rig;
    rig.ctl->setAutoReconnect(true);
    CHECK(rig.connect());
    rig.emu->dropLink();
    CHECK(waitUntil([&] { return rig.ctl->snapshot().link == LinkState::failed || rig.platform->opens >= 2; }));
    CHECK(waitUntil([&] { return rig.ctl->snapshot().link == LinkState::connected && rig.platform->opens >= 2; }, 6000));
    rig.ctl->disconnect();   // user disconnect suppresses automatic reconnects
    CHECK(waitUntil([&] { return rig.ctl->snapshot().link == LinkState::idle; }));
    const int opens = rig.platform->opens;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(rig.platform->opens == opens);
}

TEST(hp_controller_gates_writes_on_capabilities) {
    EmulatorConfig cfg;
    cfg.hasDsee = false;
    cfg.hasAdaptive = false;
    Rig rig(cfg);
    CHECK(rig.connect());
    CHECK(!rig.ctl->snapshot().caps.dsee);
    rig.ctl->setDsee(true);
    rig.ctl->setAdaptiveVolume(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(rig.emu->countReceived(0xe8) == 0);
    CHECK(rig.ctl->snapshot().outcome == Outcome::rejected);
}

TEST(hp_controller_v1_legacy_surround_mutual_exclusion) {
    EmulatorConfig cfg;
    cfg.generation = Generation::v1;
    cfg.name = "WH-1000XM3";
    cfg.hasLegacy = true;
    cfg.table2 = false;
    Rig rig(cfg);
    CHECK(rig.connect());
    auto s = rig.ctl->snapshot();
    CHECK(s.caps.legacyVpt && s.caps.legacySoundPosition);
    CHECK(!s.caps.adaptiveVolume && !s.caps.sources);
    rig.ctl->setLegacySoundPosition(17);
    CHECK(waitUntil([&] { return rig.ctl->snapshot().outcome == Outcome::confirmed && rig.ctl->idle(); }));
    rig.ctl->setLegacyVpt(2);
    CHECK(waitUntil([&] { auto x = rig.ctl->snapshot(); return x.action == "Surround (VPT)" && x.outcome == Outcome::confirmed; }));
    const auto st = rig.emu->state();
    CHECK(st.vpt == 2 && st.soundPosition == 0);
    CHECK(rig.emu->countReceived(0x22) == 0);   // v2 battery opcode is power-off on v1
}

TEST(hp_diagnostics_are_redacted) {
    Rig rig;
    CHECK(rig.connect());
    rig.ctl->switchSource("00:1A:7D:DA:71:13", false);
    CHECK(waitUntil([&] { return rig.ctl->idle() && rig.ctl->snapshot().outcome != Outcome::pending; }));
    const auto report = diagnosticsReport(rig.ctl->snapshot());
    CHECK(report.find("00:1A:7D") == std::string::npos);
    CHECK(report.find("F0:9F:C2") == std::string::npos);
    CHECK(report.find("Pixel") == std::string::npos);
    CHECK(report.find("Desk PC") == std::string::npos);
    CHECK(report.find("this computer") != std::string::npos);
    CHECK(report.find("Sources (3)") != std::string::npos);
}
