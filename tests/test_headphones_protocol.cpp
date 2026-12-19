// test_headphones_protocol.cpp
// Framing, stream decoding and reply/notification parsing for the Sony
// headphone control protocol (no I/O, no threads).
#include "test_framework.hpp"

#include "sony_head_tracker/headphones_protocol.hpp"

#include <string>

using namespace sony::headphones;

namespace {
Bytes body(const Bytes& frame) { return Bytes(frame.begin() + 1, frame.end() - 1); }
DeviceState v2State() { DeviceState s; s.generation = Generation::v2; return s; }
DeviceState v1State() { DeviceState s; s.generation = Generation::v1; return s; }
} // namespace

TEST(hp_frame_round_trip_escapes_markers) {
    const Bytes payload{0x3c, 0x3d, 0x3e, 0x00, 0xff};
    const auto frame = encodeFrame(DataType::command, 1, payload);
    CHECK(frame.front() == 0x3e);
    CHECK(frame.back() == 0x3c);
    for (std::size_t i = 1; i + 1 < frame.size(); ++i) CHECK(frame[i] != 0x3c && frame[i] != 0x3e);
    auto decoded = decodeFrameBody(body(frame));
    CHECK(decoded.has_value());
    CHECK(decoded->type == 0x0c);
    CHECK(decoded->seq == 1);
    CHECK(decoded->payload == payload);
}

TEST(hp_frame_matches_known_bytes) {
    // Init request on table 1 with sequence 0: 3e 0c 00 00000002 00 00 <sum=0x0e> 3c
    const auto frame = encodeFrame(DataType::command, 0, Bytes{0x00, 0x00});
    const Bytes expected{0x3e, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x0e, 0x3c};
    CHECK(frame == expected);
}

TEST(hp_decoder_rejects_bad_checksum_and_length) {
    auto frame = encodeFrame(DataType::command, 0, Bytes{0x10, 0x00});
    auto b = body(frame);
    b[b.size() - 1] ^= 0x01;
    std::string error;
    CHECK(!decodeFrameBody(b, &error).has_value());
    CHECK(error == "checksum mismatch");
    auto c = body(frame);
    c[5] = 0x09;   // declared length 9, actual 2
    CHECK(!decodeFrameBody(c, &error).has_value());
    CHECK(!decodeFrameBody(Bytes{0x0c, 0x00, 0x00}, &error).has_value());
    CHECK(!decodeFrameBody(Bytes{0x0c, 0x00, 0x3d}, &error).has_value());   // dangling escape
}

TEST(hp_decoder_handles_fragments_garbage_and_truncation) {
    const auto a = encodeFrame(DataType::command, 0, Bytes{0x23, 0x00, 0x50, 0x00});
    const auto b = encodeFrame(DataType::ack, 1, Bytes{});
    Bytes stream{0x11, 0x22};                       // leading garbage
    stream.insert(stream.end(), {0x3e, 0x0c, 0x00});  // truncated frame, then a real one
    stream.insert(stream.end(), a.begin(), a.end());
    stream.insert(stream.end(), b.begin(), b.end());
    FrameDecoder decoder;
    std::vector<Frame> frames;
    for (auto byte : stream) decoder.feed(std::span<const std::uint8_t>(&byte, 1), frames);   // one byte at a time
    CHECK(frames.size() == 2);
    CHECK(frames[0].payload == (Bytes{0x23, 0x00, 0x50, 0x00}));
    CHECK(frames[1].type == 0x01);
    CHECK(decoder.rejectedFrames() == 1);
}

TEST(hp_v2_dual_battery_distinguishes_docked_from_empty) {
    auto s = v2State();
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x23, 0x09, 0x64, 0x00, 0x00, 0x00, 0x64, 0x64}, s, 10) == changeBattery);
    CHECK(s.battery.dual);
    CHECK(s.battery.left.status == CellStatus::valid);
    CHECK(s.battery.left.level == 100);
    CHECK(s.battery.right.status == CellStatus::notReporting);
    CHECK(s.battery.caseCell.status == CellStatus::unsupported);
    applyPayload(Generation::v2, DataType::command, Bytes{0x23, 0x0a, 0x00, 0x00, 0x1e}, s, 20);
    CHECK(s.battery.caseCell.status == CellStatus::notReporting);
    applyPayload(Generation::v2, DataType::command, Bytes{0x25, 0x0a, 0x2d, 0x01}, s, 30);   // notification
    CHECK(s.battery.caseCell.status == CellStatus::valid);
    CHECK(s.battery.caseCell.level == 45);
    CHECK(s.battery.caseCell.charging);
}

TEST(hp_v2_single_battery_zero_is_a_real_level) {
    auto s = v2State();
    applyPayload(Generation::v2, DataType::command, Bytes{0x23, 0x00, 0x00, 0x01}, s, 1);
    CHECK(s.battery.overall.status == CellStatus::valid);
    CHECK(s.battery.overall.level == 0);
    CHECK(s.battery.overall.charging);
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x23, 0x00}, s, 2) == changeNone);   // short
}

TEST(hp_v1_battery_uses_v1_opcodes) {
    auto s = v1State();
    applyPayload(Generation::v1, DataType::command, Bytes{0x11, 0x00, 0x3c, 0x00}, s, 1);
    CHECK(s.battery.overall.level == 60);
    const auto request = cmd::battery(Generation::v1, cmd::BatteryKind::overall);
    CHECK(request.has_value());
    CHECK(request->payload[0] == 0x10);   // never 0x22, which powers a v1 headset off
    // v1 0x13 is a battery notification; on v2 it is the codec reply.
    auto v1 = v1State();
    CHECK(applyPayload(Generation::v1, DataType::command, Bytes{0x13, 0x00, 0x32, 0x00}, v1, 2) == changeBattery);
    auto v2 = v2State();
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x13, 0x02, 0x10}, v2, 2) == changeCodec);
    CHECK(v2.codec == Codec::ldac);
}

TEST(hp_v2_noise_ignores_zeroed_xm6_reply) {
    auto s = v2State();
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x67, 0x17, 0x00, 0x00, 0x00, 0x00, 0x00}, s, 1) == changeNone);
    CHECK(!s.noise);
    applyPayload(Generation::v2, DataType::command, Bytes{0x67, 0x19, 0x01, 0x01, 0x01, 0x01, 0x0f, 0x00, 0x00}, s, 2);
    CHECK(s.noise.has_value());
    CHECK(s.noise->mode == NoiseMode::ambient);
    CHECK(s.noise->ambientLevel == 15);
    CHECK(s.noise->voiceFocus);
    CHECK(s.noise->v2InquiredType == 0x19);
    applyPayload(Generation::v2, DataType::command, Bytes{0x69, 0x17, 0x01, 0x01, 0x00, 0x00, 0x0f}, s, 3);   // NC via button
    CHECK(s.noise->mode == NoiseMode::noiseCancelling);
}

TEST(hp_v1_noise_level_zero_means_noise_cancelling) {
    auto s = v1State();
    applyPayload(Generation::v1, DataType::command, Bytes{0x67, 0x02, 0x01, 0x02, 0x02, 0x01, 0x00, 0x00}, s, 1);
    CHECK(s.noise->mode == NoiseMode::noiseCancelling);
    applyPayload(Generation::v1, DataType::command, Bytes{0x67, 0x02, 0x11, 0x02, 0x00, 0x01, 0x01, 0x0a}, s, 2);
    CHECK(s.noise->mode == NoiseMode::ambient);
    CHECK(s.noise->ambientLevel == 10);
    CHECK(s.noise->voiceFocus);
    applyPayload(Generation::v1, DataType::command, Bytes{0x67, 0x02, 0x00, 0x02, 0x00, 0x01, 0x00, 0x00}, s, 3);
    CHECK(s.noise->mode == NoiseMode::off);
}

TEST(hp_noise_commands_per_generation) {
    NoiseState ambient;
    ambient.mode = NoiseMode::ambient;
    ambient.ambientLevel = 25;   // clamped to the device maximum
    ambient.voiceFocus = true;
    CHECK(cmd::setNoise(Generation::v2, ambient, 20) == (Bytes{0x68, 0x17, 0x01, 0x01, 0x01, 0x01, 20}));
    NoiseState nc;
    nc.mode = NoiseMode::noiseCancelling;
    nc.voiceFocus = true;   // ignored outside ambient
    CHECK(cmd::setNoise(Generation::v2, nc, 20) == (Bytes{0x68, 0x17, 0x01, 0x01, 0x00, 0x00, 0x01}));
    CHECK(cmd::setNoise(Generation::v1, nc, 20) == (Bytes{0x68, 0x02, 0x11, 0x02, 0x02, 0x01, 0x00, 0x00}));
    NoiseState off;
    CHECK(cmd::setNoise(Generation::v1, off, 20)[2] == 0x00);
}

TEST(hp_eq_five_and_ten_band_layouts) {
    auto s = v2State();
    applyPayload(Generation::v2, DataType::command, Bytes{0x57, 0x00, 0xa0, 0x06, 14, 10, 0, 20, 12, 8}, s, 1);
    CHECK(s.eq->layout == EqLayout::fiveBandClearBass);
    CHECK(s.eq->preset == kEqPresetManual);
    CHECK(s.eq->clearBass == 4);
    CHECK(s.eq->bands == (std::vector<int>{0, -10, 10, 2, -2}));
    applyPayload(Generation::v2, DataType::command, Bytes{0x59, 0x00, 0x16}, s, 2);   // preset-only notification
    CHECK(s.eq->preset == 0x16);
    auto x6 = v2State();
    applyPayload(Generation::v2, DataType::command, Bytes{0x57, 0x04, 0xa0, 0x0a, 6, 6, 7, 8, 9, 10, 11, 12, 6, 0}, x6, 1);
    CHECK(x6.eq->layout == EqLayout::tenBand);
    CHECK(x6.eq->bands.size() == 10);
    CHECK(!x6.eq->clearBass);
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x57, 0x04, 0xa0, 0x0a, 6, 6}, x6, 2) == changeNone);   // truncated
    const std::vector<int> bands{1, 2, 3, 4, 5};
    CHECK(cmd::setEqBands(Generation::v2, EqLayout::fiveBandClearBass, -3, bands) == (Bytes{0x58, 0x00, 0xa0, 0x06, 7, 11, 12, 13, 14, 15}));
    CHECK(cmd::setEqBands(Generation::v1, EqLayout::fiveBandClearBass, 0, bands)[2] == 0xff);
    const std::vector<int> ten{0, 1, 2, 3, 4, 5, 6, 7, 8, 13};
    const auto t = cmd::setEqBands(Generation::v2, EqLayout::tenBand, std::nullopt, ten);
    CHECK(t.size() == 14 && t[1] == 0x04 && t[3] == 10 && t[13] == 12);
    CHECK(cmd::setEqPreset(Generation::v1, EqLayout::fiveBandClearBass, kEqPresetManual) == (Bytes{0x58, 0x01, 0xff, 0x00}));
}

TEST(hp_settings_parse_with_inverted_v2_flags) {
    auto s = v2State();
    applyPayload(Generation::v2, DataType::command, Bytes{0xf7, 0x0c, 0x00, 0x01}, s, 1);
    CHECK(s.speakToChat == true);
    applyPayload(Generation::v2, DataType::command, Bytes{0xf9, 0x0a, 0x01}, s, 1);
    CHECK(s.adaptiveVolume == false);
    applyPayload(Generation::v2, DataType::command, Bytes{0x27, 0x05, 0x10, 0x00}, s, 1);
    CHECK(s.autoPowerOff == 5);
    applyPayload(Generation::v2, DataType::command, Bytes{0x27, 0x05, 0x42, 0x42}, s, 1);
    CHECK(s.autoPowerOff == -1);   // unlisted code is surfaced, not guessed
    applyPayload(Generation::v2, DataType::command, Bytes{0xe7, 0x01, 0x01}, s, 1);
    CHECK(s.dsee == true);
    CHECK(cmd::setSpeakToChat(Generation::v2, true) == (Bytes{0xf8, 0x0c, 0x00, 0x01}));
    CHECK(cmd::setSpeakToChat(Generation::v1, true) == (Bytes{0xf8, 0x05, 0x01, 0x01}));
    CHECK(cmd::setAutoPowerOff(Generation::v1, 0) == (Bytes{0xf8, 0x04, 0x01, 0x11, 0x00}));
    auto v1 = v1State();
    applyPayload(Generation::v1, DataType::command, Bytes{0xe7, 0x02, 0x00, 0x01}, v1, 1);
    CHECK(v1.dsee == true);
    applyPayload(Generation::v1, DataType::command, Bytes{0x05, 0x02, 0x05, '1', '.', '2', '.', '3'}, v1, 1);
    CHECK(v1.firmware == std::string("1.2.3"));
}

TEST(hp_sources_list_parses_and_rejects_bad_lengths) {
    Bytes p{0x37, 0x02, 0x02};
    const std::string a = "AA:BB:CC:DD:EE:01", b = "AA:BB:CC:DD:EE:02";
    p.insert(p.end(), a.begin(), a.end());
    p.insert(p.end(), {0x01, 0x5a, 0x02, 0x0c, 0x05, 'P', 'h', 'o', 'n', 'e'});
    p.insert(p.end(), b.begin(), b.end());
    p.insert(p.end(), {0x02, 0x2a, 0x01, 0x0c, 0x02, 'P', 'C'});
    p.push_back(0x02);   // playback slot
    std::vector<Source> out;
    CHECK(parseSources(p, true, out));
    CHECK(out.size() == 2);
    CHECK(out[0].name == "Phone" && !out[0].playing && out[0].slot == 1);
    CHECK(out[1].playing);
    CHECK(out[1].classOfDevice == 0x2a010c);
    Bytes truncated(p.begin(), p.end() - 4);
    CHECK(!parseSources(truncated, true, out));
    Bytes trailing = p;
    trailing.push_back(0x00);
    CHECK(!parseSources(trailing, true, out));
    auto s = v2State();
    CHECK(applyPayload(Generation::v2, DataType::command2, p, s, 1) == changeMultipoint);
    CHECK(s.multipoint.sources->size() == 2);
    CHECK(applyPayload(Generation::v2, DataType::command, p, s, 1) == changeNone);   // table 1 never parses table 2
}

TEST(hp_multipoint_pin_switch_and_general_setting) {
    auto s = v2State();
    applyPayload(Generation::v2, DataType::command, Bytes{0x01, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00}, s, 1);
    CHECK(s.multipoint.table2Advertised);
    applyPayload(Generation::v2, DataType::command2, Bytes{0x07, 0x00, 0x02, 0x31, 0x00, 0x32, 0x00}, s, 1);
    CHECK(hasFunction(s.multipoint, kFnSourceSwitch));
    applyPayload(Generation::v2, DataType::command2, Bytes{0x37, 0x01, 0x00}, s, 1);
    CHECK(s.multipoint.pinned == true);
    applyPayload(Generation::v2, DataType::command2, Bytes{0x39, 0x01, 0x01, 0x02}, s, 1);   // refused: calling
    CHECK(s.multipoint.pinned == true);
    CHECK(s.multipoint.lastSwitchResult == 2);
    applyPayload(Generation::v2, DataType::command2, Bytes{0x3d, 0x01, 0x00}, s, 1);
    CHECK(s.multipoint.lastSwitchResult == 0);
    Bytes cap{0xd1, 0xd3, 0x00, 0x00, 18};
    const std::string name = "MULTIPOINT_SETTING";
    cap.insert(cap.end(), name.begin(), name.end());
    applyPayload(Generation::v2, DataType::command, cap, s, 1);
    CHECK(s.multipoint.settingSlot == 0xd3);
    applyPayload(Generation::v2, DataType::command, Bytes{0xd7, 0xd2, 0x00, 0x00}, s, 1);   // other slot ignored
    CHECK(!s.multipoint.twoDeviceEnabled);
    applyPayload(Generation::v2, DataType::command, Bytes{0xd7, 0xd3, 0x00, 0x01}, s, 1);
    CHECK(s.multipoint.twoDeviceEnabled == false);
    CHECK(cmd::switchSource("AA:BB:CC:DD:EE:01").payload.size() == 19);
}

TEST(hp_legacy_vpt_parses_v1_only) {
    auto s = v1State();
    applyPayload(Generation::v1, DataType::command, Bytes{0x47, 0x01, 0x03}, s, 1);
    applyPayload(Generation::v1, DataType::command, Bytes{0x49, 0x02, 0x11}, s, 1);
    CHECK(s.legacy.vpt == 3);
    CHECK(s.legacy.soundPosition == 17);
    auto v2 = v2State();
    CHECK(applyPayload(Generation::v2, DataType::command, Bytes{0x47, 0x01, 0x03}, v2, 1) == changeNone);
}

TEST(hp_redaction_masks_addresses) {
    CHECK(redactAddresses("peer AA:BB:cc:dd:ee:ff ok") == "peer XX:XX:XX:XX:XX:XX ok");
    CHECK(redactAddresses("version 1:2:3") == "version 1:2:3");
    CHECK(sameAddress("aa:bb:cc:dd:ee:ff", "AA-BB-CC-DD-EE-FF"));
    CHECK(!sameAddress("aa:bb:cc:dd:ee:ff", "AA:BB:CC:DD:EE:F0"));
    CHECK(looksLikeEarbuds("WF-1000XM5") && looksLikeEarbuds("LinkBuds S") && !looksLikeEarbuds("WH-1000XM5"));
    CHECK(isWh1000Xm6("Sony WH-1000XM6"));
}
