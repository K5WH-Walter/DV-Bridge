#include "PickerDialog.h"

#include <algorithm>
#include <cwctype>
#include <sstream>

namespace BridgeGui {

namespace {

constexpr wchar_t kClassName[] = L"DVBridgePickerDialog";
enum { ID_SEARCH = 100, ID_LIST = 101, ID_COUNT = 102 };

struct State {
    const std::vector<PickItem>* items = nullptr;
    std::vector<int> shown; // indexes into items matching the filter
    std::string selected;
    bool done = false;
    bool ok = false;
    HWND hwnd = nullptr, search = nullptr, list = nullptr, count = nullptr;
};

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

void Refill(State& s, const std::string& keepKey) {
    wchar_t buffer[256] = {};
    GetWindowTextW(s.search, buffer, 255);
    std::vector<std::wstring> words;
    {
        std::wstringstream ss(Lower(buffer));
        std::wstring w;
        while (ss >> w) words.push_back(w);
    }

    SendMessageW(s.list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(s.list, LB_RESETCONTENT, 0, 0);
    s.shown.clear();
    int selectIndex = -1;
    for (size_t i = 0; i < s.items->size(); ++i) {
        const PickItem& item = (*s.items)[i];
        bool match = true;
        if (!words.empty()) {
            std::wstring hay = Lower(item.text);
            for (const auto& w : words) {
                if (hay.find(w) == std::wstring::npos) { match = false; break; }
            }
        }
        if (!match) continue;
        if (item.key == keepKey) selectIndex = static_cast<int>(s.shown.size());
        s.shown.push_back(static_cast<int>(i));
        SendMessageW(s.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.text.c_str()));
    }
    if (selectIndex < 0 && !s.shown.empty()) selectIndex = 0;
    if (selectIndex >= 0) SendMessageW(s.list, LB_SETCURSEL, selectIndex, 0);
    SendMessageW(s.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(s.list, nullptr, TRUE);

    std::wstring text = std::to_wstring(s.shown.size()) + L" of " + std::to_wstring(s.items->size());
    SetWindowTextW(s.count, text.c_str());
}

void Accept(State& s) {
    int sel = static_cast<int>(SendMessageW(s.list, LB_GETCURSEL, 0, 0));
    if (sel < 0 || sel >= static_cast<int>(s.shown.size())) return;
    s.selected = (*s.items)[s.shown[sel]].key;
    s.ok = true;
    s.done = true;
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    State* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
            break;
        case WM_COMMAND:
            if (!s) break;
            if (LOWORD(wParam) == ID_SEARCH && HIWORD(wParam) == EN_CHANGE) {
                std::string keep;
                int sel = static_cast<int>(SendMessageW(s->list, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(s->shown.size())) keep = (*s->items)[s->shown[sel]].key;
                Refill(*s, keep);
                return 0;
            }
            if (LOWORD(wParam) == ID_LIST && HIWORD(wParam) == LBN_DBLCLK) { Accept(*s); return 0; }
            if (LOWORD(wParam) == IDOK) { Accept(*s); return 0; }
            if (LOWORD(wParam) == IDCANCEL) { s->done = true; return 0; }
            break;
        case WM_CLOSE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND Child(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
}

} // namespace

bool PickFromList(HWND owner, HINSTANCE instance, const wchar_t* title, const wchar_t* prompt,
                  const std::vector<PickItem>& items, const std::string& current, std::string& selectedKey) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DialogProc;
        wc.hInstance = instance;
        wc.lpszClassName = kClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        RegisterClassExW(&wc);
        registered = true;
    }

    State state;
    state.items = &items;

    const int cw = 560, ch = 500;
    RECT rc{0, 0, cw, ch};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT orect{};
    GetWindowRect(owner, &orect);
    state.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, title, style, orect.left + 40, orect.top + 40,
                                 rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, instance, &state);
    if (!state.hwnd) return false;

    HWND h = state.hwnd;
    Child(h, L"STATIC", prompt, SS_LEFT, 12, 12, 536, 18, 0);
    Child(h, L"STATIC", L"Search:", SS_LEFT, 12, 40, 52, 18, 0);
    state.search = Child(h, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 66, 36, 482, 24, ID_SEARCH, WS_EX_CLIENTEDGE);
    state.list = Child(h, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 12, 70, 536, 370, ID_LIST, WS_EX_CLIENTEDGE);
    state.count = Child(h, L"STATIC", L"", SS_LEFT, 12, 456, 200, 18, ID_COUNT);
    Child(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 364, 452, 84, 28, IDOK);
    Child(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 458, 452, 84, 28, IDCANCEL);

    Refill(state, current);

    EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    SetFocus(state.search);

    MSG msg;
    bool quit = false;
    while (!state.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) { quit = true; PostQuitMessage(static_cast<int>(msg.wParam)); }
            break;
        }
        // Up/Down in the search box move the list selection.
        if (msg.message == WM_KEYDOWN && msg.hwnd == state.search && (msg.wParam == VK_DOWN || msg.wParam == VK_UP)) {
            int sel = static_cast<int>(SendMessageW(state.list, LB_GETCURSEL, 0, 0));
            int count = static_cast<int>(SendMessageW(state.list, LB_GETCOUNT, 0, 0));
            sel += (msg.wParam == VK_DOWN) ? 1 : -1;
            if (sel >= 0 && sel < count) SendMessageW(state.list, LB_SETCURSEL, sel, 0);
            continue;
        }
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(owner, TRUE);
    DestroyWindow(h);
    if (!quit) SetForegroundWindow(owner);
    if (state.ok) selectedKey = state.selected;
    return state.ok;
}

} // namespace BridgeGui
