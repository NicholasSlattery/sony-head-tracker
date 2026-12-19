#pragma once
#include "sony_head_tracker/windows_prelude.hpp"
#include "sony_head_tracker/app_config.hpp"
#include "sony_head_tracker/output_udp.hpp"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cmath>
#pragma comment(lib, "windowsapp.lib")

namespace sony::desktop {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;
inline fs::path folder() { return fs::path(appConfigPath()).parent_path(); }
inline JsonObject read(const fs::path &path) {
    JsonObject obj{nullptr};
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() < 2 || in.tellg() > 1024 * 1024)
        return nullptr;
    std::string bytes(static_cast<size_t>(in.tellg()), '\0');
    in.seekg(0);
    if (!in.read(bytes.data(), bytes.size()) || !JsonObject::TryParse(winrt::to_hstring(bytes), obj))
        return nullptr;
    return obj;
}
inline bool write(const fs::path &path, const JsonObject &obj) {
    auto tmp = path;
    tmp += L".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << winrt::to_string(obj.Stringify());
    out.close();
    return out.good() &&
           MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
struct Profile {
    FilterConfig filter;
    int port{4242}, osc{};
    bool track{true}, json{true};
    double gain{1}, dead{};
    bool load(const JsonObject &p) {
        try {
            auto map = p.GetNamedArray(L"axisSource"), sign = p.GetNamedArray(L"axisSign");
            if (map.Size() != 3 || sign.Size() != 3)
                return false;
            unsigned seen = 0;
            for (unsigned i = 0; i < 3; i++) {
                double a = map.GetNumberAt(i), b = sign.GetNumberAt(i);
                if (a < 0 || a > 2 || a != std::floor(a) || std::abs(b) != 1)
                    return false;
                filter.axes.source[i] = static_cast<unsigned>(a);
                filter.axes.sign[i] = b;
                seen |= 1u << filter.axes.source[i];
            }
            double base = p.GetNamedNumber(L"udpPort"), extra = p.GetNamedNumber(L"osc", 0.);
            if (seen != 7 || base < 1 || base > 65534 || base != floor(base) || extra < 0 ||
                extra > 65535 || extra != floor(extra) || extra == base || extra == base + 1)
                return false;
            port = static_cast<int>(base);
            osc = static_cast<int>(extra);
            filter.smoothing = p.GetNamedNumber(L"smoothing");
            const double rate = p.GetNamedNumber(L"yawDrift", 0.);
            const double strength = p.GetNamedNumber(L"driftStrength", 100.);
            if (!(std::abs(rate) <= 5 && strength >= 0 && strength <= 100))
                return false;
            filter.yawDriftDegreesPerMinute = rate * strength / 100.;
            if (!p.GetNamedBoolean(L"correction", true))
                filter.driftCorrectionPerSecond = 0;
            track = p.GetNamedBoolean(L"track", true);
            json = p.GetNamedBoolean(L"json", true);
            gain = p.GetNamedNumber(L"gain", 1.);
            dead = p.GetNamedNumber(L"dead", 0.);
            return gain >= 0.1 && gain <= 5 && dead >= 0 && dead <= 20 && filter.smoothing >= 0.01 &&
                   filter.smoothing <= 1.;
        } catch (const winrt::hresult_error &) {
            return false;
        }
    }
    bool apply(UdpOutput &udp) const {
        udp.setOscPort(0);
        if (udp.port() != port && !udp.open("127.0.0.1", static_cast<std::uint16_t>(port)))
            return false;
        udp.setOutputs(track, json);
        udp.setResponse(gain, dead);
        return udp.setOscPort(static_cast<std::uint16_t>(osc));
    }
};
inline JsonObject named(const JsonObject &root, std::wstring_view name) {
    for (auto p : root.GetNamedArray(L"profiles")) {
        auto obj = p.GetObject();
        if (obj.GetNamedString(L"name") == name)
            return obj;
    }
    return nullptr;
}
inline MotionSample demo(double t) {
    MotionSample m;
    m.receivedAt = std::chrono::steady_clock::now();
    m.rotationVector = {.23 * sin(.95 * t), .16 * sin(1.25 * t), -.62 * sin(.67 * t)};
    m.packetsPerSecond = 25;
    return m;
}
} // namespace sony::desktop
