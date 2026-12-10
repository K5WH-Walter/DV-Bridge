#include "IniConfig.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace Bridge {

std::wstring IniConfig::DefaultPath() {
    PWSTR appDataPath = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appDataPath))) {
        std::wstring dir = std::wstring(appDataPath) + L"\\DStarYSFBridge";
        CoTaskMemFree(appDataPath);
        CreateDirectoryW(dir.c_str(), nullptr);
        result = dir + L"\\config.ini";
    } else {
        result = L".\\config.ini";
    }
    return result;
}

IniConfig::IniConfig(std::wstring path) : m_path(std::move(path)) {}

std::wstring IniConfig::GetString(const std::wstring& section, const std::wstring& key,
                                   const std::wstring& defaultValue) const {
    wchar_t buffer[512]{};
    GetPrivateProfileStringW(section.c_str(), key.c_str(), defaultValue.c_str(),
                              buffer, _countof(buffer), m_path.c_str());
    return std::wstring(buffer);
}

int IniConfig::GetInt(const std::wstring& section, const std::wstring& key, int defaultValue) const {
    return static_cast<int>(GetPrivateProfileIntW(section.c_str(), key.c_str(), defaultValue, m_path.c_str()));
}

void IniConfig::SetString(const std::wstring& section, const std::wstring& key, const std::wstring& value) {
    WritePrivateProfileStringW(section.c_str(), key.c_str(), value.c_str(), m_path.c_str());
}

void IniConfig::SetInt(const std::wstring& section, const std::wstring& key, int value) {
    SetString(section, key, std::to_wstring(value));
}

} // namespace Bridge
