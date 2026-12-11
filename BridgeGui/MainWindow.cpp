#include "MainWindow.h"

#include <commctrl.h>
#include <shellapi.h>

#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/DStar/DExtraClient.h"
#include "Version.h"
#include "resource.h"

#pragma comment(lib, "comctl32.lib")

namespace BridgeGui {

namespace {
constexpr wchar_t kWindowClassName[] = L"DStarYSFBridgeMainWindow";
constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_STATE = WM_APP + 2;
constexpr UINT WM_APP_M17_LIST = WM_APP + 3;

MainWindow* g_activeWindowForLogSink = nullptr;

const wchar_t* StateName(Bridge::BridgeState state) {
    switch (state) {
        case Bridge::BridgeState::Idle: return L"Idle";
        case Bridge::BridgeState::DStarLinking: return L"D-Star linking...";
        case Bridge::BridgeState::DStarLinked: return L"D-Star linked";
        case Bridge::BridgeState::YsfLinking: return L"YSF linking...";
        case Bridge::BridgeState::YsfLinked: return L"YSF linked";
        case Bridge::BridgeState::M17Linking: return L"M17 linking...";
        case Bridge::BridgeState::BridgeActive: return L"Active (idle)";
        case Bridge::BridgeState::TxFromDStar: return L"Relaying from D-Star";
        case Bridge::BridgeState::TxFromYsf: return L"Relaying from YSF";
        case Bridge::BridgeState::TxFromM17: return L"Relaying from M17";
        case Bridge::BridgeState::Error: return L"Error";
    }
    return L"Unknown";
}
} // namespace

bool MainWindow::Create(HINSTANCE hInstance, int nCmdShow) {
    m_hInstance = hInstance;

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_LINK_CLASS};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInstance;
    wc.lpszClassName = kWindowClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(0, kWindowClassName, L"DV-Bridge v" DVB_VERSION_WSTRING L"  -  D-Star / YSF / M17  -  K5WH",
                              WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 740, 640, nullptr, nullptr, hInstance, this);
    if (m_hwnd == nullptr) {
        return false;
    }

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    return true;
}

int MainWindow::RunMessageLoop() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK MainWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self != nullptr) {
        return self->WndProc(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateControls(hwnd, m_hInstance);
            LoadConfig();
            // Refresh the M17 reflector list in the background; the combo is rebuilt when it lands.
            {
                HWND self = hwnd;
                std::thread([self] {
                    if (Bridge::M17::ReflectorList::Refresh()) {
                        PostMessageW(self, WM_APP_M17_LIST, 0, 0);
                    }
                }).detach();
            }
            g_activeWindowForLogSink = this;
            Bridge::Logger::Instance().SetSink([](Bridge::LogLevel level, const std::wstring& message) {
                if (g_activeWindowForLogSink == nullptr) return;
                auto* heapMessage = new std::wstring(message);
                PostMessageW(g_activeWindowForLogSink->m_hwnd, WM_APP_LOG, static_cast<WPARAM>(level),
                             reinterpret_cast<LPARAM>(heapMessage));
            });
            Bridge::Logger::Instance().Info(L"DV-Bridge v" DVB_VERSION_WSTRING L" by K5WH  -  questions: www.k5wh.net/zoom");
            return 0;

        case WM_APP_LOG: {
            auto* heapMessage = reinterpret_cast<std::wstring*>(lParam);
            const wchar_t* prefix = L"[INFO] ";
            if (static_cast<Bridge::LogLevel>(wParam) == Bridge::LogLevel::Warning) prefix = L"[WARN] ";
            if (static_cast<Bridge::LogLevel>(wParam) == Bridge::LogLevel::Error) prefix = L"[ERROR] ";
            AppendLogFromGuiThread(prefix + *heapMessage);
            delete heapMessage;
            return 0;
        }

        case WM_APP_STATE:
            UpdateStatusLabel(static_cast<Bridge::BridgeState>(wParam));
            return 0;

        case WM_APP_M17_LIST:
            PopulateM17Reflectors(SelectedM17ReflectorName());
            return 0;

        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->idFrom == IDC_CONTACT_LINK && (header->code == NM_CLICK || header->code == NM_RETURN)) {
                ShellExecuteW(hwnd, L"open", L"" DVB_CONTACT_URL, nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            break;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_CONNECT_BUTTON) {
                OnConnectClicked();
            } else if (LOWORD(wParam) == IDC_DISCONNECT_BUTTON) {
                OnDisconnectClicked();
            }
            return 0;

        case WM_SIZE: {
            int width = LOWORD(lParam);
            int height = HIWORD(lParam);
            constexpr int kLogTop = 330;
            constexpr int kMargin = 10;
            if (width > 2 * kMargin && height > kLogTop + kMargin) {
                m_logView.Resize(kMargin, kLogTop, width - 2 * kMargin, height - kLogTop - kMargin);
            }
            return 0;
        }

        case WM_DESTROY:
            OnDestroy();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void MainWindow::CreateControls(HWND hwnd, HINSTANCE hInstance) {
    auto label = [&](const wchar_t* text, int x, int y, int w, int h, int id) {
        CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, h, hwnd,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance, nullptr);
    };
    auto edit = [&](int x, int y, int w, int h, int id) {
        return CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                                x, y, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance,
                                nullptr);
    };
    auto radio = [&](const wchar_t* text, int x, int y, int w, int h, int id, bool firstInGroup) {
        DWORD style = WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | (firstInGroup ? WS_GROUP : 0);
        return CreateWindowExW(0, L"BUTTON", text, style, x, y, w, h, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance, nullptr);
    };
    auto groupBox = [&](const wchar_t* text, int x, int y, int w, int h, int id) {
        CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_GROUPBOX, x, y, w, h, hwnd,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance, nullptr);
    };
    auto button = [&](const wchar_t* text, int x, int y, int w, int h, int id) {
        return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, x, y, w, h, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance, nullptr);
    };

    label(L"Dongle COM Port:", 10, 12, 120, 18, IDC_COMPORT_LABEL);
    m_comPortEdit = edit(140, 10, 140, 22, IDC_COMPORT_EDIT);

    label(L"Our Callsign:", 295, 12, 90, 18, IDC_CALLSIGN_LABEL);
    m_callsignEdit = edit(390, 10, 90, 22, IDC_CALLSIGN_EDIT);

    m_mode1Check = CreateWindowExW(0, L"BUTTON", L"YSF Mode 1 (DN) vocoder", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                    495, 10, 215, 22, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_MODE1_CHECK)),
                                    hInstance, nullptr);

    auto checkbox = [&](const wchar_t* text, int x, int y, int w, int h, int id) {
        return CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, x, y, w, h, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance, nullptr);
    };
    auto combo = [&](int x, int y, int w, int dropHeight, int id) {
        return CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, x, y, w,
                                dropHeight, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance,
                                nullptr);
    };

    // --- D-Star ---
    groupBox(L"D-Star", 10, 42, 700, 82, IDC_DSTAR_GROUP);
    m_dstarEnableCheck = checkbox(L"Enabled", 20, 60, 70, 20, IDC_DSTAR_ENABLE_CHECK);
    m_dstarProtocolDExtra = radio(L"DExtra (XRF)", 110, 60, 110, 20, IDC_DSTAR_PROTOCOL_DEXTRA, true);
    m_dstarProtocolDcs = radio(L"DCS", 230, 60, 60, 20, IDC_DSTAR_PROTOCOL_DCS, false);
    m_dstarProtocolRef = radio(L"REF/DPlus", 300, 60, 90, 20, IDC_DSTAR_PROTOCOL_REF, false);
    m_dstarProtocolXlx = radio(L"XLX", 400, 60, 60, 20, IDC_DSTAR_PROTOCOL_XLX, false);
    SendMessageW(m_dstarProtocolDExtra, BM_SETCHECK, BST_CHECKED, 0);

    label(L"Reflector Host:", 20, 94, 100, 18, IDC_DSTAR_HOST_LABEL);
    m_dstarHostEdit = edit(130, 92, 200, 22, IDC_DSTAR_HOST_EDIT);
    label(L"Module:", 350, 94, 55, 18, IDC_DSTAR_MODULE_LABEL);
    m_dstarModuleEdit = edit(410, 92, 30, 22, IDC_DSTAR_MODULE_EDIT);
    label(L"Gain to D-Star (dB):", 450, 94, 150, 18, IDC_GAIN_DSTAR_LABEL);
    m_gainDStarEdit = edit(610, 92, 50, 22, IDC_GAIN_DSTAR_EDIT);

    // --- YSF ---
    groupBox(L"YSF", 10, 130, 700, 56, IDC_YSF_GROUP);
    m_ysfEnableCheck = checkbox(L"Enabled", 20, 152, 70, 20, IDC_YSF_ENABLE_CHECK);
    label(L"Reflector Host:", 110, 154, 110, 18, IDC_YSF_HOST_LABEL);
    m_ysfHostEdit = edit(225, 152, 205, 22, IDC_YSF_HOST_EDIT);
    label(L"Gain to YSF (dB):", 450, 154, 150, 18, IDC_GAIN_YSF_LABEL);
    m_gainYsfEdit = edit(610, 152, 50, 22, IDC_GAIN_YSF_EDIT);

    // --- M17 ---
    groupBox(L"M17", 10, 192, 700, 56, IDC_M17_GROUP);
    m_m17EnableCheck = checkbox(L"Enabled", 20, 214, 70, 20, IDC_M17_ENABLE_CHECK);
    label(L"Reflector:", 110, 216, 60, 18, IDC_M17_REFLECTOR_LABEL);
    m_m17ReflectorCombo = combo(175, 212, 135, 300, IDC_M17_REFLECTOR_COMBO);
    label(L"Module:", 320, 216, 50, 18, IDC_M17_MODULE_LABEL);
    m_m17ModuleCombo = combo(375, 212, 50, 300, IDC_M17_MODULE_COMBO);
    for (wchar_t ch = L'A'; ch <= L'Z'; ++ch) {
        wchar_t text[2] = {ch, 0};
        SendMessageW(m_m17ModuleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    }
    SendMessageW(m_m17ModuleCombo, CB_SETCURSEL, 0, 0);
    label(L"Gain to M17 (dB):", 450, 216, 150, 18, IDC_GAIN_M17_LABEL);
    m_gainM17Edit = edit(610, 212, 50, 22, IDC_GAIN_M17_EDIT);

    m_connectButton = button(L"Connect", 10, 258, 100, 28, IDC_CONNECT_BUTTON);
    m_disconnectButton = button(L"Disconnect", 120, 258, 100, 28, IDC_DISCONNECT_BUTTON);
    EnableWindow(m_disconnectButton, FALSE);

    // Identity + help link, pinned bottom-right of the control area (same idea as FlexDV).
    {
        HWND byLine = CreateWindowExW(0, L"STATIC", L"DV-Bridge v" DVB_VERSION_WSTRING L"  by K5WH",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT, 470, 256, 240, 18, hwnd,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONTACT_LABEL)), hInstance,
                                       nullptr);
        LOGFONTW lf{};
        if (GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf)) {
            lf.lfWeight = FW_BOLD;
            m_boldFont = CreateFontIndirectW(&lf);
            if (m_boldFont) SendMessageW(byLine, WM_SETFONT, reinterpret_cast<WPARAM>(m_boldFont), TRUE);
        }
        HWND link = CreateWindowExW(0, WC_LINK,
                                     L"questions: <a href=\"" L"" DVB_CONTACT_URL L"\">www.k5wh.net/zoom</a>",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP, 470, 276, 240, 18, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONTACT_LINK)), hInstance,
                                     nullptr);
        (void)link;
    }

    m_statusStatic = CreateWindowExW(0, L"STATIC", L"Status: Idle", WS_CHILD | WS_VISIBLE | SS_LEFT, 240, 264, 220,
                                      20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS_STATIC)),
                                      hInstance, nullptr);

    m_logView.Create(hwnd, hInstance, 10, 298, 700, 250, IDC_LOG_VIEW);
}

void MainWindow::PopulateM17Reflectors(const std::wstring& select) {
    m_m17Reflectors = Bridge::M17::ReflectorList::Load();
    SendMessageW(m_m17ReflectorCombo, CB_RESETCONTENT, 0, 0);
    int selectedIndex = -1;
    for (size_t i = 0; i < m_m17Reflectors.size(); ++i) {
        std::wstring name(m_m17Reflectors[i].name.begin(), m_m17Reflectors[i].name.end());
        SendMessageW(m_m17ReflectorCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        if (name == select) selectedIndex = static_cast<int>(i);
    }
    if (selectedIndex < 0) {
        std::string def = Bridge::M17::ReflectorList::DefaultReflector().name;
        for (size_t i = 0; i < m_m17Reflectors.size(); ++i) {
            if (m_m17Reflectors[i].name == def) selectedIndex = static_cast<int>(i);
        }
    }
    if (selectedIndex < 0 && !m_m17Reflectors.empty()) selectedIndex = 0;
    SendMessageW(m_m17ReflectorCombo, CB_SETCURSEL, selectedIndex, 0);
}

std::wstring MainWindow::SelectedM17ReflectorName() const {
    int index = static_cast<int>(SendMessageW(m_m17ReflectorCombo, CB_GETCURSEL, 0, 0));
    if (index < 0 || index >= static_cast<int>(m_m17Reflectors.size())) return L"";
    const std::string& name = m_m17Reflectors[index].name;
    return std::wstring(name.begin(), name.end());
}

std::wstring MainWindow::GetEditText(HWND edit) const {
    int len = GetWindowTextLengthW(edit);
    std::wstring result(len, L'\0');
    if (len > 0) {
        GetWindowTextW(edit, result.data(), len + 1);
    }
    return result;
}

void MainWindow::SetEditText(HWND edit, const std::wstring& text) const {
    SetWindowTextW(edit, text.c_str());
}

void MainWindow::LoadConfig() {
    m_config = std::make_unique<Bridge::IniConfig>(Bridge::IniConfig::DefaultPath());
    SetEditText(m_comPortEdit, m_config->GetString(L"Dongle", L"ComPort", L"COM27"));
    SetEditText(m_callsignEdit, m_config->GetString(L"Bridge", L"Callsign", L""));
    SetEditText(m_dstarHostEdit, m_config->GetString(L"DStar", L"Host", L""));
    SetEditText(m_dstarModuleEdit, m_config->GetString(L"DStar", L"Module", L"C"));
    SetEditText(m_ysfHostEdit, m_config->GetString(L"Ysf", L"Host", L""));
    SetEditText(m_gainDStarEdit, m_config->GetString(L"Audio", L"GainToDStarDb", L"6"));
    SetEditText(m_gainYsfEdit, m_config->GetString(L"Audio", L"GainToYsfDb", L"0"));
    SetEditText(m_gainM17Edit, m_config->GetString(L"Audio", L"GainToM17Db", L"0"));
    auto setCheck = [&](HWND box, bool on) { SendMessageW(box, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); };
    setCheck(m_dstarEnableCheck, m_config->GetInt(L"Bridge", L"DStarEnabled", 1) != 0);
    setCheck(m_ysfEnableCheck, m_config->GetInt(L"Bridge", L"YsfEnabled", 1) != 0);
    setCheck(m_m17EnableCheck, m_config->GetInt(L"Bridge", L"M17Enabled", 1) != 0);
    PopulateM17Reflectors(m_config->GetString(L"M17", L"Reflector", L"M17-555"));
    std::wstring m17Module = m_config->GetString(L"M17", L"Module", L"A");
    if (!m17Module.empty() && m17Module[0] >= L'A' && m17Module[0] <= L'Z') {
        SendMessageW(m_m17ModuleCombo, CB_SETCURSEL, m17Module[0] - L'A', 0);
    }
    SendMessageW(m_mode1Check, BM_SETCHECK, m_config->GetInt(L"Dongle", L"Mode1Vocoder", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
}

void MainWindow::SaveConfig() {
    if (!m_config) return;
    m_config->SetString(L"Dongle", L"ComPort", GetEditText(m_comPortEdit));
    m_config->SetString(L"Bridge", L"Callsign", GetEditText(m_callsignEdit));
    m_config->SetString(L"DStar", L"Host", GetEditText(m_dstarHostEdit));
    m_config->SetString(L"DStar", L"Module", GetEditText(m_dstarModuleEdit));
    m_config->SetString(L"Ysf", L"Host", GetEditText(m_ysfHostEdit));
    m_config->SetString(L"Audio", L"GainToDStarDb", GetEditText(m_gainDStarEdit));
    m_config->SetString(L"Audio", L"GainToYsfDb", GetEditText(m_gainYsfEdit));
    m_config->SetString(L"Audio", L"GainToM17Db", GetEditText(m_gainM17Edit));
    auto isChecked = [&](HWND box) { return SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0; };
    m_config->SetInt(L"Bridge", L"DStarEnabled", isChecked(m_dstarEnableCheck));
    m_config->SetInt(L"Bridge", L"YsfEnabled", isChecked(m_ysfEnableCheck));
    m_config->SetInt(L"Bridge", L"M17Enabled", isChecked(m_m17EnableCheck));
    m_config->SetString(L"M17", L"Reflector", SelectedM17ReflectorName());
    {
        int module = static_cast<int>(SendMessageW(m_m17ModuleCombo, CB_GETCURSEL, 0, 0));
        std::wstring moduleText(1, static_cast<wchar_t>(L'A' + (module < 0 ? 0 : module)));
        m_config->SetString(L"M17", L"Module", moduleText);
    }
    m_config->SetInt(L"Dongle", L"Mode1Vocoder", SendMessageW(m_mode1Check, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
}

void MainWindow::AppendLogFromGuiThread(const std::wstring& line) {
    m_logView.AppendLine(line);
}

void MainWindow::UpdateStatusLabel(Bridge::BridgeState state) {
    std::wstring text = L"Status: ";
    text += StateName(state);
    SetWindowTextW(m_statusStatic, text.c_str());
}

void MainWindow::OnConnectClicked() {
    if (m_running.load()) {
        return;
    }

    auto isChecked = [&](HWND box) { return SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED; };
    const bool dstarOn = isChecked(m_dstarEnableCheck);
    const bool ysfOn = isChecked(m_ysfEnableCheck);
    const bool m17On = isChecked(m_m17EnableCheck);

    if ((dstarOn ? 1 : 0) + (ysfOn ? 1 : 0) + (m17On ? 1 : 0) < 2) {
        MessageBoxW(m_hwnd, L"Enable at least two of D-Star, YSF and M17 - a bridge needs two sides.",
                    L"Nothing to bridge", MB_OK | MB_ICONINFORMATION);
        return;
    }

    if (dstarOn && !isChecked(m_dstarProtocolDExtra)) {
        MessageBoxW(m_hwnd, L"Only DExtra (XRF) is implemented so far. DCS/REF/XLX are planned but not yet built.",
                    L"Not yet implemented", MB_OK | MB_ICONINFORMATION);
        return;
    }

    std::wstring comPort = GetEditText(m_comPortEdit);
    std::wstring dstarHost = GetEditText(m_dstarHostEdit);
    std::wstring moduleStr = GetEditText(m_dstarModuleEdit);
    std::wstring ysfHost = GetEditText(m_ysfHostEdit);
    std::wstring callsignW = GetEditText(m_callsignEdit);

    if (comPort.empty() || callsignW.empty() || (dstarOn && (dstarHost.empty() || moduleStr.empty())) ||
        (ysfOn && ysfHost.empty())) {
        MessageBoxW(m_hwnd, L"Please fill in the COM port, callsign, and the host (and module) of each enabled network.",
                    L"Missing fields", MB_OK | MB_ICONWARNING);
        return;
    }

    int m17Index = static_cast<int>(SendMessageW(m_m17ReflectorCombo, CB_GETCURSEL, 0, 0));
    if (m17On && (m17Index < 0 || m17Index >= static_cast<int>(m_m17Reflectors.size()))) {
        MessageBoxW(m_hwnd, L"Please choose an M17 reflector.", L"Missing fields", MB_OK | MB_ICONWARNING);
        return;
    }

    SaveConfig();

    Bridge::BridgeSettings settings;
    for (wchar_t ch : callsignW) settings.callsign.push_back(static_cast<char>(ch));
    settings.dstarEnabled = dstarOn;
    settings.dstarHost = dstarHost;
    settings.dstarModule = moduleStr.empty() ? 'C' : static_cast<char>(moduleStr[0]);
    settings.ysfEnabled = ysfOn;
    settings.ysfHost = ysfHost;
    settings.m17Enabled = m17On;
    if (m17On) {
        const Bridge::M17::ReflectorInfo& reflector = m_m17Reflectors[m17Index];
        settings.m17Host = std::wstring(reflector.host.begin(), reflector.host.end());
        settings.m17Port = reflector.port;
        int module = static_cast<int>(SendMessageW(m_m17ModuleCombo, CB_GETCURSEL, 0, 0));
        settings.m17Module = static_cast<char>('A' + (module < 0 ? 0 : module));
    }

    Bridge::Logger::Instance().Info(L"Opening dongle on " + comPort + L"...");
    m_dongle.SetMode1Enabled(SendMessageW(m_mode1Check, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (!m_dongle.Open(comPort)) {
        Bridge::Logger::Instance().Error(L"Dongle open failed: " + m_dongle.LastError());
        return;
    }
    std::wstring prodId = m_dongle.QueryProductId();
    if (prodId.empty()) {
        Bridge::Logger::Instance().Error(L"Dongle PRODID query failed: " + m_dongle.LastError());
        m_dongle.Close();
        return;
    }
    Bridge::Logger::Instance().Info(L"Dongle ready: " + prodId);

    auto dstarClient = std::make_unique<Bridge::DStar::DExtraClient>();
    m_engine = std::make_unique<Bridge::BridgeEngine>(std::move(dstarClient), m_dongle);

    if (!m_engine->Connect(settings)) {
        Bridge::Logger::Instance().Error(L"BridgeEngine::Connect failed.");
        m_engine.reset();
        m_dongle.Close();
        return;
    }

    {
        double gainToDStar = _wtof(GetEditText(m_gainDStarEdit).c_str());
        double gainToYsf = _wtof(GetEditText(m_gainYsfEdit).c_str());
        double gainToM17 = _wtof(GetEditText(m_gainM17Edit).c_str());
        m_engine->SetGainsDb(gainToDStar, gainToYsf, gainToM17);
        Bridge::Logger::Instance().Info(L"Audio gain: to D-Star " + std::to_wstring(gainToDStar) + L" dB, to YSF " +
                                         std::to_wstring(gainToYsf) + L" dB, to M17 " + std::to_wstring(gainToM17) +
                                         L" dB");
    }

    m_running = true;
    m_tickThread = std::thread([this] {
        Bridge::BridgeState lastState = Bridge::BridgeState::Idle;
        while (m_running.load()) {
            m_engine->Tick();
            Bridge::BridgeState state = m_engine->GetState();
            if (state != lastState) {
                PostMessageW(m_hwnd, WM_APP_STATE, static_cast<WPARAM>(state), 0);
                lastState = state;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });

    EnableWindow(m_connectButton, FALSE);
    EnableWindow(m_disconnectButton, TRUE);
}

void MainWindow::OnDisconnectClicked() {
    if (!m_running.load()) {
        return;
    }
    m_running = false;
    if (m_tickThread.joinable()) {
        m_tickThread.join();
    }
    if (m_engine) {
        m_engine->Disconnect();
        m_engine.reset();
    }
    m_dongle.Close();

    EnableWindow(m_connectButton, TRUE);
    EnableWindow(m_disconnectButton, FALSE);
    UpdateStatusLabel(Bridge::BridgeState::Idle);
    Bridge::Logger::Instance().Info(L"Disconnected.");
}

void MainWindow::OnDestroy() {
    OnDisconnectClicked();
    if (m_boldFont) {
        DeleteObject(m_boldFont);
        m_boldFont = nullptr;
    }
    if (g_activeWindowForLogSink == this) {
        g_activeWindowForLogSink = nullptr;
        Bridge::Logger::Instance().SetSink(nullptr);
    }
}

} // namespace BridgeGui
