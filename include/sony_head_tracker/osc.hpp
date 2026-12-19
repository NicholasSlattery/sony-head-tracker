#pragma once
#include "sony_head_tracker/types.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace sony {
// OSC 1.0 strings padded to 4 bytes, followed by three network-order floats.
inline std::array<unsigned char, 28> oscYpr(const MotionSample &s) {
    std::array<unsigned char, 28> out{'/', 'y', 'p', 'r', 0, 0, 0, 0, ',', 'f', 'f', 'f'};
    unsigned offset = 16;
    for (double value : {s.euler.yaw, s.euler.pitch, s.euler.roll}) {
        auto bits = std::bit_cast<std::uint32_t>(static_cast<float>(value));
        for (int shift = 24; shift >= 0; shift -= 8)
            out[offset++] = static_cast<unsigned char>(bits >> shift);
    }
    return out;
}

inline double response(double angle, double gain, double deadZone) {
    return std::copysign(std::max(0., std::abs(angle) - deadZone) * gain, angle);
}
} // namespace sony
