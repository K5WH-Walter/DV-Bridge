#pragma once

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace Bridge {

// When a network link is allowed to be up. Every network has one; the bridge
// connects the link when the schedule says "active" and disconnects it when
// the window ends (a transmission in progress is closed cleanly first).
struct LinkSchedule {
    enum class Mode {
        Always,  // no restriction
        Weekly,  // chosen days of the week, between a start and an end time of day
        OneTime, // a single date/time range
    };

    Mode mode = Mode::Always;

    // Weekly: bit 0 = Monday ... bit 6 = Sunday.
    uint8_t days = 0x7F;
    // Weekly: minutes after midnight. If end <= start the window runs past
    // midnight into the next day (and belongs to the day it started on).
    // start == end means the whole day.
    int startMinute = 20 * 60;
    int endMinute = 21 * 60 + 30;

    // OneTime: absolute range, seconds since the Unix epoch (UTC), [start, end).
    int64_t oneTimeStart = 0;
    int64_t oneTimeEnd = 0;

    // Weekly times are read as UTC instead of the PC's local time.
    bool useUtc = false;

    bool IsActiveAt(std::time_t now) const;

    // A short human description, e.g. "Mon Wed 20:00-21:30 local".
    std::wstring Describe() const;

    // Round-trips through the ini file as one line.
    std::wstring Serialize() const;
    static LinkSchedule Parse(const std::wstring& text);
};

// Where a link connects while a schedule entry is in force. An empty host / zero
// module / zero port means "use the main window's setting for that network".
struct LinkTarget {
    std::wstring host; // D-Star/YSF host, M17 reflector name or host, EchoLink station
    uint16_t port = 0; // M17 only (filled in when the bridge starts)
    char module = 0;   // D-Star / M17 module letter

    bool operator==(const LinkTarget& o) const { return host == o.host && port == o.port && module == o.module; }
    bool operator!=(const LinkTarget& o) const { return !(*this == o); }
};

// One named line of a network's schedule: when it applies and where to link.
// With several entries on a network, the first one whose time window is open
// decides the link; between windows the network stays unlinked.
struct ScheduleEntry {
    std::wstring name;
    LinkSchedule when;
    LinkTarget target;

    std::wstring Serialize() const;
    static ScheduleEntry Parse(const std::wstring& text);
};

} // namespace Bridge
