#include "ScheduleDialog.h"

#include <commctrl.h>

#include <cstdio>
#include <ctime>
#include <cwchar>
#include <algorithm>
#include <string>

namespace BridgeGui {

namespace {

constexpr wchar_t kClassName[] = L"DVBridgeScheduleDialog";

enum ControlId {
    ID_ALWAYS = 100,
    ID_WEEKLY = 101,
    ID_ONETIME = 102,
    ID_DAY_FIRST = 110, // 110..116 = Mon..Sun
    ID_WEEKLY_FROM = 120,
    ID_WEEKLY_TO = 121,
    ID_ONE_FROM_DATE = 130,
    ID_ONE_FROM_TIME = 131,
    ID_ONE_TO_DATE = 132,
    ID_ONE_TO_TIME = 133,
    ID_UTC = 140,
    ID_SUMMARY = 150,
    ID_NAME = 160,
    ID_TARGET_HOST = 161,
    ID_TARGET_PICK = 162,
    ID_TARGET_MODULE = 163,
    // list dialog
    ID_LIST = 200,
    ID_ADD = 201,
    ID_EDIT = 202,
    ID_REMOVE = 203,
    ID_UP = 204,
    ID_DOWN = 205,
};

struct DialogState {
    Bridge::LinkSchedule* schedule = nullptr;
    Bridge::ScheduleEntry* entry = nullptr;
    Bridge::Link link = Bridge::Link::DStar;
    const PickFn* pick = nullptr;
    HWND nameEdit = nullptr, hostEdit = nullptr, moduleEdit = nullptr;
    bool done = false;
    bool ok = false;
    HWND hwnd = nullptr;
    HWND day[7] = {};
    HWND weeklyFrom = nullptr, weeklyTo = nullptr;
    HWND oneFromDate = nullptr, oneFromTime = nullptr, oneToDate = nullptr, oneToTime = nullptr;
    HWND utc = nullptr;
    HWND radio[3] = {};
    HWND weeklyLabels[3] = {};
    HWND oneLabels[2] = {};
};

HWND MakeChild(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id,
               DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
}

void SetTimeOfDay(HWND picker, int minute) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    st.wHour = static_cast<WORD>((minute / 60) % 24);
    st.wMinute = static_cast<WORD>(minute % 60);
    st.wSecond = 0;
    st.wMilliseconds = 0;
    SendMessageW(picker, DTM_SETSYSTEMTIME, GDT_VALID, reinterpret_cast<LPARAM>(&st));
}

int GetTimeOfDay(HWND picker) {
    SYSTEMTIME st{};
    SendMessageW(picker, DTM_GETSYSTEMTIME, 0, reinterpret_cast<LPARAM>(&st));
    return st.wHour * 60 + st.wMinute;
}

void SetEpoch(HWND dateWnd, HWND timeWnd, int64_t epoch, bool utc) {
    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm{};
    if ((utc ? gmtime_s(&tm, &t) : localtime_s(&tm, &t)) != 0) return;
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(tm.tm_year + 1900);
    st.wMonth = static_cast<WORD>(tm.tm_mon + 1);
    st.wDay = static_cast<WORD>(tm.tm_mday);
    st.wHour = static_cast<WORD>(tm.tm_hour);
    st.wMinute = static_cast<WORD>(tm.tm_min);
    SendMessageW(dateWnd, DTM_SETSYSTEMTIME, GDT_VALID, reinterpret_cast<LPARAM>(&st));
    SendMessageW(timeWnd, DTM_SETSYSTEMTIME, GDT_VALID, reinterpret_cast<LPARAM>(&st));
}

int64_t GetEpoch(HWND dateWnd, HWND timeWnd, bool utc) {
    SYSTEMTIME d{}, t{};
    SendMessageW(dateWnd, DTM_GETSYSTEMTIME, 0, reinterpret_cast<LPARAM>(&d));
    SendMessageW(timeWnd, DTM_GETSYSTEMTIME, 0, reinterpret_cast<LPARAM>(&t));
    std::tm tm{};
    tm.tm_year = d.wYear - 1900;
    tm.tm_mon = d.wMonth - 1;
    tm.tm_mday = d.wDay;
    tm.tm_hour = t.wHour;
    tm.tm_min = t.wMinute;
    tm.tm_isdst = -1;
    return static_cast<int64_t>(utc ? _mkgmtime(&tm) : std::mktime(&tm));
}

void UpdateEnabledState(DialogState& s) {
    bool weekly = SendMessageW(s.radio[1], BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool oneTime = SendMessageW(s.radio[2], BM_GETCHECK, 0, 0) == BST_CHECKED;
    for (HWND h : s.day) EnableWindow(h, weekly);
    EnableWindow(s.weeklyFrom, weekly);
    EnableWindow(s.weeklyTo, weekly);
    for (HWND h : s.weeklyLabels) EnableWindow(h, weekly);
    for (HWND h : {s.oneFromDate, s.oneFromTime, s.oneToDate, s.oneToTime}) EnableWindow(h, oneTime);
    for (HWND h : s.oneLabels) EnableWindow(h, oneTime);
    EnableWindow(s.utc, weekly || oneTime);
}

void LoadFromSchedule(DialogState& s) {
    const Bridge::LinkSchedule& sch = *s.schedule;
    int which = sch.mode == Bridge::LinkSchedule::Mode::Weekly ? 1 : (sch.mode == Bridge::LinkSchedule::Mode::OneTime ? 2 : 0);
    for (int i = 0; i < 3; ++i) SendMessageW(s.radio[i], BM_SETCHECK, i == which ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int d = 0; d < 7; ++d) SendMessageW(s.day[d], BM_SETCHECK, (sch.days & (1u << d)) ? BST_CHECKED : BST_UNCHECKED, 0);
    SetTimeOfDay(s.weeklyFrom, sch.startMinute);
    SetTimeOfDay(s.weeklyTo, sch.endMinute);
    SendMessageW(s.utc, BM_SETCHECK, sch.useUtc ? BST_CHECKED : BST_UNCHECKED, 0);

    int64_t from = sch.oneTimeStart, to = sch.oneTimeEnd;
    if (to <= from) { // nothing set yet: default to the next full hour, for an hour
        std::time_t now = std::time(nullptr);
        from = (static_cast<int64_t>(now) / 3600 + 1) * 3600;
        to = from + 3600;
    }
    SetEpoch(s.oneFromDate, s.oneFromTime, from, sch.useUtc);
    SetEpoch(s.oneToDate, s.oneToTime, to, sch.useUtc);
    UpdateEnabledState(s);
}

bool SaveToSchedule(DialogState& s) {
    Bridge::LinkSchedule sch = *s.schedule;
    bool utc = SendMessageW(s.utc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    sch.useUtc = utc;

    if (SendMessageW(s.radio[1], BM_GETCHECK, 0, 0) == BST_CHECKED) {
        sch.mode = Bridge::LinkSchedule::Mode::Weekly;
        uint8_t days = 0;
        for (int d = 0; d < 7; ++d) {
            if (SendMessageW(s.day[d], BM_GETCHECK, 0, 0) == BST_CHECKED) days |= static_cast<uint8_t>(1u << d);
        }
        if (days == 0) {
            MessageBoxW(s.hwnd, L"Tick at least one day of the week.", L"Schedule", MB_OK | MB_ICONINFORMATION);
            return false;
        }
        sch.days = days;
        sch.startMinute = GetTimeOfDay(s.weeklyFrom);
        sch.endMinute = GetTimeOfDay(s.weeklyTo);
    } else if (SendMessageW(s.radio[2], BM_GETCHECK, 0, 0) == BST_CHECKED) {
        sch.mode = Bridge::LinkSchedule::Mode::OneTime;
        sch.oneTimeStart = GetEpoch(s.oneFromDate, s.oneFromTime, utc);
        sch.oneTimeEnd = GetEpoch(s.oneToDate, s.oneToTime, utc);
        if (sch.oneTimeEnd <= sch.oneTimeStart) {
            MessageBoxW(s.hwnd, L"The end must be after the start.", L"Schedule", MB_OK | MB_ICONINFORMATION);
            return false;
        }
    } else {
        sch.mode = Bridge::LinkSchedule::Mode::Always;
    }
    *s.schedule = sch;
    return true;
}

std::wstring EditText(HWND edit) {
    wchar_t buffer[256] = {};
    GetWindowTextW(edit, buffer, 255);
    std::wstring s = buffer;
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    size_t first = 0;
    while (first < s.size() && iswspace(s[first])) ++first;
    return s.substr(first);
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DialogState* s = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_COMMAND:
            if (!s) break;
            switch (LOWORD(wParam)) {
                case ID_ALWAYS:
                case ID_WEEKLY:
                case ID_ONETIME:
                    UpdateEnabledState(*s);
                    return 0;
                case ID_TARGET_PICK:
                    if (s->pick && *s->pick) {
                        std::wstring choice;
                        if ((*s->pick)(choice)) SetWindowTextW(s->hostEdit, choice.c_str());
                    }
                    return 0;
                case IDOK:
                    if (s->entry) {
                        std::wstring name = EditText(s->nameEdit);
                        if (name.empty()) {
                            MessageBoxW(s->hwnd, L"Give this schedule a name, e.g. \"Tuesday net\".", L"Schedule",
                                        MB_OK | MB_ICONINFORMATION);
                            return 0;
                        }
                        s->entry->name = name;
                        s->entry->target.host = EditText(s->hostEdit);
                        std::wstring module = EditText(s->moduleEdit);
                        s->entry->target.module = module.empty() ? 0 : static_cast<char>(towupper(module[0]));
                    }
                    if (SaveToSchedule(*s)) {
                        s->ok = true;
                        s->done = true;
                    }
                    return 0;
                case IDCANCEL:
                    s->done = true;
                    return 0;
            }
            break;
        case WM_CLOSE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool EditScheduleEntry(HWND owner, HINSTANCE instance, const wchar_t* networkName, Bridge::Link link,
                       Bridge::ScheduleEntry& entry, const PickFn& pick) {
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

    DialogState state;
    state.schedule = &entry.when;
    state.entry = &entry;
    state.link = link;
    state.pick = &pick;

    const int clientW = 470, clientH = 500;
    RECT rc{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);

    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    int x = ownerRect.left + 60, y = ownerRect.top + 60;

    std::wstring title = std::wstring(L"Schedule entry - ") + networkName;
    state.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, title.c_str(), style, x, y, rc.right - rc.left,
                                 rc.bottom - rc.top, owner, nullptr, instance, &state);
    if (!state.hwnd) {
        wchar_t text[96];
        swprintf_s(text, L"Could not open the schedule window (error %lu).", GetLastError());
        MessageBoxW(owner, text, L"Schedule", MB_OK | MB_ICONERROR);
        return false;
    }
    HWND h = state.hwnd;

    state.radio[0] = MakeChild(h, L"BUTTON", L"Always on (no schedule)", BS_AUTORADIOBUTTON | WS_GROUP, 16, 58, 300, 20, ID_ALWAYS);
    state.radio[1] = MakeChild(h, L"BUTTON", L"Weekly window", BS_AUTORADIOBUTTON, 16, 88, 300, 20, ID_WEEKLY);
    static const wchar_t* kDays[7] = {L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun"};
    for (int d = 0; d < 7; ++d) {
        state.day[d] = MakeChild(h, L"BUTTON", kDays[d], BS_AUTOCHECKBOX, 40 + d * 58, 114, 54, 20, ID_DAY_FIRST + d);
    }
    state.weeklyLabels[0] = MakeChild(h, L"STATIC", L"From", SS_LEFT, 40, 148, 40, 18, 0);
    state.weeklyFrom = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_TIMEFORMAT | DTS_UPDOWN, 84, 144, 90, 24, ID_WEEKLY_FROM);
    state.weeklyLabels[1] = MakeChild(h, L"STATIC", L"to", SS_LEFT, 188, 148, 20, 18, 0);
    state.weeklyTo = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_TIMEFORMAT | DTS_UPDOWN, 214, 144, 90, 24, ID_WEEKLY_TO);
    state.weeklyLabels[2] = MakeChild(h, L"STATIC", L"(an end before the start runs past midnight)", SS_LEFT, 40, 174, 400, 18, 0);

    state.radio[2] = MakeChild(h, L"BUTTON", L"One time only (date range)", BS_AUTORADIOBUTTON, 16, 208, 300, 20, ID_ONETIME);
    state.oneLabels[0] = MakeChild(h, L"STATIC", L"From", SS_LEFT, 40, 242, 40, 18, 0);
    state.oneFromDate = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_SHORTDATEFORMAT, 84, 238, 130, 24, ID_ONE_FROM_DATE);
    state.oneFromTime = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_TIMEFORMAT | DTS_UPDOWN, 224, 238, 100, 24, ID_ONE_FROM_TIME);
    state.oneLabels[1] = MakeChild(h, L"STATIC", L"To", SS_LEFT, 40, 276, 40, 18, 0);
    state.oneToDate = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_SHORTDATEFORMAT, 84, 272, 130, 24, ID_ONE_TO_DATE);
    state.oneToTime = MakeChild(h, DATETIMEPICK_CLASS, L"", DTS_TIMEFORMAT | DTS_UPDOWN, 224, 272, 100, 24, ID_ONE_TO_TIME);

    state.utc = MakeChild(h, L"BUTTON", L"Times are UTC (otherwise this PC's local time)", BS_AUTOCHECKBOX, 16, 320, 420, 20, ID_UTC);
    MakeChild(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_GROUP, 270, 456, 84, 28, IDOK);
    MakeChild(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON, 364, 456, 84, 28, IDCANCEL);


    MakeChild(h, L"STATIC", L"Name:", SS_LEFT, 16, 18, 50, 18, 0);
    state.nameEdit = MakeChild(h, L"EDIT", entry.name.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, 70, 14, 380, 22, ID_NAME, WS_EX_CLIENTEDGE);
    SendMessageW(state.nameEdit, EM_SETLIMITTEXT, 60, 0);

    const bool wantsModule = link == Bridge::Link::DStar || link == Bridge::Link::M17;
    const bool canPick = link == Bridge::Link::M17 || link == Bridge::Link::EchoLink || link == Bridge::Link::AllStar;
    const wchar_t* hostLabel = link == Bridge::Link::EchoLink ? L"Station:" : (link == Bridge::Link::M17 ? L"Reflector:" : (link == Bridge::Link::AllStar ? L"Node:" : (link == Bridge::Link::Dmr ? L"Talkgroup:" : L"Host:")));
    MakeChild(h, L"BUTTON", L"Link to", BS_GROUPBOX, 8, 372, 454, 76, 0);
    MakeChild(h, L"STATIC", hostLabel, SS_LEFT, 20, 396, 70, 18, 0);
    state.hostEdit = MakeChild(h, L"EDIT", entry.target.host.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, 92, 392, 190, 22, ID_TARGET_HOST, WS_EX_CLIENTEDGE);
    if (canPick) MakeChild(h, L"BUTTON", L"Pick...", BS_PUSHBUTTON | WS_TABSTOP, 288, 391, 60, 24, ID_TARGET_PICK);
    if (wantsModule) {
        MakeChild(h, L"STATIC", L"Module:", SS_LEFT, 360, 396, 50, 18, 0);
        wchar_t mod[2] = {entry.target.module ? static_cast<wchar_t>(entry.target.module) : L'\0', 0};
        state.moduleEdit = MakeChild(h, L"EDIT", mod, ES_AUTOHSCROLL | ES_UPPERCASE | WS_TABSTOP, 414, 392, 30, 22, ID_TARGET_MODULE, WS_EX_CLIENTEDGE);
        SendMessageW(state.moduleEdit, EM_SETLIMITTEXT, 1, 0);
    } else {
        state.moduleEdit = MakeChild(h, L"EDIT", L"", ES_AUTOHSCROLL, 0, 0, 0, 0, ID_TARGET_MODULE);
        ShowWindow(state.moduleEdit, SW_HIDE);
    }
    MakeChild(h, L"STATIC", L"Leave blank to use the setting in the main window.", SS_LEFT, 20, 422, 420, 18, 0);
    for (HWND picker : {state.weeklyFrom, state.weeklyTo, state.oneFromTime, state.oneToTime}) {
        SendMessageW(picker, DTM_SETFORMATW, 0, reinterpret_cast<LPARAM>(L"HH:mm")); // 24-hour, no seconds
    }

    LoadFromSchedule(state);

    EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);

    MSG msg;
    bool quit = false;
    while (!state.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                quit = true;
                PostQuitMessage(static_cast<int>(msg.wParam)); // let the main loop see it too
            }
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
    return state.ok;
}

// ---------------------------------------------------------------------------
// The list of entries
// ---------------------------------------------------------------------------

namespace {

constexpr wchar_t kListClassName[] = L"DVBridgeScheduleListDialog";

struct ListState {
    HWND hwnd = nullptr;
    HWND list = nullptr;
    HINSTANCE instance = nullptr;
    const wchar_t* networkName = L"";
    Bridge::Link link = Bridge::Link::DStar;
    std::vector<Bridge::ScheduleEntry> entries;
    const PickFn* pick = nullptr;
    bool done = false;
    bool ok = false;
};

std::wstring TargetText(const Bridge::ScheduleEntry& e) {
    std::wstring text = e.target.host.empty() ? std::wstring(L"(main window setting)") : e.target.host;
    if (e.target.module) text += std::wstring(L"  module ") + static_cast<wchar_t>(e.target.module);
    return text;
}

void FillList(ListState& s, int select) {
    ListView_DeleteAllItems(s.list);
    for (size_t i = 0; i < s.entries.size(); ++i) {
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = const_cast<wchar_t*>(s.entries[i].name.c_str());
        ListView_InsertItem(s.list, &item);
        std::wstring when = s.entries[i].when.Describe();
        ListView_SetItemText(s.list, static_cast<int>(i), 1, const_cast<wchar_t*>(when.c_str()));
        std::wstring target = TargetText(s.entries[i]);
        ListView_SetItemText(s.list, static_cast<int>(i), 2, const_cast<wchar_t*>(target.c_str()));
    }
    if (select >= 0 && select < static_cast<int>(s.entries.size())) {
        ListView_SetItemState(s.list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

int SelectedIndex(ListState& s) { return ListView_GetNextItem(s.list, -1, LVNI_SELECTED); }

void EditSelected(ListState& s) {
    int i = SelectedIndex(s);
    if (i < 0 || i >= static_cast<int>(s.entries.size())) return;
    Bridge::ScheduleEntry copy = s.entries[i];
    if (EditScheduleEntry(s.hwnd, s.instance, s.networkName, s.link, copy, *s.pick)) {
        s.entries[i] = copy;
        FillList(s, i);
    }
}

LRESULT CALLBACK ListProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ListState* s = reinterpret_cast<ListState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            break;
        }
        case WM_NOTIFY:
            if (s && reinterpret_cast<NMHDR*>(lParam)->idFrom == ID_LIST && reinterpret_cast<NMHDR*>(lParam)->code == NM_DBLCLK) {
                EditSelected(*s);
                return 0;
            }
            break;
        case WM_COMMAND:
            if (!s) break;
            switch (LOWORD(wParam)) {
                case ID_ADD: {
                    Bridge::ScheduleEntry fresh;
                    fresh.name = L"Schedule " + std::to_wstring(s->entries.size() + 1);
                    fresh.when.mode = Bridge::LinkSchedule::Mode::Weekly;
                    if (EditScheduleEntry(hwnd, s->instance, s->networkName, s->link, fresh, *s->pick)) {
                        s->entries.push_back(fresh);
                        FillList(*s, static_cast<int>(s->entries.size()) - 1);
                    }
                    return 0;
                }
                case ID_EDIT:
                    EditSelected(*s);
                    return 0;
                case ID_REMOVE: {
                    int i = SelectedIndex(*s);
                    if (i >= 0) {
                        s->entries.erase(s->entries.begin() + i);
                        FillList(*s, (std::min)(i, static_cast<int>(s->entries.size()) - 1));
                    }
                    return 0;
                }
                case ID_UP:
                case ID_DOWN: {
                    int i = SelectedIndex(*s);
                    int j = LOWORD(wParam) == ID_UP ? i - 1 : i + 1;
                    if (i >= 0 && j >= 0 && j < static_cast<int>(s->entries.size())) {
                        std::swap(s->entries[i], s->entries[j]);
                        FillList(*s, j);
                    }
                    return 0;
                }
                case IDOK:
                    s->ok = true;
                    s->done = true;
                    return 0;
                case IDCANCEL:
                    s->done = true;
                    return 0;
            }
            break;
        case WM_CLOSE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool EditScheduleList(HWND owner, HINSTANCE instance, const wchar_t* networkName, Bridge::Link link,
                      std::vector<Bridge::ScheduleEntry>& entries, const PickFn& pick) {
    static bool registered = false;
    if (!registered) {
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_DATE_CLASSES};
        InitCommonControlsEx(&icc);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ListProc;
        wc.hInstance = instance;
        wc.lpszClassName = kListClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        RegisterClassExW(&wc);
        registered = true;
    }

    ListState state;
    state.instance = instance;
    state.networkName = networkName;
    state.link = link;
    state.entries = entries;
    state.pick = &pick;

    const int clientW = 600, clientH = 330;
    RECT rc{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_DLGMODALFRAME);
    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    std::wstring title = std::wstring(L"Schedules - ") + networkName;
    state.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kListClassName, title.c_str(), style, ownerRect.left + 40,
                                 ownerRect.top + 60, rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, instance, &state);
    if (!state.hwnd) return false;
    HWND h = state.hwnd;

    MakeChild(h, L"STATIC",
              L"The first entry whose time is open decides where this network links. Outside every entry it stays unlinked. "
              L"With no entries the network is always linked to its main-window setting.",
              SS_LEFT, 12, 10, 576, 34, 0);
    state.list = MakeChild(h, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER,
                           12, 50, 576, 200, ID_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(state.list, LVS_EX_FULLROWSELECT);
    const wchar_t* heads[3] = {L"Name", L"When", L"Link to"};
    const int widths[3] = {150, 230, 180};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<wchar_t*>(heads[i]);
        col.cx = widths[i];
        ListView_InsertColumn(state.list, i, &col);
    }
    MakeChild(h, L"BUTTON", L"Add...", BS_PUSHBUTTON | WS_TABSTOP, 12, 262, 80, 26, ID_ADD);
    MakeChild(h, L"BUTTON", L"Edit...", BS_PUSHBUTTON | WS_TABSTOP, 98, 262, 80, 26, ID_EDIT);
    MakeChild(h, L"BUTTON", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, 184, 262, 80, 26, ID_REMOVE);
    MakeChild(h, L"BUTTON", L"Move up", BS_PUSHBUTTON | WS_TABSTOP, 290, 262, 80, 26, ID_UP);
    MakeChild(h, L"BUTTON", L"Move down", BS_PUSHBUTTON | WS_TABSTOP, 376, 262, 80, 26, ID_DOWN);
    MakeChild(h, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 420, 296, 84, 28, IDOK);
    MakeChild(h, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 510, 296, 84, 28, IDCANCEL);
    FillList(state, state.entries.empty() ? -1 : 0);

    EnableWindow(owner, FALSE);
    ShowWindow(h, SW_SHOW);
    UpdateWindow(h);

    MSG msg;
    bool quit = false;
    while (!state.done) {
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) {
                quit = true;
                PostQuitMessage(static_cast<int>(msg.wParam));
            }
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
    if (state.ok) entries = state.entries;
    return state.ok;
}

} // namespace BridgeGui
