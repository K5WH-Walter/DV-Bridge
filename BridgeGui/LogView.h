#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>

namespace BridgeGui {

// Thin wrapper around a RichEdit control (loaded dynamically via
// Msftedit.dll - no import lib needed) used as a read-only, auto-scrolling
// log view.
class LogView {
public:
    bool Create(HWND parent, HINSTANCE hInstance, int x, int y, int width, int height, int controlId);

    HWND Handle() const { return m_hwnd; }

    // Must be called on the GUI thread - callers on other threads should
    // PostMessage a heap string and append from the window proc instead.
    void AppendLine(const std::wstring& line);

    void Resize(int x, int y, int width, int height) const;

private:
    HWND m_hwnd = nullptr;
};

} // namespace BridgeGui
