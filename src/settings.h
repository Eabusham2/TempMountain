#pragma once
#include "core.h"

#include <windows.h>

namespace mtn {

// Shows the settings of one graph, plus the options shared by all graphs.
// Returns true when the user pressed OK; only then are the arguments changed.
bool editGraph(HWND owner, GraphConfig& graph, AppConfig& app, bool isNew, bool dark);

}  // namespace mtn
