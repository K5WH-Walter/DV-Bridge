#include "AllStarDialog.h"

#include <algorithm>
#include <string>

#include "../BridgeCore/AllStar/AllStarDirectory.h"

namespace BridgeGui {

namespace {

using Bridge::AllStar::Settings;

constexpr wchar_t kClassName[] = L"DVBridgeAllStarDialog";
enum { ID_NODE = 100, ID_CALL, ID_PASS, ID_REGISTER, ID_PORT, ID_TEST, ID_RESULT };

struct State {
    Settings* settings = nullptr;
    bool done = false, ok = false;
    HWND hwnd = nullptr;
    HWND node, call, pass, reg, port, result;
};

std::wstring Text(HWND w) {
    int n = GetWindowTextLengthW(w);
    std::wstring s(n, L'\0');
    if (n) GetWindowTextW(w, s.data(), n + 1);
    return s;
}
std::string Narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s.push_back(c < 128 ? static_cast<char>(c) : '?');
    return s;
}
std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
bool Checked(HWND w) { return SendMessageW(w, BM_GETCHECK, 0, 0) == BST_CHECKED; }

void Collect(State& s, Settings& out) {
    out.node = Narrow(Text(s.node));
    out.node.erase(std::remove_if(out.node.begin(), out.node.end(), [](char c) { return c < '0' || c > '9'; }), out.node.end());
    out.callsign = Narrow(Text(s.call));
    for (char& c : out.callsign) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    out.password = Narrow(Text(s.pass));
    out.register_ = Checked(s.reg);
    int port = _wtoi(Text(s.port).c_str());
    out.localPort = static_cast<uint16_t>(port > 0 && port < 65536 ? port : 4569);
}

void UpdateEnable(State& s) { EnableWindow(s.pass, Checked(s.reg)); }

void TestRegistration(State& s) {
    Settings test = *s.settings;
    Collect(s, test);
    if (test.node.empty() || test.password.empty()) {
        SetWindowTextW(s.result, L"Enter the node number and password first.");
        return;
    }
    SetWindowTextW(s.result, L"Contacting AllStarLink...");
    UpdateWindow(s.result);
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    auto r = Bridge::AllStar::Directory::Register(test);
    SetCursor(old);
    if (r.ok) {
        SetWindowTextW(s.result, (L"Registered OK" + (r.perceivedIp.empty() ? std::wstring() : L" - AllStarLink sees you as " + Wide(r.perceivedIp)) + L".").c_str());
    } else {
        SetWindowTextW(s.result, (L"Registration failed: " + Wide(r.message)).c_str());
    }
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    State* s = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
            break;
        case WM_COMMAND:
            if (!s) break;
            switch (LOWORD(wParam)) {
                case ID_REGISTER: UpdateEnable(*s); return 0;
                case ID_TEST: TestRegistration(*s); return 0;
                case IDOK: Collect(*s, *s->settings); s->ok = true; s->done = true; return 0;
                case IDCANCEL: s->done = true; return 0;
            }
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

bool EditAllStarSettings(HWND owner, HINSTANCE instance, Settings& settings) {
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

    State st;
    st.settings = &settings;
    const int cw = 520, ch = 330;
    RECT rc{0, 0, cw, ch};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT orect{};
    GetWindowRect(owner, &orect);
    st.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"AllStar settings", style, orect.left + 50, orect.top + 50,
                              rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, instance, &st);
    if (!st.hwnd) return false;
    HWND h = st.hwnd;
    const DWORD edit = WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL;

    Child(h, L"BUTTON", L"Your AllStar node", BS_GROUPBOX, 10, 8, 500, 214, 0);
    Child(h, L"STATIC", L"Node number:", SS_LEFT, 24, 36, 90, 18, 0);
    st.node = Child(h, L"EDIT", Wide(settings.node).c_str(), edit | ES_NUMBER, 120, 32, 120, 24, ID_NODE, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Your own AllStarLink node (free at allstarlink.org).", SS_LEFT, 252, 36, 250, 18, 0);
    Child(h, L"STATIC", L"Callsign:", SS_LEFT, 24, 68, 90, 18, 0);
    st.call = Child(h, L"EDIT", Wide(settings.callsign).c_str(), edit, 120, 64, 120, 24, ID_CALL, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Shown to the node you link to.", SS_LEFT, 252, 68, 250, 18, 0);

    st.reg = Child(h, L"BUTTON", L"Register this node with AllStarLink (so other nodes can find it)", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 104, 470, 20, ID_REGISTER);
    Child(h, L"STATIC", L"Node password:", SS_LEFT, 40, 136, 90, 18, 0);
    st.pass = Child(h, L"EDIT", Wide(settings.password).c_str(), edit | ES_PASSWORD, 136, 132, 160, 24, ID_PASS, WS_EX_CLIENTEDGE);
    Child(h, L"BUTTON", L"Test registration", BS_PUSHBUTTON | WS_TABSTOP, 312, 130, 130, 26, ID_TEST);
    Child(h, L"STATIC", L"UDP port:", SS_LEFT, 40, 170, 90, 18, 0);
    st.port = Child(h, L"EDIT", std::to_wstring(settings.localPort).c_str(), edit | ES_NUMBER, 136, 166, 70, 24, ID_PORT, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"(4569 is standard)", SS_LEFT, 216, 170, 200, 18, 0);
    st.result = Child(h, L"STATIC", L"", SS_LEFT, 24, 196, 470, 20, ID_RESULT);

    Child(h, L"STATIC", L"Linking out to another node needs only your node number. The password is used only to register.", SS_LEFT, 12, 232, 496, 34, 0);
    Child(h, L"STATIC", L"Registration works through any firewall; for others to connect in, forward UDP 4569 to this PC.", SS_LEFT, 12, 262, 496, 18, 0);
    Child(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 322, 290, 90, 28, IDOK);
    Child(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 420, 290, 90, 28, IDCANCEL);

    SendMessageW(st.reg, BM_SETCHECK, settings.register_ ? BST_CHECKED : BST_UNCHECKED, 0);
    UpdateEnable(st);

    EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    bool quit = false;
    while (!st.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) { quit = true; PostQuitMessage(static_cast<int>(msg.wParam)); }
            break;
        }
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(h);
    if (!quit) SetForegroundWindow(owner);
    return st.ok;
}

} // namespace BridgeGui
