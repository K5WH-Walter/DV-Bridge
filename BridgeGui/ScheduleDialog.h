#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <functional>
#include <vector>

#include "../BridgeCore/Dongle/DongleWorker.h"
#include "../BridgeCore/Bridge/LinkSchedule.h"

namespace BridgeGui {

// Lets the user choose a station / reflector from a list; fills `choice` and returns true.
using PickFn = std::function<bool(std::wstring& choice)>;

// Modal editor for one schedule entry (name, when, and where to link). Returns
// true if the user pressed OK (and `entry` was updated). `pick` may be empty.
bool EditScheduleEntry(HWND owner, HINSTANCE instance, const wchar_t* networkName, Bridge::Link link,
                       Bridge::ScheduleEntry& entry, const PickFn& pick);

// Modal list of a network's schedule entries with Add / Edit / Remove / Up / Down.
// Returns true if the user pressed OK (and `entries` was updated).
bool EditScheduleList(HWND owner, HINSTANCE instance, const wchar_t* networkName, Bridge::Link link,
                      std::vector<Bridge::ScheduleEntry>& entries, const PickFn& pick);

} // namespace BridgeGui
