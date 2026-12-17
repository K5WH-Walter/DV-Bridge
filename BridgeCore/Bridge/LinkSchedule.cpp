#include "LinkSchedule.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>

namespace Bridge {

namespace {

bool BrokenDown(std::time_t t, bool utc, std::tm& out) {
    return (utc ? gmtime_s(&out, &t) : localtime_s(&out, &t)) == 0;
}

// tm_wday: Sunday = 0. Ours: Monday = 0.
int MondayBasedDay(const std::tm& tm) { return (tm.tm_wday + 6) % 7; }

std::wstring TimeText(int minute) {
    wchar_t buffer[16];
    swprintf_s(buffer, L"%02d:%02d", (minute / 60) % 24, minute % 60);
    return buffer;
}

std::wstring DateTimeText(int64_t epoch, bool utc) {
    std::tm tm{};
    if (!BrokenDown(static_cast<std::time_t>(epoch), utc, tm)) return L"?";
    wchar_t buffer[32];
    swprintf_s(buffer, L"%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
               tm.tm_min);
    return buffer;
}

std::map<std::wstring, std::wstring> SplitPairs(const std::wstring& text) {
    std::map<std::wstring, std::wstring> pairs;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(L';', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring item = text.substr(pos, end - pos);
        size_t eq = item.find(L'=');
        if (eq != std::wstring::npos) pairs[item.substr(0, eq)] = item.substr(eq + 1);
        pos = end + 1;
    }
    return pairs;
}

} // namespace

bool LinkSchedule::IsActiveAt(std::time_t now) const {
    switch (mode) {
        case Mode::Always:
            return true;

        case Mode::OneTime:
            return static_cast<int64_t>(now) >= oneTimeStart && static_cast<int64_t>(now) < oneTimeEnd;

        case Mode::Weekly: {
            std::tm tm{};
            if (!BrokenDown(now, useUtc, tm)) return true; // never lock a link out on a clock failure
            const int day = MondayBasedDay(tm);
            const int minute = tm.tm_hour * 60 + tm.tm_min;
            auto dayOn = [&](int d) { return (days & (1u << ((d + 7) % 7))) != 0; };

            if (startMinute == endMinute) return dayOn(day); // whole days
            if (startMinute < endMinute) return dayOn(day) && minute >= startMinute && minute < endMinute;
            // Crosses midnight: the evening part belongs to today, the morning part to yesterday's window.
            return (dayOn(day) && minute >= startMinute) || (dayOn(day - 1) && minute < endMinute);
        }
    }
    return true;
}

std::wstring LinkSchedule::Describe() const {
    switch (mode) {
        case Mode::Always:
            return L"Always";
        case Mode::OneTime:
            if (oneTimeEnd <= oneTimeStart) return L"One time (not set)";
            return DateTimeText(oneTimeStart, useUtc) + L" to " + DateTimeText(oneTimeEnd, useUtc) +
                   (useUtc ? L" UTC" : L" local");
        case Mode::Weekly: {
            static const wchar_t* kNames[7] = {L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun"};
            std::wstring text;
            if ((days & 0x7F) == 0x7F) {
                text = L"Daily";
            } else if ((days & 0x7F) == 0) {
                text = L"No days";
            } else {
                for (int d = 0; d < 7; ++d) {
                    if (days & (1u << d)) {
                        if (!text.empty()) text += L' ';
                        text += kNames[d];
                    }
                }
            }
            text += L' ';
            text += (startMinute == endMinute) ? std::wstring(L"all day")
                                               : TimeText(startMinute) + L"-" + TimeText(endMinute);
            text += useUtc ? L" UTC" : L" local";
            return text;
        }
    }
    return L"Always";
}

std::wstring LinkSchedule::Serialize() const {
    const wchar_t* modeName = mode == Mode::Weekly ? L"weekly" : (mode == Mode::OneTime ? L"onetime" : L"always");
    return std::wstring(L"mode=") + modeName + L";days=" + std::to_wstring(days) + L";start=" +
           std::to_wstring(startMinute) + L";end=" + std::to_wstring(endMinute) + L";utc=" + (useUtc ? L"1" : L"0") +
           L";from=" + std::to_wstring(oneTimeStart) + L";to=" + std::to_wstring(oneTimeEnd);
}

LinkSchedule LinkSchedule::Parse(const std::wstring& text) {
    LinkSchedule s;
    auto pairs = SplitPairs(text);
    auto get = [&](const wchar_t* key) -> const std::wstring* {
        auto it = pairs.find(key);
        return it == pairs.end() ? nullptr : &it->second;
    };
    if (auto v = get(L"mode")) {
        if (*v == L"weekly") s.mode = Mode::Weekly;
        else if (*v == L"onetime") s.mode = Mode::OneTime;
        else s.mode = Mode::Always;
    }
    if (auto v = get(L"days")) s.days = static_cast<uint8_t>(_wtoi(v->c_str()) & 0x7F);
    if (auto v = get(L"start")) s.startMinute = (std::max)(0, (std::min)(1439, _wtoi(v->c_str())));
    if (auto v = get(L"end")) s.endMinute = (std::max)(0, (std::min)(1439, _wtoi(v->c_str())));
    if (auto v = get(L"utc")) s.useUtc = _wtoi(v->c_str()) != 0;
    if (auto v = get(L"from")) s.oneTimeStart = _wtoi64(v->c_str());
    if (auto v = get(L"to")) s.oneTimeEnd = _wtoi64(v->c_str());
    return s;
}

namespace {
// Percent-escape the characters that would confuse the ';' / '=' list format.
std::wstring Escape(const std::wstring& s) {
    std::wstring out;
    for (wchar_t ch : s) {
        if (ch == L'%' || ch == L';' || ch == L'=' || ch < 32) {
            wchar_t buf[8];
            swprintf_s(buf, L"%%%02X", static_cast<unsigned>(ch) & 0xFF);
            out += buf;
        } else {
            out += ch;
        }
    }
    return out;
}
std::wstring Unescape(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'%' && i + 2 < s.size()) {
            wchar_t hex[3] = {s[i + 1], s[i + 2], 0};
            wchar_t* end = nullptr;
            long v = wcstol(hex, &end, 16);
            if (end == hex + 2) {
                out += static_cast<wchar_t>(v);
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}
} // namespace

std::wstring ScheduleEntry::Serialize() const {
    std::wstring text = when.Serialize();
    text += L";name=" + Escape(name);
    text += L";host=" + Escape(target.host);
    if (target.module) text += std::wstring(L";module=") + static_cast<wchar_t>(target.module);
    return text;
}

ScheduleEntry ScheduleEntry::Parse(const std::wstring& text) {
    ScheduleEntry e;
    e.when = LinkSchedule::Parse(text);
    auto pairs = SplitPairs(text);
    if (auto it = pairs.find(L"name"); it != pairs.end()) e.name = Unescape(it->second);
    if (auto it = pairs.find(L"host"); it != pairs.end()) e.target.host = Unescape(it->second);
    if (auto it = pairs.find(L"module"); it != pairs.end() && !it->second.empty()) {
        e.target.module = static_cast<char>(it->second[0]);
    }
    return e;
}

} // namespace Bridge
