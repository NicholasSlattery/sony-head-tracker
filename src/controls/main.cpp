// Interactive companion. All transport and read-back work runs on the
// Controller worker. No settings are written until the user enters a command.
#include "platform.hpp"
#include "json.hpp"
#include "commands.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <sstream>
#include <thread>
using namespace sony::headphones;

namespace {
constexpr auto help = R"(Sony headphone controls
  --json   line protocol for the desktop clients
  status | refresh | sources | diagnostics | quit
  nc | off | ambient LEVEL VOICE(0/1)
  preset ID | eq BASS BAND... (5 bands) | eq BAND... (10 bands) | undo
  dsee 0/1 | speak 0/1 | adaptive 0/1 | power INDEX
  pin 0/1 | switch SOURCE_NUMBER | fix SOURCE_NUMBER
  multipoint 0/1 confirm   (can interrupt playback)
  vpt INDEX | position INDEX
Only settings confirmed by the device can be changed.
)";
bool wait(Controller &control) {
    using namespace std::chrono_literals;
    for (int i = 0; i < 1800; ++i) {
        if (control.idle())
            return true;
        std::this_thread::sleep_for(50ms);
    }
    return false;
}
std::string safe(std::string text) {
    for (char &c : text)
        if (static_cast<unsigned char>(c) < 32 || c == 127)
            c = '?';
    return text;
}
void status(const Snapshot &snap) {
    const auto &s = snap.state;
    std::cout << safe(summaryLine(snap)) << "\n"
              << safe(snap.message) << "\n"
              << generationName(snap.generation) << " · " << safe(s.firmware.value_or("unknown firmware"))
              << " · " << describeCapabilities(snap.caps) << "\n";
    if (s.noise)
        std::cout << "Noise " << noiseModeName(s.noise->mode) << " · ambient " << s.noise->ambientLevel
                  << " · voice " << s.noise->voiceFocus << '\n';
    if (s.eq) {
        std::cout << "EQ " << eqPresetName(s.eq->preset);
        if (s.eq->clearBass)
            std::cout << " · bass " << *s.eq->clearBass;
        for (int b : s.eq->bands)
            std::cout << " " << b;
        std::cout << "\nPresets";
        for (const auto &preset : knownEqPresets())
            std::cout << "  " << int(preset.id) << " " << preset.name;
        std::cout << '\n';
    }
    if (s.dsee)
        std::cout << "DSEE " << *s.dsee << '\n';
    if (s.speakToChat)
        std::cout << "Speak-to-Chat " << *s.speakToChat << '\n';
    if (s.adaptiveVolume)
        std::cout << "Adaptive volume " << *s.adaptiveVolume << '\n';
    if (s.autoPowerOff) {
        std::cout << "Power " << *s.autoPowerOff << " · options";
        int i = 0;
        for (auto opt : autoPowerOffOptions())
            std::cout << "  " << i++ << " " << opt.name;
        std::cout << '\n';
    }
    if (s.multipoint.twoDeviceEnabled)
        std::cout << "Multipoint " << *s.multipoint.twoDeviceEnabled << '\n';
    if (s.multipoint.pinned)
        std::cout << "Pinned " << *s.multipoint.pinned << '\n';
    if (s.multipoint.sources) {
        int index = 1;
        for (const auto &peer : *s.multipoint.sources)
            std::cout << index++ << " " << safe(peer.name)
                      << (peer.playing ? " · playing"
                          : peer.slot  ? " · connected"
                                       : " · paired")
                      << '\n';
    }
    if (s.legacy.vpt)
        std::cout << "VPT " << *s.legacy.vpt << '\n';
    if (s.legacy.soundPosition)
        std::cout << "Position " << *s.legacy.soundPosition << '\n';
}
bool action(Controller &c, const std::string &line, const Snapshot &s) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "status")
        return true;
    if (cmd == "help") {
        std::cout << help;
        return true;
    }
    if (cmd == "diagnostics") {
        std::cout << diagnosticsReport(s);
        return true;
    }
    return applyControl(c, line, s);
}
int serve(Controller &c, const std::vector<PairedHeadset> &devices) {
    std::cout << wire::devices(devices) << std::endl;
    auto previous = c.snapshot();
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "quit") break;
        std::istringstream args(line);
        std::string cmd, extra;
        args >> cmd;
        bool ok = false;
        if (cmd == "connect" && previous.link != LinkState::connected) {
            size_t n{};
            if ((args >> n) && !(args >> extra) && n >= 1 && n <= devices.size()) {
                c.connect(devices[n-1].address);
                ok = true;
            }
        } else if (cmd == "status" || cmd == "diagnostics") {
            ok = true;
        } else if (cmd != "help" && previous.link == LinkState::connected &&
                   previous.session == c.snapshot().session) {
            // Use the source list displayed to this client, even if a
            // notification arrived between displaying it and the click.
            ok = action(c, line, previous);
        }
        if (!wait(c)) return 3;
        previous = c.snapshot();
        std::cout << wire::state(previous, ok ? "" : "Invalid command or unavailable setting.",
                                 cmd == "diagnostics") << std::endl;
    }
    c.disconnect();
    return 0;
}
} // namespace
int main(int argc, char **argv) {
    const bool json = argc == 2 && std::string_view(argv[1]) == "--json";
    if (argc > 1 && !json) {
        std::cout << help;
        return 0;
    }
    Controller control(consolePlatform());
    if (!wait(control))
        return 2;
    auto devices = control.snapshot().paired;
    if (json) return serve(control, devices);
    if (devices.empty()) {
        std::cerr << "No connected paired devices. Connect your Sony headset first.\n";
        return 2;
    }
    for (size_t i = 0; i < devices.size(); i++)
        std::cout << i + 1 << ". " << safe(devices[i].name) << " (" << devices[i].address << ")\n";
    std::cout << "Select Sony headset number (0 to cancel) > ";
    std::string line;
    std::getline(std::cin, line);
    size_t index = 0;
    if (!(std::istringstream(line) >> index) || index == 0 || index > devices.size())
        return 0;
    control.connect(devices[index - 1].address);
    std::cout << "Reading capabilities…\n" << std::flush;
    if (!wait(control))
        return 3;
    if (control.snapshot().link != LinkState::connected) {
        status(control.snapshot());
        return 3;
    }
    std::cout << help;
    do {
        const auto shown = control.snapshot();
        status(shown);
        std::cout << "> ";
        if (!std::getline(std::cin, line) || line == "quit")
            break;
        if (!action(control, line, shown))
            std::cerr << "Invalid command or unavailable setting. Enter help for options.\n";
    } while (wait(control));
    control.disconnect();
}
