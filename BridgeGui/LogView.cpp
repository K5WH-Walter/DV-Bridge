#include "LogView.h"

#include <richedit.h>

namespace BridgeGui {

namespace {
bool EnsureRichEditLoaded() {
    static HMODULE module = LoadLibraryW(L"Msftedit.dll");
    return module != nullptr;
}
} // namespace

bool LogView::Create(HWND parent, HINSTANCE hInstance, int x, int y, int width, int height, int controlId) {
    if (!EnsureRichEditLoaded()) {
        return false;
    }

    m_hwnd = CreateWindowExW(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              x, y, width, height, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(controlId)),
                              hInstance, nullptr);
    if (m_hwnd == nullptr) {
        return false;
    }

    SendMessageW(m_hwnd, EM_SETLIMITTEXT, 0, 0); // 0 => default cap is fine; log lines are trimmed by AppendLine anyway
    HFONT font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    SendMessageW(m_hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return true;
}

void LogView::AppendLine(const std::wstring& line) {
    if (m_hwnd == nullptr) {
        return;
    }

    // Trim from the top if the buffer is getting large, so the control
    // doesn't grow unbounded over a long-running session.
    constexpr int kMaxChars = 200000;
    int len = GetWindowTextLengthW(m_hwnd);
    if (len > kMaxChars) {
        SendMessageW(m_hwnd, EM_SETSEL, 0, len / 2);
        SendMessageW(m_hwnd, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
        len = GetWindowTextLengthW(m_hwnd);
    }

    SendMessageW(m_hwnd, EM_SETSEL, len, len);
    std::wstring withNewline = line + L"\r\n";
    SendMessageW(m_hwnd, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(withNewline.c_str()));
    SendMessageW(m_hwnd, WM_VSCROLL, SB_BOTTOM, 0);
}

void LogView::Resize(int x, int y, int width, int height) const {
    if (m_hwnd != nullptr) {
        MoveWindow(m_hwnd, x, y, width, height, TRUE);
    }
}

} // namespace BridgeGui
