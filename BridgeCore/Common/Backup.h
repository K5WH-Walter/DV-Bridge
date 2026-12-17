#pragma once

#include <string>

namespace Bridge::Backup {

struct Result {
    bool ok = false;
    std::wstring message;
    int files = 0;
};

// The folder holding config.ini and the small data files (%APPDATA%\DStarYSFBridge).
std::wstring DataDir();

// Writes the settings (config.ini, with its schedules and encrypted passwords) and the small
// lookup files into ONE backup file. The big downloadable lists (EchoLink stations, AllStar
// nodes) are left out: they refill themselves.
Result Create(const std::wstring& backupFile, const std::wstring& dataDir);

// Checks the whole backup first, then puts its files back. The current config.ini is kept
// next to it as config.ini.before-restore.
Result Restore(const std::wstring& backupFile, const std::wstring& dataDir);

} // namespace Bridge::Backup
