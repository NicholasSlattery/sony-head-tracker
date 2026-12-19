// headphones.hpp
// Entry points for the Sony headphone controls panel (battery, codec,
// firmware, noise control, EQ, DSEE, power/voice settings, multipoint and
// legacy surround). The panel is optional: head tracking never depends on it,
// and a failed or lost control link leaves motion streaming untouched.
#pragma once

#include <string>

#ifdef _WIN32
#include "sony_head_tracker/windows_prelude.hpp"
#endif

namespace sony {

#ifdef _WIN32
// Opens (or brings to front) the modeless Headphones window owned by parent.
void showHeadphones(HWND parent);
bool tileHeadphones(HWND parent);
#endif

// Compact one-line status, e.g. "WH-1000XM5 | 80% | LDAC | Noise cancelling"
// or "Headphones: not connected". Cheap; safe to call from a UI timer. The
// first call starts the background controller (read-only; it only connects
// on request or when the user enabled automatic reconnect).
std::wstring headphonesSummary();

// Optional: closes the control link and stops the worker before exit.
void shutdownHeadphones();

} // namespace sony

#include <memory>

namespace sony::headphones {
class Controller;
// Process-wide controller shared by the window and headphonesSummary().
Controller& sharedController();
// Replaces the shared controller (tests, previews, demo mode). Call before
// the window opens; passing nullptr restores the real platform on next use.
void installSharedController(std::unique_ptr<Controller> controller);
} // namespace sony::headphones
