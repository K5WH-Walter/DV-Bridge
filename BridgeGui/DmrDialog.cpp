#include "DmrDialog.h"

#include <algorithm>
#include <string>

namespace BridgeGui {

namespace {

using Bridge::Dmr::Settings;

constexpr wchar_t kClassName[] = L"DVBridgeDmrDialog";
enum { ID_NETWORK = 100, ID_MASTER, ID_PORT, ID_DMRID, ID_SUFFIX, ID_PASS, ID_SLOT, ID_COLOR, ID_OPTIONS };

struct Preset {
    const wchar_t* name;
    const wchar_t* host;
    int port;
    const wchar_t* idHelp;
    const wchar_t* passHelp;
};

const Preset kPresets[] = {
    {L"TGIF", L"tgif.network", 62031, L"Usually blank (0) or 01-99.", L"Your TGIF hotspot security key."},
    {L"BrandMeister", L"3102.master.brandmeister.network", 62031,
     L"Use 01-99 for a hotspot ID separate from your radio ID.",
     L"The hotspot security password from your BrandMeister profile."},
    {L"FreeDMR", L"", 62031, L"Ask the FreeDMR master's operator.", L"The master's password for your ID."},
    {L"DMR+", L"", 62031, L"Ask the DMR+ master's operator.", L"The master's password for your ID."},
    {L"Other", L"", 62031, L"The ID the master expects.", L"The master's password for your ID."},
};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

// BrandMeister's masters (from api.brandmeister.network/v2/master, 2026-12-17); each is <id>.master.brandmeister.network.
struct BmMaster { int id; const wchar_t* place; };
const BmMaster kBmMasters[] = {
    {3102, L"United States"}, {3103, L"United States"}, {3104, L"United States"}, {3021, L"Canada"}, {3341, L"Mexico"},
    {7242, L"Brazil"}, {7301, L"Chile"}, {2022, L"Greece"}, {2041, L"Netherlands"}, {2061, L"Belgium"}, {2081, L"France"},
    {2082, L"France"}, {2141, L"Spain"}, {2162, L"Hungary"}, {2222, L"Italy"}, {2262, L"Romania"}, {2282, L"Switzerland"},
    {2302, L"Czechia"}, {2322, L"Austria"}, {2341, L"United Kingdom"}, {2382, L"Denmark"}, {2402, L"Sweden"},
    {2421, L"Norway"}, {2441, L"Finland"}, {2502, L"Russia"}, {2503, L"Russia"}, {2602, L"Poland"}, {2621, L"Germany"},
    {2622, L"Germany"}, {2682, L"Portugal"}, {2721, L"Ireland"}, {2841, L"Bulgaria"}, {2931, L"Slovenia"}, {4251, L"Israel"},
    {4501, L"South Korea"}, {4602, L"China"}, {5021, L"Malaysia"}, {5051, L"Australia"}, {5151, L"Philippines"},
    {6551, L"South Africa"},
};

std::wstring BmHost(int id) { return std::to_wstring(id) + L".master.brandmeister.network"; }

struct State {
    Settings* settings = nullptr;
    bool done = false, ok = false;
    HWND hwnd = nullptr;
    HWND network, master, port, dmrId, suffix, pass, slot, color, options, idHelp, passHelp, note;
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

// The host part of the master box ("3102.master.brandmeister.network  (United States)" -> the host).
std::wstring MasterHost(HWND combo) {
    std::wstring s = Text(combo);
    const size_t sp = s.find(L' ');
    if (sp != std::wstring::npos) s.resize(sp);
    return s;
}

void Collect(State& s, Settings& out) {
    const int sel = static_cast<int>(SendMessageW(s.network, CB_GETCURSEL, 0, 0));
    out.network = Narrow(kPresets[sel < 0 ? 0 : sel].name);
    out.master = Narrow(MasterHost(s.master));
    const int port = _wtoi(Text(s.port).c_str());
    out.port = static_cast<uint16_t>(port > 0 && port < 65536 ? port : 62031);
    out.ownerId = static_cast<uint32_t>(_wtoi(Text(s.dmrId).c_str()));
    const int suffix = _wtoi(Text(s.suffix).c_str());
    out.suffix = suffix >= 0 && suffix <= 99 ? suffix : 0;
    out.password = Narrow(Text(s.pass));
    out.slot = static_cast<int>(SendMessageW(s.slot, CB_GETCURSEL, 0, 0)) == 0 ? 1 : 2;
    const int color = _wtoi(Text(s.color).c_str());
    out.colorCode = color >= 0 && color <= 15 ? color : 1;
    out.options = Narrow(Text(s.options));
}

bool IsKnownHost(const std::wstring& host) {
    if (host.empty()) return true;
    for (const Preset& q : kPresets) {
        if (host == q.host) return true;
    }
    for (const BmMaster& m : kBmMasters) {
        if (host == BmHost(m.id)) return true;
    }
    return false;
}

void ApplyPreset(State& s, bool fillHost) {
    const int sel = static_cast<int>(SendMessageW(s.network, CB_GETCURSEL, 0, 0));
    if (sel < 0) return;
    const Preset& p = kPresets[sel];

    // The master list: every BrandMeister master for BrandMeister, just the one for TGIF, none otherwise.
    const std::wstring typedMaster = Text(s.master); // CB_RESETCONTENT also clears the edit part
    SendMessageW(s.master, CB_RESETCONTENT, 0, 0);
    SetWindowTextW(s.master, typedMaster.c_str());
    if (std::wstring(p.name) == L"BrandMeister") {
        for (const BmMaster& m : kBmMasters) {
            const std::wstring item = BmHost(m.id) + L"  (" + m.place + L")";
            SendMessageW(s.master, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
        }
    } else if (p.host[0]) {
        SendMessageW(s.master, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.host));
    }

    if (fillHost) {
        // A host that came from a preset is replaced by the new preset's; one typed by hand is left alone.
        const std::wstring current = MasterHost(s.master);
        if (IsKnownHost(current) && !(std::wstring(p.name) == L"BrandMeister" && current.find(L".master.brandmeister.network") != std::wstring::npos)) {
            SetWindowTextW(s.master, p.host);
        }
        SetWindowTextW(s.port, std::to_wstring(p.port).c_str());
    }
    const std::wstring name = p.name;
    if (name == L"BrandMeister") {
        SetWindowTextW(s.note, L"Note: BrandMeister accepts this only from stations with a radio and wants software bridges to use "
                               L"Open Bridge, so DV-Bridge may be refused. Pick the nearest master.");
    } else if (name == L"TGIF") {
        SetWindowTextW(s.note, L"TGIF: server tgif.network, port 62031. Log in with your DMR ID and the hotspot security key from your TGIF account.");
    } else {
        SetWindowTextW(s.note, L"Enter the master server and port that your network's operator gave you.");
    }
    SetWindowTextW(s.idHelp, p.idHelp);
    SetWindowTextW(s.passHelp, p.passHelp);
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
                case ID_NETWORK:
                    if (HIWORD(wParam) == CBN_SELCHANGE) ApplyPreset(*s, true);
                    return 0;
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

bool EditDmrSettings(HWND owner, HINSTANCE instance, Settings& settings) {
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
    const int cw = 540, ch = 454;
    RECT rc{0, 0, cw, ch};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT orect{};
    GetWindowRect(owner, &orect);
    st.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"DMR settings", style, orect.left + 50, orect.top + 50,
                              rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, instance, &st);
    if (!st.hwnd) return false;
    HWND h = st.hwnd;
    const DWORD edit = WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL;

    Child(h, L"BUTTON", L"DMR network", BS_GROUPBOX, 10, 8, 520, 130, 0);
    Child(h, L"STATIC", L"Network:", SS_LEFT, 24, 36, 80, 18, 0);
    st.network = Child(h, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 110, 32, 150, 200, ID_NETWORK);
    int sel = 0;
    for (int i = 0; i < kPresetCount; ++i) {
        SendMessageW(st.network, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kPresets[i].name));
        if (Wide(settings.network) == kPresets[i].name) sel = i;
    }
    SendMessageW(st.network, CB_SETCURSEL, sel, 0);
    Child(h, L"STATIC", L"Master server:", SS_LEFT, 24, 68, 80, 18, 0);
    st.master = Child(h, L"COMBOBOX", Wide(settings.master).c_str(), CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
                      110, 64, 270, 300, ID_MASTER);
    SetWindowTextW(st.master, Wide(settings.master).c_str()); // a combo does not take its edit text from the create call
    Child(h, L"STATIC", L"Port:", SS_LEFT, 392, 68, 34, 18, 0);
    st.port = Child(h, L"EDIT", std::to_wstring(settings.port).c_str(), edit | ES_NUMBER, 430, 64, 70, 24, ID_PORT, WS_EX_CLIENTEDGE);
    st.note = Child(h, L"STATIC", L"", SS_LEFT, 24, 94, 492, 34, 0);

    Child(h, L"BUTTON", L"Your login", BS_GROUPBOX, 10, 144, 520, 128, 0);
    Child(h, L"STATIC", L"DMR ID:", SS_LEFT, 24, 172, 80, 18, 0);
    st.dmrId = Child(h, L"EDIT", settings.ownerId ? std::to_wstring(settings.ownerId).c_str() : L"", edit | ES_NUMBER, 110, 168, 110, 24, ID_DMRID, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Hotspot suffix:", SS_LEFT, 236, 172, 90, 18, 0);
    st.suffix = Child(h, L"EDIT", std::to_wstring(settings.suffix).c_str(), edit | ES_NUMBER, 330, 168, 40, 24, ID_SUFFIX, WS_EX_CLIENTEDGE);
    SendMessageW(st.suffix, EM_SETLIMITTEXT, 2, 0);
    st.idHelp = Child(h, L"STATIC", L"", SS_LEFT, 24, 198, 490, 18, 0);
    Child(h, L"STATIC", L"Password:", SS_LEFT, 24, 228, 80, 18, 0);
    st.pass = Child(h, L"EDIT", Wide(settings.password).c_str(), edit | ES_PASSWORD, 110, 224, 200, 24, ID_PASS, WS_EX_CLIENTEDGE);
    st.passHelp = Child(h, L"STATIC", L"", SS_LEFT, 24, 252, 490, 18, 0);

    Child(h, L"BUTTON", L"Link", BS_GROUPBOX, 10, 278, 520, 90, 0);
    Child(h, L"STATIC", L"Time slot:", SS_LEFT, 24, 306, 70, 18, 0);
    st.slot = Child(h, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 100, 302, 60, 100, ID_SLOT);
    SendMessageW(st.slot, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1"));
    SendMessageW(st.slot, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2"));
    SendMessageW(st.slot, CB_SETCURSEL, settings.slot == 1 ? 0 : 1, 0);
    Child(h, L"STATIC", L"Colour code:", SS_LEFT, 180, 306, 80, 18, 0);
    st.color = Child(h, L"EDIT", std::to_wstring(settings.colorCode).c_str(), edit | ES_NUMBER, 266, 302, 40, 24, ID_COLOR, WS_EX_CLIENTEDGE);
    Child(h, L"STATIC", L"Options:", SS_LEFT, 24, 338, 70, 18, 0);
    st.options = Child(h, L"EDIT", Wide(settings.options).c_str(), edit, 100, 334, 410, 24, ID_OPTIONS, WS_EX_CLIENTEDGE);

    Child(h, L"STATIC", L"Hotspot-style link: slot 2 is what a simplex hotspot uses. The talkgroup is chosen on the main window; "
                        L"on BrandMeister, transmitting to a talkgroup also subscribes you to it for a while.", SS_LEFT, 12, 374, 516, 34, 0);
    Child(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 342, 418, 90, 28, IDOK);
    Child(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 440, 418, 90, 28, IDCANCEL);
    ApplyPreset(st, settings.master.empty()); // a fresh setup gets the preset's master filled in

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
