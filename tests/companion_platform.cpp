// Test-only replacement for the OS Bluetooth transport.
#include "sony_head_tracker/headphones_emulator.hpp"
#include "../src/controls/platform.hpp"

namespace sony::headphones {
std::unique_ptr<Platform> consolePlatform() {
    EmulatorConfig config;
    config.name = "WH-1000XM5 \"test\"";
    return std::make_unique<EmulatorPlatform>(std::make_shared<HeadsetEmulator>(config));
}
}
