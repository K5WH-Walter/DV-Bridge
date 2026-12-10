#pragma once

#include <map>
#include <mutex>
#include <string>

namespace Bridge {

// Resolves a DMR radio ID (digits) to a callsign through RadioID.net's per-ID
// API (https://radioid.net/api/dmr/user/?id=N - a ~1 KB JSON reply, no bulk
// database download). Answers are remembered in memory and in
// %APPDATA%\DStarYSFBridge\dmr_ids.ini, so each ID is looked up over the
// network at most once, and unknown IDs are retried at most once per run.
class DmrIdLookup {
public:
    DmrIdLookup();

    // True if `s` looks like a DMR ID: 4-9 digits and nothing else.
    static bool LooksLikeDmrId(const std::string& s);

    // Cache only (never touches the network). Returns false if not yet known.
    // A known-unresolvable ID returns true with an empty callsign.
    bool TryGetCached(const std::string& id, std::string& callsign);

    // Network lookup with short timeouts (~1.5 s worst case); caches the result.
    // Returns the callsign, or an empty string if it could not be resolved.
    std::string Fetch(const std::string& id);

private:
    std::mutex m_mutex;
    std::map<std::string, std::string> m_cache;
    std::wstring m_filePath;
};

} // namespace Bridge
