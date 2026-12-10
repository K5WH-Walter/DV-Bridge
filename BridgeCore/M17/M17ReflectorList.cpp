#include "M17ReflectorList.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "../Common/IniConfig.h"
#include "../Common/Logger.h"

#pragma comment(lib, "winhttp.lib")

namespace Bridge::M17 {

namespace {

std::string HttpsGet(const wchar_t* host, const wchar_t* path) {
    std::string body;
    HINTERNET session = WinHttpOpen(L"DStarYSFBridge/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return body;
    WinHttpSetTimeouts(session, 4000, 4000, 4000, 8000);
    HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buffer[4096];
            DWORD read = 0;
            while (body.size() < 1024 * 1024 && WinHttpReadData(request, buffer, sizeof(buffer), &read) && read > 0) {
                body.append(buffer, read);
            }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

std::string ReadFileText(const std::wstring& path) {
    std::string text;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return text;
    char buffer[4096];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) text.append(buffer, n);
    fclose(f);
    return text;
}

bool WriteFileText(const std::wstring& path, const std::string& text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    fclose(f);
    return ok;
}

} // namespace

ReflectorInfo ReflectorList::DefaultReflector() { return ReflectorInfo{"M17-555", "m17.ne5ie.com", 17000}; }

std::wstring ReflectorList::CachePath() {
    std::wstring ini = IniConfig::DefaultPath(); // ...\DStarYSFBridge\config.ini
    size_t slash = ini.find_last_of(L'\\');
    return (slash == std::wstring::npos ? L"" : ini.substr(0, slash + 1)) + L"M17_Hosts.txt";
}

std::vector<ReflectorInfo> ReflectorList::Parse(const std::string& text) {
    std::vector<ReflectorInfo> list;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        ReflectorInfo info;
        info.name = line.substr(0, t1);
        info.host = line.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1);
        if (t2 != std::string::npos) {
            int port = atoi(line.c_str() + t2 + 1);
            if (port > 0 && port < 65536) info.port = static_cast<uint16_t>(port);
        }
        if (info.name.empty() || info.host.empty()) continue;
        list.push_back(std::move(info));
    }
    std::sort(list.begin(), list.end(), [](const ReflectorInfo& a, const ReflectorInfo& b) { return a.name < b.name; });
    return list;
}

std::vector<ReflectorInfo> ReflectorList::Load() {
    std::vector<ReflectorInfo> list = Parse(ReadFileText(CachePath()));
    ReflectorInfo def = DefaultReflector();
    bool haveDefault = std::any_of(list.begin(), list.end(), [&](const ReflectorInfo& r) { return r.name == def.name; });
    if (!haveDefault) {
        list.push_back(def);
        std::sort(list.begin(), list.end(),
                  [](const ReflectorInfo& a, const ReflectorInfo& b) { return a.name < b.name; });
    }
    return list;
}

bool ReflectorList::Refresh() {
    std::string body = HttpsGet(L"www.pistar.uk", L"/downloads/M17_Hosts.txt");
    if (Parse(body).size() < 5) {
        Logger::Instance().Warning(L"M17 reflector list download failed; using the cached/built-in list");
        return false;
    }
    if (!WriteFileText(CachePath(), body)) return false;
    Logger::Instance().Info(L"M17 reflector list updated (" + std::to_wstring(Parse(body).size()) + L" reflectors)");
    return true;
}

} // namespace Bridge::M17
