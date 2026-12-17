#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "../BridgeCore/EchoLink/EchoLinkTypes.h"

namespace BridgeGui {

// Modal editor for the EchoLink login, incoming-connection and proxy settings.
// (The station to connect to is chosen on the main window.) True if OK was pressed.
bool EditEchoLinkSettings(HWND owner, HINSTANCE instance, Bridge::EchoLink::Settings& settings);

} // namespace BridgeGui
