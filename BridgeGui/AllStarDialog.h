#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../BridgeCore/AllStar/AllStarTypes.h"

namespace BridgeGui {

// Modal editor for the AllStar node number, password and registration options.
// (The node to link to is chosen on the main window.) True if OK was pressed.
bool EditAllStarSettings(HWND owner, HINSTANCE instance, Bridge::AllStar::Settings& settings);

} // namespace BridgeGui
