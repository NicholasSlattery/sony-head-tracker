#pragma once
#include "sony_head_tracker/headphones_session.hpp"
#include <algorithm>
#include <sstream>

namespace sony::headphones {
// Both desktop and command-line clients dispatch against the source list
// last shown to the user. Never resolve a stale source index after reconnect.
inline bool applyControl(Controller& c, const std::string& line, const Snapshot& s) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "refresh") {
        c.refresh();
        return true;
    }
    if (cmd == "sources") {
        c.refreshSources();
        return true;
    }
    if (cmd == "nc" || cmd == "off") {
        auto cur = s.state.noise.value_or(NoiseState{});
        c.setNoise(cmd == "nc" ? NoiseMode::noiseCancelling : NoiseMode::off, cur.ambientLevel,
                   cur.voiceFocus);
        return true;
    }
    if (cmd == "undo") {
        c.undoEq();
        return true;
    }
    int n;
    if (!(in >> n))
        return false;
    if (cmd == "ambient") {
        int voice;
        if (!(in >> voice) || voice < 0 || voice > 1 || n < 1 || n > s.ambientMax)
            return false;
        c.setNoise(NoiseMode::ambient, n, voice == 1);
    } else if (cmd == "preset" && n >= 0 && n <= 255)
        c.setEqPreset(static_cast<uint8_t>(n));
    else if (cmd == "eq" && s.state.eq) {
        std::vector<int> values;
        std::optional<int> bass;
        const auto layout = s.state.eq->layout;
        if (layout == EqLayout::fiveBandClearBass)
            bass = n;
        else
            values.push_back(n);
        while (in >> n)
            values.push_back(n);
        if (!in.eof() || values.size() != eqBandFrequencies(layout).size() ||
            (bass && (*bass < -10 || *bass > 10)) || std::any_of(values.begin(), values.end(), [&](int b) {
                return b < eqBandMin(layout) || b > eqBandMax(layout);
            }))
            return false;
        c.setEqBands(bass, values);
    } else if (cmd == "power" && n >= 0 && size_t(n) < autoPowerOffOptions().size())
        c.setAutoPowerOff(n);
    else if (cmd == "vpt" && n >= 0 && size_t(n) < legacyVptPresets().size())
        c.setLegacyVpt(legacyVptPresets()[n].value);
    else if (cmd == "position" && n >= 0 && size_t(n) < legacySoundPositions().size())
        c.setLegacySoundPosition(legacySoundPositions()[n].value);
    else if ((cmd == "switch" || cmd == "fix") && s.state.multipoint.sources && n >= 1 &&
             size_t(n) <= s.state.multipoint.sources->size())
        c.switchSource(s.state.multipoint.sources->at(n - 1).address, cmd == "fix");
    else if (n != 0 && n != 1)
        return false;
    else if (cmd == "dsee")
        c.setDsee(n);
    else if (cmd == "adaptive")
        c.setAdaptiveVolume(n);
    else if (cmd == "speak")
        c.setSpeakToChat(n);
    else if (cmd == "pin")
        c.setPinned(n);
    else if (cmd == "multipoint") {
        std::string confirm;
        if (!(in >> confirm) || confirm != "confirm")
            return false;
        c.setTwoDevice(n);
    } else
        return false;
    return true;
}
} // namespace sony::headphones
