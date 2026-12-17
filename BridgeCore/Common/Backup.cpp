#include "Backup.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#include "IniConfig.h"

namespace Bridge::Backup {

namespace {

// Only these names are ever written on restore - a backup file can never place a file anywhere else.
const wchar_t* const kFiles[] = {L"config.ini", L"dmr_ids.ini", L"M17_Hosts.txt"};
constexpr char kMagic[] = "DV-BRIDGE-BACKUP 1\n";

struct Entry {
    std::wstring name;
    std::string data;
};

bool ReadFile(const std::wstring& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool WriteFile(const std::wstring& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

bool Allowed(const std::wstring& name) {
    for (const wchar_t* f : kFiles) {
        if (name == f) return true;
    }
    return false;
}

} // namespace

std::wstring DataDir() {
    std::wstring ini = IniConfig::DefaultPath();
    size_t slash = ini.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : ini.substr(0, slash);
}

Result Create(const std::wstring& backupFile, const std::wstring& dataDir) {
    Result r;
    std::string blob = kMagic;
    for (const wchar_t* name : kFiles) {
        std::string data;
        if (!ReadFile(dataDir + L"\\" + name, data)) {
            if (std::wstring(name) == L"config.ini") {
                r.message = L"There is no config.ini to back up yet.";
                return r;
            }
            continue; // optional files may not exist
        }
        std::string narrow(name, name + wcslen(name));
        blob += narrow + "\n" + std::to_string(data.size()) + "\n" + data;
        ++r.files;
    }
    if (!WriteFile(backupFile, blob)) {
        r.message = L"Could not write the backup file.";
        return r;
    }
    r.ok = true;
    r.message = L"Backed up " + std::to_wstring(r.files) + L" files.";
    return r;
}

Result Restore(const std::wstring& backupFile, const std::wstring& dataDir) {
    Result r;
    std::string blob;
    if (!ReadFile(backupFile, blob)) {
        r.message = L"Could not read the backup file.";
        return r;
    }
    const size_t magicLen = sizeof(kMagic) - 1;
    if (blob.compare(0, magicLen, kMagic) != 0) {
        r.message = L"This is not a DV-Bridge backup file.";
        return r;
    }

    // Parse everything before touching anything on disk.
    std::vector<Entry> entries;
    size_t pos = magicLen;
    while (pos < blob.size()) {
        size_t nl1 = blob.find('\n', pos);
        if (nl1 == std::string::npos) break;
        std::string name = blob.substr(pos, nl1 - pos);
        size_t nl2 = blob.find('\n', nl1 + 1);
        if (nl2 == std::string::npos) {
            r.message = L"The backup file is damaged.";
            return r;
        }
        size_t size = 0;
        try {
            size = static_cast<size_t>(std::stoull(blob.substr(nl1 + 1, nl2 - nl1 - 1)));
        } catch (...) {
            r.message = L"The backup file is damaged.";
            return r;
        }
        if (nl2 + 1 + size > blob.size()) {
            r.message = L"The backup file is damaged (cut short).";
            return r;
        }
        Entry e;
        e.name = std::wstring(name.begin(), name.end());
        e.data = blob.substr(nl2 + 1, size);
        if (!Allowed(e.name)) {
            r.message = L"The backup contains a file this program does not restore: " + e.name;
            return r;
        }
        entries.push_back(std::move(e));
        pos = nl2 + 1 + size;
    }
    bool hasConfig = false;
    for (const Entry& e : entries) hasConfig = hasConfig || e.name == L"config.ini";
    if (!hasConfig) {
        r.message = L"The backup has no settings (config.ini) in it.";
        return r;
    }

    // Keep what is there now, in case the restore was a mistake.
    std::string current;
    if (ReadFile(dataDir + L"\\config.ini", current)) WriteFile(dataDir + L"\\config.ini.before-restore", current);

    for (const Entry& e : entries) {
        if (!WriteFile(dataDir + L"\\" + e.name, e.data)) {
            r.message = L"Could not write " + e.name + L".";
            return r;
        }
        ++r.files;
    }
    r.ok = true;
    r.message = L"Restored " + std::to_wstring(r.files) + L" files.";
    return r;
}

} // namespace Bridge::Backup
