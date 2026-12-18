#include "MainWindow.h"

#include <commctrl.h>
#include <algorithm>
#include <chrono>
#include <shellapi.h>

#include <commdlg.h>

#include "../BridgeCore/Common/Backup.h"
#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/DStar/DExtraClient.h"
#include "../BridgeCore/Common/Secret.h"
#include "../BridgeCore/EchoLink/EchoLinkDirectory.h"
#include "AllStarDialog.h"
#include "DmrDialog.h"
#include "EchoLinkDialog.h"
#include "PickerDialog.h"
#include "ScheduleDialog.h"
#include "Version.h"
#include "resource.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")

namespace BridgeGui {

namespace {
constexpr wchar_t kWindowClassName[] = L"DStarYSFBridgeMainWindow";
constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_STATE = WM_APP + 2;
constexpr UINT WM_APP_M17_LIST = WM_APP + 3;
constexpr UINT WM_APP_ECHO_STATUS = WM_APP + 4;
constexpr UINT WM_APP_ALLSTAR_STATUS = WM_APP + 5;
constexpr UINT WM_APP_DMR_STATUS = WM_APP + 6;

std::string NarrowAscii(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s.push_back(c < 128 ? static_cast<char>(c) : '?');
    return s;
}
std::wstring WidenAscii(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// Where the controls below the network groups start; the log fills the rest.
constexpr int kConnectY = 664;
constexpr int kLogTop = kConnectY + 66;

MainWindow* g_activeWindowForLogSink = nullptr;

const wchar_t* StateName(Bridge::BridgeState state) {
    switch (state) {
        case Bridge::BridgeState::Idle: return L"Idle";
        case Bridge::BridgeState::DStarLinking: return L"D-Star linking...";
        case Bridge::BridgeState::DStarLinked: return L"D-Star linked";
        case Bridge::BridgeState::YsfLinking: return L"YSF linking...";
        case Bridge::BridgeState::YsfLinked: return L"YSF linked";
        case Bridge::BridgeState::M17Linking: return L"M17 linking...";
        case Bridge::BridgeState::EchoLinkLinking: return L"EchoLink linking...";
        case Bridge::BridgeState::AllStarLinking: return L"AllStar linking...";
        case Bridge::BridgeState::DmrLinking: return L"DMR linking...";
        case Bridge::BridgeState::BridgeActive: return L"Active (idle)";
        case Bridge::BridgeState::TxFromDStar: return L"Relaying from D-Star";
        case Bridge::BridgeState::TxFromYsf: return L"Relaying from YSF";
        case Bridge::BridgeState::TxFromM17: return L"Relaying from M17";
        case Bridge::BridgeState::TxFromEchoLink: return L"Relaying from EchoLink";
        case Bridge::BridgeState::TxFromAllStar: return L"Relaying from AllStar";
        case Bridge::BridgeState::TxFromDmr: return L"Relaying from DMR";
        case Bridge::BridgeState::Error: return L"Error";
    }
    return L"Unknown";
}
} // namespace

bool MainWindow::Create(HINSTANCE hInstance, int nCmdShow) {
    m_hInstance = hInstance;

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_LINK_CLASS | ICC_DATE_CLASSES};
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

    m_hwnd = CreateWindowExW(0, kWindowClassName, L"DV-Bridge v" DVB_VERSION_WSTRING L"  -  D-Star / YSF / M17 / DMR / EchoLink / AllStar  -  K5WH",
                              WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, 740, 1106, nullptr, nullptr, hInstance, this);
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
            {
                HMENU bar = CreateMenu();
                HMENU file = CreatePopupMenu();
                AppendMenuW(file, MF_STRING, IDM_FILE_BACKUP, L"&Back up settings...");
                AppendMenuW(file, MF_STRING, IDM_FILE_RESTORE, L"&Restore settings...");
                AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
                AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");
                SetMenu(hwnd, bar);
            }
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

        case WM_APP_DMR_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lParam);
            if (m_dmrStatusStatic) SetWindowTextW(m_dmrStatusStatic, text->c_str());
            delete text;
            return 0;
        }

        case WM_APP_ALLSTAR_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lParam);
            if (m_allStarStatusStatic) SetWindowTextW(m_allStarStatusStatic, text->c_str());
            delete text;
            return 0;
        }

        case WM_APP_ECHO_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lParam);
            if (m_echoStatusStatic) SetWindowTextW(m_echoStatusStatic, text->c_str());
            delete text;
            return 0;
        }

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
            if (LOWORD(wParam) == IDM_FILE_BACKUP) {
                OnBackup();
            } else if (LOWORD(wParam) == IDM_FILE_RESTORE) {
                OnRestore();
            } else if (LOWORD(wParam) == IDC_BACKUP_BUTTON) {
                OnBackup();
            } else if (LOWORD(wParam) == IDC_RESTORE_BUTTON) {
                OnRestore();
            } else if (LOWORD(wParam) == IDM_FILE_EXIT) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            } else if (LOWORD(wParam) == IDC_CONNECT_BUTTON) {
                OnConnectClicked();
            } else if (LOWORD(wParam) == IDC_DISCONNECT_BUTTON) {
                OnDisconnectClicked();
            } else if (LOWORD(wParam) == IDC_SCHEDULE_DSTAR_BUTTON) {
                OnScheduleClicked(Bridge::Link::DStar, L"D-Star");
            } else if (LOWORD(wParam) == IDC_SCHEDULE_YSF_BUTTON) {
                OnScheduleClicked(Bridge::Link::Ysf, L"YSF");
            } else if (LOWORD(wParam) == IDC_SCHEDULE_M17_BUTTON) {
                OnScheduleClicked(Bridge::Link::M17, L"M17");
            } else if (LOWORD(wParam) == IDC_SCHEDULE_DMR_BUTTON) {
                OnScheduleClicked(Bridge::Link::Dmr, L"DMR");
            } else if (LOWORD(wParam) == IDC_DMR_SETTINGS_BUTTON) {
                OnDmrSettings();
            } else if (LOWORD(wParam) == IDC_SCHEDULE_ECHO_BUTTON) {
                OnScheduleClicked(Bridge::Link::EchoLink, L"EchoLink");
            } else if (LOWORD(wParam) == IDC_SCHEDULE_ALLSTAR_BUTTON) {
                OnScheduleClicked(Bridge::Link::AllStar, L"AllStar");
            } else if (LOWORD(wParam) == IDC_ALLSTAR_PICK_BUTTON) {
                OnAllStarPick();
            } else if (LOWORD(wParam) == IDC_ALLSTAR_SETTINGS_BUTTON) {
                OnAllStarSettings();
            } else if (LOWORD(wParam) == IDC_ECHO_PICK_BUTTON) {
                OnEchoLinkPick();
            } else if (LOWORD(wParam) == IDC_ECHO_SETTINGS_BUTTON) {
                OnEchoLinkSettings();
            }
            return 0;

        case WM_SIZE: {
            int width = LOWORD(lParam);
            int height = HIWORD(lParam);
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
    groupBox(L"D-Star", 10, 42, 700, 112, IDC_DSTAR_GROUP);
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
    label(L"Schedule:", 20, 126, 70, 18, 0);
    m_scheduleButton[0] = button(L"Always", 110, 122, 330, 24, IDC_SCHEDULE_DSTAR_BUTTON);

    // --- YSF ---
    groupBox(L"YSF", 10, 160, 700, 86, IDC_YSF_GROUP);
    m_ysfEnableCheck = checkbox(L"Enabled", 20, 182, 70, 20, IDC_YSF_ENABLE_CHECK);
    label(L"Reflector Host:", 110, 184, 110, 18, IDC_YSF_HOST_LABEL);
    m_ysfHostEdit = edit(225, 182, 205, 22, IDC_YSF_HOST_EDIT);
    label(L"Gain to YSF (dB):", 450, 184, 150, 18, IDC_GAIN_YSF_LABEL);
    m_gainYsfEdit = edit(610, 182, 50, 22, IDC_GAIN_YSF_EDIT);
    label(L"Schedule:", 20, 216, 70, 18, 0);
    m_scheduleButton[1] = button(L"Always", 110, 212, 330, 24, IDC_SCHEDULE_YSF_BUTTON);

    // --- M17 ---
    groupBox(L"M17", 10, 252, 700, 86, IDC_M17_GROUP);
    m_m17EnableCheck = checkbox(L"Enabled", 20, 274, 70, 20, IDC_M17_ENABLE_CHECK);
    label(L"Reflector:", 110, 276, 60, 18, IDC_M17_REFLECTOR_LABEL);
    m_m17ReflectorCombo = combo(175, 272, 135, 300, IDC_M17_REFLECTOR_COMBO);
    label(L"Module:", 320, 276, 50, 18, IDC_M17_MODULE_LABEL);
    m_m17ModuleCombo = combo(375, 272, 50, 300, IDC_M17_MODULE_COMBO);
    for (wchar_t ch = L'A'; ch <= L'Z'; ++ch) {
        wchar_t text[2] = {ch, 0};
        SendMessageW(m_m17ModuleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    }
    SendMessageW(m_m17ModuleCombo, CB_SETCURSEL, 0, 0);
    label(L"Gain to M17 (dB):", 450, 276, 150, 18, IDC_GAIN_M17_LABEL);
    m_gainM17Edit = edit(610, 272, 50, 22, IDC_GAIN_M17_EDIT);
    label(L"Schedule:", 20, 306, 70, 18, 0);
    m_scheduleButton[2] = button(L"Always", 110, 302, 330, 24, IDC_SCHEDULE_M17_BUTTON);

    // --- DMR ---
    groupBox(L"DMR", 10, 344, 700, 100, IDC_DMR_GROUP);
    m_dmrEnableCheck = checkbox(L"Enabled", 20, 366, 70, 20, IDC_DMR_ENABLE_CHECK);
    label(L"Talkgroup:", 110, 368, 80, 18, 0);
    m_dmrTargetEdit = edit(192, 364, 163, 22, IDC_DMR_TARGET_EDIT);
    label(L"Gain to DMR (dB):", 450, 368, 150, 18, 0);
    m_gainDmrEdit = edit(610, 364, 50, 22, IDC_GAIN_DMR_EDIT);
    label(L"Schedule:", 20, 398, 70, 18, 0);
    m_scheduleButton[5] = button(L"Always", 110, 394, 330, 24, IDC_SCHEDULE_DMR_BUTTON);
    button(L"Settings...", 450, 394, 100, 24, IDC_DMR_SETTINGS_BUTTON);
    m_dmrStatusStatic = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 422, 670, 18, hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DMR_STATUS)), hInstance, nullptr);

    // --- EchoLink ---
    groupBox(L"EchoLink", 10, 450, 700, 100, IDC_ECHO_GROUP);
    m_echoEnableCheck = checkbox(L"Enabled", 20, 472, 70, 20, IDC_ECHO_ENABLE_CHECK);
    label(L"Connect to:", 110, 474, 80, 18, 0);
    m_echoTargetEdit = edit(192, 470, 163, 22, IDC_ECHO_TARGET_EDIT);
    button(L"Pick...", 362, 469, 60, 24, IDC_ECHO_PICK_BUTTON);
    label(L"Gain to EchoLink (dB):", 450, 474, 150, 18, 0);
    m_gainEchoEdit = edit(610, 470, 50, 22, IDC_GAIN_ECHO_EDIT);
    label(L"Schedule:", 20, 504, 70, 18, 0);
    m_scheduleButton[3] = button(L"Always", 110, 500, 330, 24, IDC_SCHEDULE_ECHO_BUTTON);
    button(L"Settings...", 450, 500, 100, 24, IDC_ECHO_SETTINGS_BUTTON);
    m_echoStatusStatic = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 528, 670, 18, hwnd,
                                          reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ECHO_STATUS)), hInstance, nullptr);

    // --- AllStar ---
    groupBox(L"AllStar", 10, 556, 700, 100, IDC_ALLSTAR_GROUP);
    m_allStarEnableCheck = checkbox(L"Enabled", 20, 578, 70, 20, IDC_ALLSTAR_ENABLE_CHECK);
    label(L"Node:", 110, 580, 80, 18, 0);
    m_allStarTargetEdit = edit(192, 576, 163, 22, IDC_ALLSTAR_TARGET_EDIT);
    button(L"Pick...", 362, 575, 60, 24, IDC_ALLSTAR_PICK_BUTTON);
    label(L"Gain to AllStar (dB):", 450, 580, 150, 18, 0);
    m_gainAllStarEdit = edit(610, 576, 50, 22, IDC_GAIN_ALLSTAR_EDIT);
    label(L"Schedule:", 20, 610, 70, 18, 0);
    m_scheduleButton[4] = button(L"Always", 110, 606, 330, 24, IDC_SCHEDULE_ALLSTAR_BUTTON);
    button(L"Settings...", 450, 606, 100, 24, IDC_ALLSTAR_SETTINGS_BUTTON);
    m_allStarStatusStatic = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 634, 670, 18, hwnd,
                                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ALLSTAR_STATUS)), hInstance, nullptr);

    m_connectButton = button(L"Connect", 10, kConnectY, 100, 28, IDC_CONNECT_BUTTON);
    m_disconnectButton = button(L"Disconnect", 120, kConnectY, 100, 28, IDC_DISCONNECT_BUTTON);
    EnableWindow(m_disconnectButton, FALSE);
    button(L"Back up...", 240, kConnectY, 90, 28, IDC_BACKUP_BUTTON);
    button(L"Restore...", 336, kConnectY, 90, 28, IDC_RESTORE_BUTTON);

    // Identity + help link, pinned bottom-right of the control area (same idea as FlexDV).
    {
        HWND byLine = CreateWindowExW(0, L"STATIC", L"DV-Bridge v" DVB_VERSION_WSTRING L"  by K5WH",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT, 470, kConnectY - 2, 240, 18, hwnd,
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
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP, 470, kConnectY + 18, 240, 18, hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONTACT_LINK)), hInstance,
                                     nullptr);
        (void)link;
    }

    m_statusStatic = CreateWindowExW(0, L"STATIC", L"Status: Idle", WS_CHILD | WS_VISIBLE | SS_LEFT, 12, kConnectY + 38, 300,
                                      20, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS_STATIC)),
                                      hInstance, nullptr);

    m_logView.Create(hwnd, hInstance, 10, kLogTop, 700, 250, IDC_LOG_VIEW);
}

void MainWindow::RefreshScheduleButtons() {
    for (int i = 0; i < Bridge::kLinkCount; ++i) {
        if (!m_scheduleButton[i]) continue;
        const auto& entries = m_entries[i];
        std::wstring text;
        if (entries.empty()) {
            text = L"Always linked - click to add schedules";
        } else {
            text = std::to_wstring(entries.size()) + (entries.size() == 1 ? L" schedule: " : L" schedules: ");
            for (size_t k = 0; k < entries.size(); ++k) {
                if (k) text += L", ";
                text += entries[k].name;
            }
            if (text.size() > 44) text = text.substr(0, 41) + L"...";
        }
        SetWindowTextW(m_scheduleButton[i], text.c_str());
    }
}

// The entries as the engine needs them: M17 reflector names turned into host + port.
std::vector<Bridge::ScheduleEntry> MainWindow::ResolvedEntries(Bridge::Link link) const {
    std::vector<Bridge::ScheduleEntry> out = m_entries[static_cast<int>(link)];
    if (link == Bridge::Link::M17) {
        for (auto& e : out) {
            if (e.target.host.empty()) continue;
            const std::string name = NarrowAscii(e.target.host);
            for (const auto& r : m_m17Reflectors) {
                if (_stricmp(r.name.c_str(), name.c_str()) == 0) {
                    e.target.host = std::wstring(r.host.begin(), r.host.end());
                    e.target.port = r.port;
                    break;
                }
            }
        }
    }
    return out;
}

bool MainWindow::PickM17Reflector(std::wstring& choice) {
    std::vector<PickItem> items;
    for (const auto& r : m_m17Reflectors) items.push_back(PickItem{r.name, std::wstring(r.name.begin(), r.name.end())});
    std::string chosen;
    if (!PickFromList(m_hwnd, m_hInstance, L"M17 - choose a reflector", L"Type part of a reflector name to narrow the list:",
                      items, "", chosen)) {
        return false;
    }
    choice = WidenAscii(chosen);
    return true;
}

void MainWindow::OnScheduleClicked(Bridge::Link link, const wchar_t* networkName) {
    const int index = static_cast<int>(link);
    std::vector<Bridge::ScheduleEntry> edited = m_entries[index];
    PickFn pick;
    if (link == Bridge::Link::M17) pick = [this](std::wstring& c) { return PickM17Reflector(c); };
    if (link == Bridge::Link::EchoLink) pick = [this](std::wstring& c) { return PickEchoLinkStation(c); };
    if (link == Bridge::Link::AllStar) pick = [this](std::wstring& c) { return PickAllStarNode(c); };
    if (!EditScheduleList(m_hwnd, m_hInstance, networkName, link, edited, pick)) return;
    m_entries[index] = edited;
    RefreshScheduleButtons();
    SaveConfig();
    if (m_engine) m_engine->SetEntries(link, ResolvedEntries(link)); // applies within a second while running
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
    SetEditText(m_gainEchoEdit, m_config->GetString(L"Audio", L"GainToEchoLinkDb", L"0"));
    SetEditText(m_gainAllStarEdit, m_config->GetString(L"Audio", L"GainToAllStarDb", L"0"));
    SetEditText(m_gainDmrEdit, m_config->GetString(L"Audio", L"GainToDmrDb", L"0"));
    auto setCheck = [&](HWND box, bool on) { SendMessageW(box, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); };
    setCheck(m_dstarEnableCheck, m_config->GetInt(L"Bridge", L"DStarEnabled", 1) != 0);
    setCheck(m_ysfEnableCheck, m_config->GetInt(L"Bridge", L"YsfEnabled", 1) != 0);
    setCheck(m_m17EnableCheck, m_config->GetInt(L"Bridge", L"M17Enabled", 1) != 0);
    {
        static const wchar_t* kNames[Bridge::kLinkCount] = {L"DStar", L"Ysf", L"M17", L"EchoLink", L"AllStar", L"Dmr"};
        for (int i = 0; i < Bridge::kLinkCount; ++i) {
            m_entries[i].clear();
            const std::wstring base = kNames[i];
            const int count = m_config->GetInt(L"Schedule", (base + L"Count").c_str(), -1);
            if (count >= 0) {
                for (int k = 1; k <= count && k <= 50; ++k) {
                    std::wstring text = m_config->GetString(L"Schedule", (base + std::to_wstring(k)).c_str(), L"");
                    if (!text.empty()) m_entries[i].push_back(Bridge::ScheduleEntry::Parse(text));
                }
            } else {
                // Older single-schedule setting: keep it as one entry unless it was "always".
                Bridge::ScheduleEntry old = Bridge::ScheduleEntry::Parse(m_config->GetString(L"Schedule", base.c_str(), L""));
                if (old.when.mode != Bridge::LinkSchedule::Mode::Always) {
                    old.name = L"Schedule";
                    m_entries[i].push_back(old);
                }
            }
        }
    }
    LoadEchoLinkConfig();
    LoadAllStarConfig();
    LoadDmrConfig();
    RefreshScheduleButtons();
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
    m_config->SetString(L"Audio", L"GainToEchoLinkDb", GetEditText(m_gainEchoEdit));
    m_config->SetString(L"Audio", L"GainToAllStarDb", GetEditText(m_gainAllStarEdit));
    m_config->SetString(L"Audio", L"GainToDmrDb", GetEditText(m_gainDmrEdit));
    SaveEchoLinkConfig();
    SaveAllStarConfig();
    SaveDmrConfig();
    auto isChecked = [&](HWND box) { return SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0; };
    m_config->SetInt(L"Bridge", L"DStarEnabled", isChecked(m_dstarEnableCheck));
    m_config->SetInt(L"Bridge", L"YsfEnabled", isChecked(m_ysfEnableCheck));
    m_config->SetInt(L"Bridge", L"M17Enabled", isChecked(m_m17EnableCheck));
    {
        static const wchar_t* kNames[Bridge::kLinkCount] = {L"DStar", L"Ysf", L"M17", L"EchoLink", L"AllStar", L"Dmr"};
        for (int i = 0; i < Bridge::kLinkCount; ++i) {
            const std::wstring base = kNames[i];
            m_config->SetInt(L"Schedule", (base + L"Count").c_str(), static_cast<int>(m_entries[i].size()));
            for (size_t k = 0; k < m_entries[i].size(); ++k) {
                m_config->SetString(L"Schedule", (base + std::to_wstring(k + 1)).c_str(), m_entries[i][k].Serialize());
            }
        }
    }
    m_config->SetString(L"M17", L"Reflector", SelectedM17ReflectorName());
    {
        int module = static_cast<int>(SendMessageW(m_m17ModuleCombo, CB_GETCURSEL, 0, 0));
        std::wstring moduleText(1, static_cast<wchar_t>(L'A' + (module < 0 ? 0 : module)));
        m_config->SetString(L"M17", L"Module", moduleText);
    }
    m_config->SetInt(L"Dongle", L"Mode1Vocoder", SendMessageW(m_mode1Check, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
}

void MainWindow::LoadEchoLinkConfig() {
    Bridge::EchoLink::Settings& e = m_echoSettings;
    SendMessageW(m_echoEnableCheck, BM_SETCHECK, m_config->GetInt(L"EchoLink", L"Enabled", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditText(m_echoTargetEdit, m_config->GetString(L"EchoLink", L"Target", L"*ECHOTEST*"));
    e.callsign = NarrowAscii(m_config->GetString(L"EchoLink", L"Callsign", L""));
    e.password = Bridge::Secret::Unprotect(NarrowAscii(m_config->GetString(L"EchoLink", L"Password", L"")));
    e.description = NarrowAscii(m_config->GetString(L"EchoLink", L"Description", L"DV-Bridge"));
    e.allowIncoming = m_config->GetInt(L"EchoLink", L"AllowIncoming", 1) != 0;
    e.allowedCallers = NarrowAscii(m_config->GetString(L"EchoLink", L"AllowedCallers", L""));
    e.useProxy = m_config->GetInt(L"EchoLink", L"UseProxy", 0) != 0;
    e.proxyHost = NarrowAscii(m_config->GetString(L"EchoLink", L"ProxyHost", L""));
    e.proxyPort = static_cast<uint16_t>(m_config->GetInt(L"EchoLink", L"ProxyPort", 8100));
    e.proxyPassword = Bridge::Secret::Unprotect(NarrowAscii(m_config->GetString(L"EchoLink", L"ProxyPassword", L"")));
}

void MainWindow::SaveEchoLinkConfig() {
    const Bridge::EchoLink::Settings& e = m_echoSettings;
    m_config->SetInt(L"EchoLink", L"Enabled", SendMessageW(m_echoEnableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    m_config->SetString(L"EchoLink", L"Target", GetEditText(m_echoTargetEdit));
    m_config->SetString(L"EchoLink", L"Callsign", WidenAscii(e.callsign));
    m_config->SetString(L"EchoLink", L"Password", WidenAscii(Bridge::Secret::Protect(e.password)));
    m_config->SetString(L"EchoLink", L"Description", WidenAscii(e.description));
    m_config->SetInt(L"EchoLink", L"AllowIncoming", e.allowIncoming ? 1 : 0);
    m_config->SetString(L"EchoLink", L"AllowedCallers", WidenAscii(e.allowedCallers));
    m_config->SetInt(L"EchoLink", L"UseProxy", e.useProxy ? 1 : 0);
    m_config->SetString(L"EchoLink", L"ProxyHost", WidenAscii(e.proxyHost));
    m_config->SetInt(L"EchoLink", L"ProxyPort", e.proxyPort);
    m_config->SetString(L"EchoLink", L"ProxyPassword", WidenAscii(Bridge::Secret::Protect(e.proxyPassword)));
}

void MainWindow::LoadDmrConfig() {
    Bridge::Dmr::Settings& d = m_dmrSettings;
    SendMessageW(m_dmrEnableCheck, BM_SETCHECK, m_config->GetInt(L"DMR", L"Enabled", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditText(m_dmrTargetEdit, m_config->GetString(L"DMR", L"Talkgroup", L"91"));
    d.network = NarrowAscii(m_config->GetString(L"DMR", L"Network", L"TGIF"));
    d.master = NarrowAscii(m_config->GetString(L"DMR", L"Master", L""));
    d.port = static_cast<uint16_t>(m_config->GetInt(L"DMR", L"Port", 62031));
    d.ownerId = static_cast<uint32_t>(m_config->GetInt(L"DMR", L"DmrId", 0));
    d.suffix = m_config->GetInt(L"DMR", L"Suffix", 0);
    d.password = Bridge::Secret::Unprotect(NarrowAscii(m_config->GetString(L"DMR", L"Password", L"")));
    d.slot = m_config->GetInt(L"DMR", L"Slot", 2) == 1 ? 1 : 2;
    d.colorCode = m_config->GetInt(L"DMR", L"ColorCode", 1);
    d.options = NarrowAscii(m_config->GetString(L"DMR", L"Options", L""));
}

void MainWindow::SaveDmrConfig() {
    const Bridge::Dmr::Settings& d = m_dmrSettings;
    m_config->SetInt(L"DMR", L"Enabled", SendMessageW(m_dmrEnableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    m_config->SetString(L"DMR", L"Talkgroup", GetEditText(m_dmrTargetEdit));
    m_config->SetString(L"DMR", L"Network", WidenAscii(d.network));
    m_config->SetString(L"DMR", L"Master", WidenAscii(d.master));
    m_config->SetInt(L"DMR", L"Port", d.port);
    m_config->SetInt(L"DMR", L"DmrId", static_cast<int>(d.ownerId));
    m_config->SetInt(L"DMR", L"Suffix", d.suffix);
    m_config->SetString(L"DMR", L"Password", WidenAscii(Bridge::Secret::Protect(d.password)));
    m_config->SetInt(L"DMR", L"Slot", d.slot);
    m_config->SetInt(L"DMR", L"ColorCode", d.colorCode);
    m_config->SetString(L"DMR", L"Options", WidenAscii(d.options));
}

void MainWindow::OnDmrSettings() {
    if (EditDmrSettings(m_hwnd, m_hInstance, m_dmrSettings)) SaveConfig();
}

void MainWindow::LoadAllStarConfig() {
    Bridge::AllStar::Settings& a = m_allStarSettings;
    SendMessageW(m_allStarEnableCheck, BM_SETCHECK, m_config->GetInt(L"AllStar", L"Enabled", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SetEditText(m_allStarTargetEdit, m_config->GetString(L"AllStar", L"Target", L"55553"));
    a.node = NarrowAscii(m_config->GetString(L"AllStar", L"Node", L""));
    a.callsign = NarrowAscii(m_config->GetString(L"AllStar", L"Callsign", L""));
    a.password = Bridge::Secret::Unprotect(NarrowAscii(m_config->GetString(L"AllStar", L"Password", L"")));
    a.register_ = m_config->GetInt(L"AllStar", L"Register", 1) != 0;
    a.localPort = static_cast<uint16_t>(m_config->GetInt(L"AllStar", L"Port", 4569));
}

void MainWindow::SaveAllStarConfig() {
    const Bridge::AllStar::Settings& a = m_allStarSettings;
    m_config->SetInt(L"AllStar", L"Enabled", SendMessageW(m_allStarEnableCheck, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0);
    m_config->SetString(L"AllStar", L"Target", GetEditText(m_allStarTargetEdit));
    m_config->SetString(L"AllStar", L"Node", WidenAscii(a.node));
    m_config->SetString(L"AllStar", L"Callsign", WidenAscii(a.callsign));
    m_config->SetString(L"AllStar", L"Password", WidenAscii(Bridge::Secret::Protect(a.password)));
    m_config->SetInt(L"AllStar", L"Register", a.register_ ? 1 : 0);
    m_config->SetInt(L"AllStar", L"Port", a.localPort);
}

void MainWindow::OnAllStarSettings() {
    if (m_allStarSettings.callsign.empty()) m_allStarSettings.callsign = NarrowAscii(GetEditText(m_callsignEdit));
    if (EditAllStarSettings(m_hwnd, m_hInstance, m_allStarSettings)) SaveConfig();
}

void MainWindow::OnAllStarPick() {
    std::wstring choice;
    if (PickAllStarNode(choice)) SetEditText(m_allStarTargetEdit, choice);
}

bool MainWindow::PickAllStarNode(std::wstring& choiceOut) {
    // The cached list opens at once; download a fresh one if there is none or it is old.
    std::vector<Bridge::AllStar::NodeInfo> nodes = Bridge::AllStar::Directory::LoadCache();
    if (nodes.empty() || Bridge::AllStar::Directory::CacheAgeHours() > 24 * 7) {
        HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        Bridge::Logger::Instance().Info(L"AllStar: downloading the node list...");
        std::vector<Bridge::AllStar::NodeInfo> fresh;
        auto r = Bridge::AllStar::Directory::FetchNodes(fresh);
        SetCursor(old);
        if (r.ok) {
            nodes = std::move(fresh);
            Bridge::AllStar::Directory::SaveCache(nodes);
        } else if (nodes.empty()) {
            MessageBoxW(m_hwnd, (L"Could not download the AllStar node list: " + WidenAscii(r.message)).c_str(), L"AllStar",
                        MB_OK | MB_ICONWARNING);
            return false;
        }
    }
    std::vector<PickItem> items;
    items.reserve(nodes.size());
    for (const auto& n : nodes) {
        std::wstring text = WidenAscii(n.node);
        if (text.size() < 9) text.append(9 - text.size(), L' ');
        text += L"  " + WidenAscii(n.callsign);
        if (!n.description.empty()) text += L"  " + WidenAscii(n.description);
        if (!n.location.empty()) text += L"  -  " + WidenAscii(n.location);
        items.push_back(PickItem{n.node, text});
    }
    std::string chosen;
    if (PickFromList(m_hwnd, m_hInstance, L"AllStar - choose a node",
                     L"Type a node number, callsign, name or place to narrow the list:", items,
                     NarrowAscii(GetEditText(m_allStarTargetEdit)), chosen)) {
        choiceOut = WidenAscii(chosen);
        return true;
    }
    return false;
}

void MainWindow::OnBackup() {
    SaveConfig(); // so the file reflects what is on screen right now
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[MAX_PATH];
    swprintf_s(name, L"DV-Bridge-backup-%04d-%02d-%02d.dvb", st.wYear, st.wMonth, st.wDay);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"DV-Bridge backup (*.dvb)\0*.dvb\0All files\0*.*\0";
    ofn.lpstrFile = name;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"dvb";
    ofn.lpstrTitle = L"Back up DV-Bridge settings";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    Bridge::Backup::Result r = Bridge::Backup::Create(name, Bridge::Backup::DataDir());
    if (r.ok) {
        Bridge::Logger::Instance().Info(std::wstring(L"Backup written: ") + name);
        MessageBoxW(m_hwnd, (r.message + L"\n\n" + name +
                             L"\n\nSaved EchoLink and AllStar passwords are stored encrypted for this Windows user, so on another "
                             L"PC or account you will need to enter them again.").c_str(),
                    L"Backup", MB_OK | MB_ICONINFORMATION);
    } else {
        MessageBoxW(m_hwnd, r.message.c_str(), L"Backup", MB_OK | MB_ICONWARNING);
    }
}

void MainWindow::OnRestore() {
    if (m_running.load()) {
        MessageBoxW(m_hwnd, L"Click Disconnect first, then restore.", L"Restore", MB_OK | MB_ICONINFORMATION);
        return;
    }
    wchar_t name[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"DV-Bridge backup (*.dvb)\0*.dvb\0All files\0*.*\0";
    ofn.lpstrFile = name;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Restore DV-Bridge settings";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;
    if (MessageBoxW(m_hwnd,
                    L"Replace the current settings with this backup?\n\nYour current settings are kept as config.ini.before-restore "
                    L"in the DV-Bridge settings folder.",
                    L"Restore", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    Bridge::Backup::Result r = Bridge::Backup::Restore(name, Bridge::Backup::DataDir());
    if (!r.ok) {
        MessageBoxW(m_hwnd, r.message.c_str(), L"Restore", MB_OK | MB_ICONWARNING);
        return;
    }
    LoadConfig(); // show the restored settings
    Bridge::Logger::Instance().Info(std::wstring(L"Settings restored from ") + name);
    MessageBoxW(m_hwnd, (r.message + L"\n\nIf EchoLink or AllStar show no password, it was saved on another PC or Windows account - "
                                     L"enter it again in that network's Settings.").c_str(),
                L"Restore", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::OnEchoLinkSettings() {
    if (EditEchoLinkSettings(m_hwnd, m_hInstance, m_echoSettings)) SaveConfig();
}

void MainWindow::OnEchoLinkPick() {
    std::wstring choice;
    if (PickEchoLinkStation(choice)) SetEditText(m_echoTargetEdit, choice);
}

bool MainWindow::PickEchoLinkStation(std::wstring& choiceOut) {
    // Use the cached list at once; download a fresh one if there is none yet.
    std::vector<Bridge::EchoLink::Station> stations = Bridge::EchoLink::Directory::LoadCache();
    if (stations.empty()) {
        HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        Bridge::Logger::Instance().Info(L"EchoLink: downloading the station list...");
        std::string message;
        auto r = Bridge::EchoLink::Directory::FetchStations(m_echoSettings, Bridge::EchoLink::Directory::DirectExchange(), stations);
        if (r.ok) Bridge::EchoLink::Directory::SaveCache(stations);
        SetCursor(old);
        if (!r.ok || stations.empty()) {
            MessageBoxW(m_hwnd, (L"Could not download the EchoLink station list: " + WidenAscii(r.message)).c_str(),
                        L"EchoLink", MB_OK | MB_ICONWARNING);
            return false;
        }
    }
    std::sort(stations.begin(), stations.end(), [](const auto& a, const auto& b) {
        if ((a.kind == Bridge::EchoLink::StationKind::Conference) != (b.kind == Bridge::EchoLink::StationKind::Conference))
            return a.kind == Bridge::EchoLink::StationKind::Conference; // conferences first
        return a.callsign < b.callsign;
    });
    std::vector<PickItem> items;
    items.reserve(stations.size());
    for (const auto& st : stations) {
        std::wstring text = WidenAscii(st.callsign);
        if (text.size() < 14) text.append(14 - text.size(), L' ');
        text += L"  " + WidenAscii(st.description);
        items.push_back(PickItem{st.callsign, text});
    }
    std::string current = NarrowAscii(GetEditText(m_echoTargetEdit));
    std::string chosen;
    if (PickFromList(m_hwnd, m_hInstance, L"EchoLink - choose a station or conference",
                     L"Type part of a callsign, name or place to narrow the list (stations online now):", items, current, chosen)) {
        choiceOut = WidenAscii(chosen);
        return true;
    }
    return false;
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
    const bool echoOn = isChecked(m_echoEnableCheck);
    const bool allStarOn = isChecked(m_allStarEnableCheck);
    const bool dmrOn = isChecked(m_dmrEnableCheck);

    if ((dstarOn ? 1 : 0) + (ysfOn ? 1 : 0) + (m17On ? 1 : 0) + (echoOn ? 1 : 0) + (allStarOn ? 1 : 0) + (dmrOn ? 1 : 0) < 2) {
        MessageBoxW(m_hwnd, L"Enable at least two networks - a bridge needs two sides.",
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

    if (echoOn && (m_echoSettings.callsign.empty() || m_echoSettings.password.empty())) {
        MessageBoxW(m_hwnd, L"EchoLink needs your EchoLink callsign and password - click Settings... in the EchoLink box.",
                    L"EchoLink", MB_OK | MB_ICONWARNING);
        return;
    }

    if (allStarOn && m_allStarSettings.node.empty()) {
        MessageBoxW(m_hwnd, L"AllStar needs your own AllStar node number - click Settings... in the AllStar box.",
                    L"AllStar", MB_OK | MB_ICONWARNING);
        return;
    }

    if (dmrOn) {
        std::wstring tg = GetEditText(m_dmrTargetEdit);
        bool tgOk = !tg.empty() && tg.size() <= 8;
        for (wchar_t ch : tg) tgOk = tgOk && ch >= L'0' && ch <= L'9';
        if (m_dmrSettings.ownerId == 0 || m_dmrSettings.master.empty() || m_dmrSettings.password.empty()) {
            MessageBoxW(m_hwnd, L"DMR needs the network, your DMR ID and the password - click Settings... in the DMR box.",
                        L"DMR", MB_OK | MB_ICONWARNING);
            return;
        }
        if (!tgOk) {
            MessageBoxW(m_hwnd, L"Enter the DMR talkgroup number to link to (digits only).", L"DMR", MB_OK | MB_ICONWARNING);
            return;
        }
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
    settings.echoLinkEnabled = echoOn;
    settings.allStarEnabled = allStarOn;
    settings.dmrEnabled = dmrOn;
    settings.dmrTarget = NarrowAscii(GetEditText(m_dmrTargetEdit));
    settings.allStarTarget = NarrowAscii(GetEditText(m_allStarTargetEdit));
    for (int i = 0; i < Bridge::kLinkCount; ++i) settings.entries[i] = ResolvedEntries(static_cast<Bridge::Link>(i));
    settings.echoLinkTarget = NarrowAscii(GetEditText(m_echoTargetEdit));
    if (m17On) {
        const Bridge::M17::ReflectorInfo& reflector = m_m17Reflectors[m17Index];
        settings.m17Host = std::wstring(reflector.host.begin(), reflector.host.end());
        settings.m17Port = reflector.port;
        int module = static_cast<int>(SendMessageW(m_m17ModuleCombo, CB_GETCURSEL, 0, 0));
        settings.m17Module = static_cast<char>('A' + (module < 0 ? 0 : module));
    }

    Bridge::Logger::Instance().Info(L"Opening dongle on " + comPort + L"...");
    // DMR audio uses the same vocoder profile as YSF V/D Mode 1, so DMR switches that chip on too.
    m_dongle.SetMode1Enabled(SendMessageW(m_mode1Check, BM_GETCHECK, 0, 0) == BST_CHECKED || dmrOn);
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
    if (echoOn) {
        Bridge::EchoLink::Settings echo = m_echoSettings;
        echo.target = NarrowAscii(GetEditText(m_echoTargetEdit));
        m_engine->SetPcmClient(Bridge::Link::EchoLink, std::make_unique<Bridge::EchoLink::EchoLinkClient>(echo));
    }
    if (dmrOn) {
        Bridge::Dmr::Settings dmr = m_dmrSettings;
        dmr.callsign = NarrowAscii(callsignW);
        dmr.repeaterId = dmr.suffix > 0 ? dmr.ownerId * 100 + static_cast<uint32_t>(dmr.suffix) : dmr.ownerId;
        dmr.defaultTalkgroup = NarrowAscii(GetEditText(m_dmrTargetEdit));
        m_engine->SetDmrClient(std::make_unique<Bridge::Dmr::DmrClient>(dmr));
    }
    if (allStarOn) {
        Bridge::AllStar::Settings allStar = m_allStarSettings;
        allStar.target = NarrowAscii(GetEditText(m_allStarTargetEdit));
        if (allStar.callsign.empty()) allStar.callsign = NarrowAscii(callsignW);
        m_engine->SetPcmClient(Bridge::Link::AllStar, std::make_unique<Bridge::AllStar::AllStarClient>(allStar));
    }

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
        double gainToEcho = _wtof(GetEditText(m_gainEchoEdit).c_str());
        double gainToAllStar = _wtof(GetEditText(m_gainAllStarEdit).c_str());
        double gainToDmr = _wtof(GetEditText(m_gainDmrEdit).c_str());
        m_engine->SetGainsDb(gainToDStar, gainToYsf, gainToM17, gainToEcho, gainToAllStar, gainToDmr);
        Bridge::Logger::Instance().Info(L"Audio gain: to D-Star " + std::to_wstring(gainToDStar) + L" dB, to YSF " +
                                         std::to_wstring(gainToYsf) + L" dB, to M17 " + std::to_wstring(gainToM17) +
                                         L" dB");
    }

    m_running = true;
    m_tickThread = std::thread([this, echoOn, allStarOn, dmrOn] {
        Bridge::BridgeState lastState = Bridge::BridgeState::Idle;
        std::wstring lastEchoText, lastAllStarText, lastDmrText;
        auto lastEchoCheck = std::chrono::steady_clock::now();
        auto lastAllStarCheck = lastEchoCheck;
        auto lastDmrCheck = lastEchoCheck;
        while (m_running.load()) {
            m_engine->Tick();
            if (echoOn && std::chrono::steady_clock::now() - lastEchoCheck > std::chrono::seconds(1)) {
                lastEchoCheck = std::chrono::steady_clock::now();
                std::wstring text = m_engine->PcmStatusText(Bridge::Link::EchoLink);
                if (text != lastEchoText) {
                    lastEchoText = text;
                    PostMessageW(m_hwnd, WM_APP_ECHO_STATUS, 0, reinterpret_cast<LPARAM>(new std::wstring(L"EchoLink: " + text)));
                }
            }
            if (allStarOn && std::chrono::steady_clock::now() - lastAllStarCheck > std::chrono::seconds(1)) {
                lastAllStarCheck = std::chrono::steady_clock::now();
                std::wstring text = m_engine->PcmStatusText(Bridge::Link::AllStar);
                if (text != lastAllStarText) {
                    lastAllStarText = text;
                    PostMessageW(m_hwnd, WM_APP_ALLSTAR_STATUS, 0, reinterpret_cast<LPARAM>(new std::wstring(L"AllStar: " + text)));
                }
            }
            if (dmrOn && std::chrono::steady_clock::now() - lastDmrCheck > std::chrono::seconds(1)) {
                lastDmrCheck = std::chrono::steady_clock::now();
                std::wstring text = m_engine->PcmStatusText(Bridge::Link::Dmr);
                if (text != lastDmrText) {
                    lastDmrText = text;
                    PostMessageW(m_hwnd, WM_APP_DMR_STATUS, 0, reinterpret_cast<LPARAM>(new std::wstring(L"DMR: " + text)));
                }
            }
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
