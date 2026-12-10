#pragma once

#include <cstdint>
#include <string>

namespace Bridge {

// Thin wrapper over GetPrivateProfileString/WritePrivateProfileString for the
// app's settings file at %APPDATA%\DStarYSFBridge\config.ini. No third-party
// INI library needed - these Win32 APIs handle section/key parsing directly.
class IniConfig {
public:
    // Resolves and creates (if needed) %APPDATA%\DStarYSFBridge, returning the
    // full path to config.ini within it.
    static std::wstring DefaultPath();

    explicit IniConfig(std::wstring path);

    std::wstring GetString(const std::wstring& section, const std::wstring& key,
                            const std::wstring& defaultValue = L"") const;
    int GetInt(const std::wstring& section, const std::wstring& key, int defaultValue = 0) const;

    void SetString(const std::wstring& section, const std::wstring& key, const std::wstring& value);
    void SetInt(const std::wstring& section, const std::wstring& key, int value);

private:
    std::wstring m_path;
};

} // namespace Bridge
