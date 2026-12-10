#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Bridge::M17 {

struct ReflectorInfo {
    std::string name; // e.g. "M17-555"
    std::string host;
    uint16_t port = 17000;
};

// The public M17 reflector directory (Pi-Star's M17_Hosts.txt, generated from
// dvref.com). Load() reads the local cache and always contains at least the
// built-in default (M17-555), so the GUI works with no network. Refresh()
// downloads a fresh copy into the cache; call it from a background thread.
class ReflectorList {
public:
    static std::vector<ReflectorInfo> Load();
    static bool Refresh();

    // Parses the tab-separated list format ("name<TAB>host<TAB>port", '#' comments).
    static std::vector<ReflectorInfo> Parse(const std::string& text);

    static ReflectorInfo DefaultReflector(); // M17-555, m17.ne5ie.com:17000
    static std::wstring CachePath();
};

} // namespace Bridge::M17
