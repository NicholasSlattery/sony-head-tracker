// Line-oriented responses for the optional desktop panels. Device addresses
// stay in the controller. The UI selects from a frozen list by ordinal.
#pragma once
#include "sony_head_tracker/headphones_session.hpp"
#include <algorithm>
#include <sstream>
#include <string_view>

namespace sony::headphones::wire {
inline std::string quote(std::string_view text) {
    std::string out = "\"";
    for (unsigned char ch : text) {
        if (ch == '\n') out += "\\n";
        else if (ch == '\t') out += "\\t";
        else if (ch == '"' || ch == '\\') {
            out += '\\';
            out += char(ch);
        } else if (ch >= 32) out += char(ch);
    }
    return out + '"';
}

template<class Range, class Encode>
std::string array(const Range &items, Encode encode) {
    std::string result = "[";
    for (const auto &item : items) {
        if (result.size() > 1) result += ',';
        result += encode(item);
    }
    return result + ']';
}

inline std::string devices(const std::vector<PairedHeadset> &list) {
    return "{\"devices\":" + array(list, [](const auto &d){ return quote(d.name); }) + "}";
}

inline std::string state(const Snapshot &snap, std::string_view error = {}, bool diagnostics = false) {
    const auto &s = snap.state;
    const auto &caps = snap.caps;
    const bool connected = snap.link == LinkState::connected;
    std::ostringstream out;
    out << std::boolalpha << "{\"connected\":" << connected
        << ",\"summary\":" << quote(summaryLine(snap))
        << ",\"message\":" << quote(error.empty() ? std::string_view(snap.message) : error);
    if (diagnostics) out << ",\"diagnostics\":" << quote(diagnosticsReport(snap));
    if (!connected) return out.str() + "}";
    if (s.firmware) out << ",\"firmware\":" << quote(*s.firmware);
    if (caps.noise && s.noise) {
        const auto &n = *s.noise;
        out << ",\"noise\":" << quote(n.mode == NoiseMode::ambient ? "ambient" :
                                         n.mode == NoiseMode::noiseCancelling ? "nc" : "off");
        if (caps.ambientLevel)
            out << ",\"ambient\":" << n.ambientLevel << ",\"ambientMax\":" << snap.ambientMax;
        if (caps.voiceFocus) out << ",\"voice\":" << n.voiceFocus;
    }
    if (caps.eq && s.eq) {
        const auto &eq = *s.eq;
        std::vector<EqPresetInfo> presets;
        for (auto option : knownEqPresets())
            if (std::ranges::find(snap.rejectedPresets, option.id) == snap.rejectedPresets.end())
                presets.push_back(option);
        out << ",\"preset\":" << int(eq.preset) << ",\"presets\":" << array(presets, [](auto p){
            return "{\"id\":" + std::to_string(p.id) + ",\"name\":" + quote(p.name) + "}";
        });
        if (eq.bandsKnown) {
            auto number = [](int n){ return std::to_string(n); };
            out << ",\"bands\":" << array(eq.bands, number)
                << ",\"frequencies\":" << array(eqBandFrequencies(eq.layout), number)
                << ",\"min\":" << eqBandMin(eq.layout) << ",\"max\":" << eqBandMax(eq.layout);
            if (eq.clearBass) out << ",\"bass\":" << *eq.clearBass;
        }
    }
    if (caps.dsee && s.dsee) out << ",\"dsee\":" << *s.dsee;
    if (caps.speakToChat && s.speakToChat) out << ",\"speak\":" << *s.speakToChat;
    if (caps.adaptiveVolume && s.adaptiveVolume) out << ",\"adaptive\":" << *s.adaptiveVolume;
    auto label = [](auto opt){ return quote(opt.name); };
    if (caps.autoPowerOff && s.autoPowerOff && *s.autoPowerOff >= 0)
        out << ",\"power\":" << *s.autoPowerOff << ",\"powerOptions\":" << array(autoPowerOffOptions(), label);
    const auto &multi = s.multipoint;
    if (caps.twoDeviceSetting && multi.twoDeviceEnabled) out << ",\"multipoint\":" << *multi.twoDeviceEnabled;
    if (caps.pinState && multi.pinned) out << ",\"pin\":" << *multi.pinned;
    if (caps.sources && multi.sources) {
        out << ",\"canSwitch\":" << caps.sourceSwitch << ",\"sources\":" << array(*multi.sources, [](const auto &peer){
            return "{\"name\":" + quote(peer.name) + ",\"playing\":" + (peer.playing ? "true" : "false")
                 + ",\"connected\":" + (peer.slot ? "true" : "false") + "}";
        });
    }
    auto legacy = [&](const char *key, const auto &value, auto options) {
        if (!value) return;
        for (size_t i = 0; i < options.size(); ++i)
            if (options[i].value == *value)
                out << ",\"" << key << "\":" << i << ",\"" << key << "Options\":" << array(options, label);
    };
    if (caps.legacyVpt) legacy("vpt", s.legacy.vpt, legacyVptPresets());
    if (caps.legacySoundPosition) legacy("position", s.legacy.soundPosition, legacySoundPositions());
    return out.str() + "}";
}
} // namespace sony::headphones::wire
