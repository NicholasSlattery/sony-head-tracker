#pragma once
#include "sony_head_tracker/headphones_session.hpp"

namespace sony::headphones {
// The interactive helper deliberately keeps its preferences session-local.
// It only connects after an explicit device selection.
class ConsolePlatform : public Platform {
  public:
    std::string loadSetting(std::string_view) override { return {}; }
    void saveSetting(std::string_view, std::string_view) override {}
    std::uint64_t nowMs() override {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
};
std::unique_ptr<Platform> consolePlatform();
} // namespace sony::headphones
