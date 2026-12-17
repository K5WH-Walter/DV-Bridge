#include "EchoLinkDialog.h"

#include <string>

#include "../BridgeCore/EchoLink/EchoLinkDirectory.h"

namespace BridgeGui {

namespace {

using Bridge::EchoLink::Settings;

constexpr wchar_t kClassName[] = L"DVBridgeEchoLinkDialog";
enum {
    ID_CALL = 100, ID_PASS, ID_DESC, ID_TEST, ID_INCOMING, ID_ALLOWED, ID_PROXY, ID_PHOST, ID_PPORT, ID_PPASS, ID_RESULT
};

struct State {
    Settings* settings = nullptr;
    bool done = false, ok = false;
    HWND hwnd = nullptr;
    HWND call, pass, desc, incoming, allowed, proxy, phost, pport, ppass, result;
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

void UpdateEnable(State& s) {
    bool incoming = Checked(s.incoming);
    EnableWindow(s.allowed, incoming);
    bool proxy = Checked(s.proxy);
    EnableWindow(s.phost, proxy);
    EnableWindow(s.pport, proxy);
    EnableWindow(s.ppass, proxy);
}

void Collect(State& s, Settings& out) {
    out.callsign = Narrow(Text(s.call));
    for (char& c : out.callsign) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    out.password = Narrow(Text(s.pass));
    out.description = Narrow(Text(s.desc));
    if (out.description.size() > 27) out.description.resize(27);
    out.allowIncoming = Checked(s.incoming);
    out.allowedCallers = Narrow(Text(s.allowed));
    out.useProxy = Checked(s.proxy);
    out.proxyHost = Narrow(Text(s.phost));
    int port = _wtoi(Text(s.pport).c_str());
    out.proxyPort = static_cast<uint16_t>(port > 0 && port < 65536 ? port : 8100);
    out.proxyPassword = Narrow(Text(s.ppass));
}

void TestLogin(State& s) {
    Settings test = *s.settings;
    Collect(s, test);
    if (test.callsign.empty() || test.password.empty()) {
        SetWindowTextW(s.result, L"Enter the callsign and password first.");
        return;
    }
    SetWindowTextW(s.result, L"Testing the login...");
    UpdateWindow(s.result);
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    // (The proxy is not used for this quick test: it checks the callsign and password only.)
    auto exchange = Bridge::EchoLink::Directory::DirectExchange();
    auto r = Bridge::EchoLink::Directory::Login(test, Bridge::EchoLink::Presence::Online, exchange, 10000);
    if (r.ok) Bridge::EchoLink::Directory::Login(test, Bridge::EchoLink::Presence::Offline, exchange, 4000);
    SetCursor(old);
    SetWindowTextW(s.result, r.ok ? L"Login OK - the callsign and password are accepted." : (L"Login failed: " + Wide(r.message)).c_str());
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
                case ID_INCOMING:
                case ID_PROXY: UpdateEnable(*s); return 0;
                case ID_TEST: TestLogin(*s); return 0;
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

bool EditEchoLinkSettings(HWND owner, HINSTANCE instance, Settings& settings) {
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
    const int cw = 520, ch = 450;
    RECT rc{0, 0, cw, ch};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT orect{};
    GetWindowRect(owner, &orect);
    st.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"EchoLink settings", style, orect.left + 50, orect.top + 50,
                              rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, instance, &st);
    if (!st.hwnd) return false;
    HWND h = st.hwnd;
    const DWORD edit = WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL;

    Child(h, L"BUTTON", L"EchoLink login", BS_GROUPBOX, 10, 8, 500, 138, 0);
    Child(h, L"STATIC", L"Callsign:", SS_LEFT, 24, 34, 80, 18, 0);
    st.call = Child(h, L"EDIT", Wide(settings.callsign).c_str(), edit, 110, 30, 150, 24, ID_CALL, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"(a \"-L\" login, e.g. K5WH-L, is best for a link)", SS_LEFT, 270, 34, 230, 18, 0);
    Child(h, L"STATIC", L"Password:", SS_LEFT, 24, 66, 80, 18, 0);
    st.pass = Child(h, L"EDIT", Wide(settings.password).c_str(), edit | ES_PASSWORD, 110, 62, 150, 24, ID_PASS, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Description:", SS_LEFT, 24, 98, 80, 18, 0);
    st.desc = Child(h, L"EDIT", Wide(settings.description).c_str(), edit, 110, 94, 250, 24, ID_DESC, WS_EX_CLIENTEDGE);
    Child(h, L"BUTTON", L"Test login", BS_PUSHBUTTON | WS_TABSTOP, 380, 92, 110, 26, ID_TEST);
    st.result = Child(h, L"STATIC", L"", SS_LEFT, 24, 122, 470, 18, ID_RESULT);

    Child(h, L"BUTTON", L"Incoming connections", BS_GROUPBOX, 10, 154, 500, 84, 0);
    st.incoming = Child(h, L"BUTTON", L"Let other EchoLink stations connect to this bridge", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 176, 400, 20, ID_INCOMING);
    Child(h, L"STATIC", L"Only these callsigns (blank = any station in the directory):", SS_LEFT, 40, 200, 300, 18, 0);
    st.allowed = Child(h, L"EDIT", Wide(settings.allowedCallers).c_str(), edit, 40, 212, 450, 22, ID_ALLOWED, WS_EX_CLIENTEDGE);

    Child(h, L"BUTTON", L"EchoLink proxy", BS_GROUPBOX, 10, 246, 500, 118, 0);
    st.proxy = Child(h, L"BUTTON", L"Connect through an EchoLink proxy (if UDP 5198/5199 cannot be opened)", BS_AUTOCHECKBOX | WS_TABSTOP, 24, 268, 470, 20, ID_PROXY);
    Child(h, L"STATIC", L"Proxy host:", SS_LEFT, 40, 300, 70, 18, 0);
    st.phost = Child(h, L"EDIT", Wide(settings.proxyHost).c_str(), edit, 116, 296, 200, 24, ID_PHOST, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Port:", SS_LEFT, 330, 300, 34, 18, 0);
    st.pport = Child(h, L"EDIT", std::to_wstring(settings.proxyPort).c_str(), edit, 366, 296, 60, 24, ID_PPORT, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Password:", SS_LEFT, 40, 332, 70, 18, 0);
    st.ppass = Child(h, L"EDIT", Wide(settings.proxyPassword).c_str(), edit | ES_PASSWORD, 116, 328, 200, 24, ID_PPASS, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"(blank for a public proxy)", SS_LEFT, 326, 332, 170, 18, 0);

    Child(h, L"STATIC", L"For incoming connections without a proxy, forward UDP ports 5198 and 5199 to this PC.", SS_LEFT, 12, 376, 496, 18, 0);
    Child(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 322, 408, 90, 28, IDOK);
    Child(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 420, 408, 90, 28, IDCANCEL);

    SendMessageW(st.incoming, BM_SETCHECK, settings.allowIncoming ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(st.proxy, BM_SETCHECK, settings.useProxy ? BST_CHECKED : BST_UNCHECKED, 0);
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
