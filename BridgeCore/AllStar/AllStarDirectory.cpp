#define NOMINMAX
#include "AllStarDirectory.h"

#include <windows.h>
#include <winhttp.h>
#include <windns.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "../Common/IniConfig.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "dnsapi.lib")

namespace Bridge::AllStar::Directory {

namespace {

struct HttpReply {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

HttpReply Http(const wchar_t* verb, const wchar_t* host, const wchar_t* path, const std::string& postBody,
               size_t maxBytes, int timeoutMs) {
    HttpReply r;
    HINTERNET session = WinHttpOpen(L"DV-Bridge/1.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        r.error = "WinHTTP is not available";
        return r;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs * 2);
    HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, verb, path, nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    if (request) {
        const wchar_t* headers = postBody.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : L"Content-Type: application/json";
        const DWORD headerLen = postBody.empty() ? 0 : static_cast<DWORD>(-1);
        BOOL sent = WinHttpSendRequest(request, headers, headerLen,
                                       postBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(postBody.data()),
                                       static_cast<DWORD>(postBody.size()), static_cast<DWORD>(postBody.size()), 0);
        if (sent && WinHttpReceiveResponse(request, nullptr)) {
            DWORD code = 0, size = sizeof(code);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
            r.status = static_cast<int>(code);
            char buffer[16384];
            DWORD read = 0;
            while (r.body.size() < maxBytes && WinHttpReadData(request, buffer, sizeof(buffer), &read) && read > 0) {
                r.body.append(buffer, read);
            }
            r.ok = true;
        } else {
            r.error = "could not reach " + std::string(host, host + wcslen(host)) + " (error " + std::to_string(GetLastError()) + ")";
        }
    } else {
        r.error = "could not open the connection";
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return r;
}

std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (static_cast<unsigned char>(c) < 32) out += ' ';
        else out += c;
    }
    return out;
}

// Value of  "key": <number>  or  "key": "<string>"  in a flat-ish JSON text.
bool JsonFind(const std::string& body, const std::string& key, std::string& value) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t')) ++pos;
    if (pos >= body.size()) return false;
    if (body[pos] == '"') {
        ++pos;
        size_t end = body.find('"', pos);
        if (end == std::string::npos) return false;
        value = body.substr(pos, end - pos);
    } else {
        size_t end = pos;
        while (end < body.size() && body[end] != ',' && body[end] != '}' && body[end] != ' ') ++end;
        value = body.substr(pos, end - pos);
    }
    return true;
}

} // namespace

std::vector<NodeInfo> ParseNodeList(const std::string& body) {
    std::vector<NodeInfo> list;
    std::stringstream ss(body);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        std::stringstream ls(line);
        std::string part;
        while (std::getline(ls, part, '|')) f.push_back(part);
        if (f.empty()) continue;
        std::string node = Trim(f[0]);
        if (node.empty() || node.find_first_not_of("0123456789") != std::string::npos) continue;
        NodeInfo n;
        n.node = node;
        if (f.size() > 1) n.callsign = Trim(f[1]);
        if (f.size() > 2) n.description = Trim(f[2]);
        if (f.size() > 3) n.location = Trim(f[3]);
        list.push_back(std::move(n));
    }
    return list;
}

FetchResult FetchNodes(std::vector<NodeInfo>& out) {
    FetchResult result;
    HttpReply r = Http(L"GET", L"allmondb.allstarlink.org", L"/allmondb.php", "", 8u * 1024 * 1024, 8000);
    if (!r.ok) {
        result.message = r.error;
        return result;
    }
    if (r.status != 200) {
        result.message = "the node list server answered " + std::to_string(r.status);
        return result;
    }
    out = ParseNodeList(r.body);
    if (out.size() < 100) {
        result.message = "the node list looked empty";
        return result;
    }
    result.ok = true;
    return result;
}

std::wstring CachePath() {
    std::wstring ini = IniConfig::DefaultPath();
    size_t slash = ini.find_last_of(L'\\');
    return (slash == std::wstring::npos ? L"" : ini.substr(0, slash + 1)) + L"AllStar_Nodes.txt";
}

std::vector<NodeInfo> LoadCache() {
    std::ifstream in(CachePath(), std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    return ParseNodeList(buffer.str());
}

void SaveCache(const std::vector<NodeInfo>& nodes) {
    std::ofstream out(CachePath(), std::ios::trunc | std::ios::binary);
    for (const NodeInfo& n : nodes) {
        auto clean = [](std::string s) { std::replace(s.begin(), s.end(), '|', '/'); std::replace(s.begin(), s.end(), '\n', ' '); return s; };
        out << n.node << '|' << clean(n.callsign) << '|' << clean(n.description) << '|' << clean(n.location) << '\n';
    }
}

double CacheAgeHours() {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(CachePath().c_str(), GetFileExInfoStandard, &info)) return 1e9;
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER a, b;
    a.LowPart = nowFt.dwLowDateTime; a.HighPart = nowFt.dwHighDateTime;
    b.LowPart = info.ftLastWriteTime.dwLowDateTime; b.HighPart = info.ftLastWriteTime.dwHighDateTime;
    return static_cast<double>(a.QuadPart - b.QuadPart) / 1e7 / 3600.0;
}

bool ResolveNode(const std::string& node, Address& out, std::string& error) {
    if (node.empty() || node.find_first_not_of("0123456789") != std::string::npos) {
        error = "\"" + node + "\" is not a node number";
        return false;
    }
    const std::string name = node + ".nodes.allstarlink.org";
    std::wstring wname(name.begin(), name.end());
    PDNS_RECORD records = nullptr;
    DNS_STATUS status = DnsQuery_W(wname.c_str(), DNS_TYPE_TEXT, DNS_QUERY_STANDARD, nullptr, &records, nullptr);
    if (status != 0 || !records) {
        error = "node " + node + " is not registered with AllStarLink (no DNS entry)";
        return false;
    }
    std::string ip;
    int port = 4569;
    for (PDNS_RECORDW rec = reinterpret_cast<PDNS_RECORDW>(records); rec; rec = rec->pNext) {
        if (rec->wType != DNS_TYPE_TEXT) continue;
        for (DWORD i = 0; i < rec->Data.TXT.dwStringCount; ++i) {
            std::wstring w = rec->Data.TXT.pStringArray[i] ? rec->Data.TXT.pStringArray[i] : L"";
            std::string s(w.begin(), w.end());
            if (s.rfind("IP=", 0) == 0) ip = s.substr(3);
            else if (s.rfind("PT=", 0) == 0) port = atoi(s.c_str() + 3);
        }
    }
    DnsRecordListFree(records, DnsFreeRecordList);
    if (ip.empty()) {
        error = "node " + node + " has no address published";
        return false;
    }
    out.ip = ip;
    out.port = static_cast<uint16_t>(port > 0 && port < 65536 ? port : 4569);
    return true;
}

std::string BuildRegisterJson(const std::string& node, const std::string& password, uint16_t port) {
    return "{\"port\":" + std::to_string(port) + ",\"data\":{\"nodes\":{\"" + JsonEscape(node) + "\":{\"node\":\"" +
           JsonEscape(node) + "\",\"passwd\":\"" + JsonEscape(password) + "\",\"remote\":0}}}}";
}

RegisterResult ParseRegisterReply(const std::string& body) {
    RegisterResult r;
    std::string value;
    if (JsonFind(body, "ipaddr", value)) r.perceivedIp = value;
    if (JsonFind(body, "refresh", value)) {
        int n = atoi(value.c_str());
        if (n >= 20 && n <= 3600) r.refreshSeconds = n;
    }
    if (body.find("successfully registered") != std::string::npos) {
        r.ok = true;
        return r;
    }
    // Whatever the server said about the failure.
    size_t pos = body.find("\"data\"");
    std::string detail = pos == std::string::npos ? body : body.substr(pos);
    if (detail.size() > 160) detail.resize(160);
    r.message = detail.empty() ? "the server did not accept the registration" : detail;
    return r;
}

RegisterResult Register(const Settings& settings) {
    RegisterResult r;
    const std::string json = BuildRegisterJson(settings.node, settings.password, settings.localPort);
    HttpReply http = Http(L"POST", L"register.allstarlink.org", L"/", json, 64 * 1024, 15000);
    if (!http.ok) {
        r.message = http.error;
        return r;
    }
    r = ParseRegisterReply(http.body);
    if (!r.ok && http.status != 200) r.message = "AllStarLink answered " + std::to_string(http.status) + (r.message.empty() ? "" : ": " + r.message);
    return r;
}

} // namespace Bridge::AllStar::Directory
