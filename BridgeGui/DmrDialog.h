#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../BridgeCore/Dmr/DmrClient.h"

namespace BridgeGui {

// Modal editor for the DMR network login: network, master, your DMR ID, hotspot suffix, password,
// time slot, colour code and options. (The talkgroup to link to is chosen on the main window.)
// True if OK was pressed.
bool EditDmrSettings(HWND owner, HINSTANCE instance, Bridge::Dmr::Settings& settings);

} // namespace BridgeGui
