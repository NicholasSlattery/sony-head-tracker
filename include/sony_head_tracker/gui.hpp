// gui.hpp
// Diagnostics GUI entry point (Refresh, Repair Tracker, Recenter, live graph).
#pragma once

#include "sony_head_tracker/windows_prelude.hpp"

namespace sony {

int runGui(HINSTANCE instance, int showCommand);
int dashboard(bool minimized, int repairResult);

} // namespace sony
