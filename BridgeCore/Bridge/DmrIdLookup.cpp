#include "DmrIdLookup.h"

#include <windows.h>
#include <winhttp.h>

#include "../Common/IniConfig.h"
#include "../Common/Logger.h"

#pragma comment(lib, "winhttp.lib")

namespace Bridge {

namespace {

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// Pulls the first "callsign":"XXXX" value out of the API's JSON reply and
// accepts it only if it looks like a plain callsign.
std::string ParseCallsign(const std::string& body) {
    const std::string key = "\"callsign\":\"";
    size_t pos = body.find(key);
    if (pos == std::string::npos) return {};
    pos += key.size();
    size_t end = body.find('"', pos);
    if (end == std::string::npos || end - pos < 3 || end - pos > 8) return {};
    std::string cs = body.substr(pos, end - pos);
    for (char& ch : cs) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '/')) return {};
    }
    return cs;
}

std::string HttpGet(const std::wstring& host, const std::wstring& path) {
    std::string body;
    HINTERNET session = WinHttpOpen(L"DStarYSFBridge/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return body;
    WinHttpSetTimeouts(session, 1000, 1000, 1000, 1500);
    HINTERNET connect = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buffer[2048];
            DWORD read = 0;
            while (body.size() < 65536 && WinHttpReadData(request, buffer, sizeof(buffer), &read) && read > 0) {
                body.append(buffer, read);
            }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

} // namespace

DmrIdLookup::DmrIdLookup() {
    std::wstring ini = IniConfig::DefaultPath(); // ...\DStarYSFBridge\config.ini
    size_t slash = ini.find_last_of(L'\\');
    m_filePath = (slash == std::wstring::npos ? L"" : ini.substr(0, slash + 1)) + L"dmr_ids.ini";
}

bool DmrIdLookup::LooksLikeDmrId(const std::string& s) {
    if (s.size() < 4 || s.size() > 9) return false;
    for (char ch : s) {
        if (ch < '0' || ch > '9') return false;
    }
    return true;
}

bool DmrIdLookup::TryGetCached(const std::string& id, std::string& callsign) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_cache.find(id);
    if (it != m_cache.end()) {
        callsign = it->second;
        return true;
    }
    IniConfig ini(m_filePath);
    std::wstring stored = ini.GetString(L"DmrIds", Widen(id), L"");
    if (!stored.empty()) {
        callsign.clear();
        for (wchar_t ch : stored) callsign.push_back(static_cast<char>(ch));
        m_cache[id] = callsign;
        return true;
    }
    return false;
}

std::string DmrIdLookup::Fetch(const std::string& id) {
    std::string callsign;
    if (!LooksLikeDmrId(id)) return callsign;

    std::string body = HttpGet(L"radioid.net", L"/api/dmr/user/?id=" + Widen(id));
    callsign = ParseCallsign(body);

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!callsign.empty()) {
        m_cache[id] = callsign;
        IniConfig ini(m_filePath);
        ini.SetString(L"DmrIds", Widen(id), Widen(callsign));
        Logger::Instance().Info(L"DMR ID " + Widen(id) + L" = " + Widen(callsign) + L" (RadioID.net)");
    } else if (!body.empty()) {
        m_cache[id] = ""; // the lookup worked but the ID isn't registered: don't ask again this run
        Logger::Instance().Info(L"DMR ID " + Widen(id) + L" not found on RadioID.net");
    } else {
        Logger::Instance().Warning(L"DMR ID lookup for " + Widen(id) + L" failed (no/slow network reply)");
    }
    return callsign;
}

} // namespace Bridge
