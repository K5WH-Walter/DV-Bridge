#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>
#include <vector>

namespace BridgeGui {

struct PickItem {
    std::string key;   // what is returned (a callsign, a node number...)
    std::wstring text; // what is shown and searched
};

// A modal "type to search, pick from the list" dialog. Returns true and fills
// `selectedKey` if the user chose an item. `current` pre-selects an item.
bool PickFromList(HWND owner, HINSTANCE instance, const wchar_t* title, const wchar_t* prompt,
                  const std::vector<PickItem>& items, const std::string& current, std::string& selectedKey);

} // namespace BridgeGui
