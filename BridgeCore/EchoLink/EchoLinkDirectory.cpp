#include "EchoLinkDirectory.h"

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

#include "../Common/IniConfig.h"
#include "../Common/Logger.h"

#pragma comment(lib, "ws2_32.lib")

namespace Bridge::EchoLink::Directory {

namespace {

struct WinsockRef {
    WinsockRef() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockRef() { WSACleanup(); }
};

std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string Upper(std::string s) {
    for (char& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string LocalTimeHHMM() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", tm.tm_hour, tm.tm_min);
    return buffer;
}

std::string Truncate(const std::string& s, size_t n) { return s.size() > n ? s.substr(0, n) : s; }

} // namespace

TcpExchangeFn DirectExchange() {
    return [](const std::string& host, uint16_t port, const std::string& request,
              const std::function<bool(const std::string&)>& complete, int timeoutMs, std::string& reply,
              std::string& error) -> bool {
        WinsockRef winsock;
        reply.clear();

        // The directory name has several A records; try each in turn.
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list) != 0 || !list) {
            error = "cannot resolve " + host;
            return false;
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        auto msLeft = [&] {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            return static_cast<int>(std::max<long long>(0, left.count()));
        };

        SOCKET sock = INVALID_SOCKET;
        for (addrinfo* ai = list; ai && sock == INVALID_SOCKET; ai = ai->ai_next) {
            SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            u_long nonBlocking = 1;
            ioctlsocket(s, FIONBIO, &nonBlocking);
            connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
            fd_set writeSet, errSet;
            FD_ZERO(&writeSet);
            FD_ZERO(&errSet);
            FD_SET(s, &writeSet);
            FD_SET(s, &errSet);
            int wait = std::min(msLeft(), 6000);
            timeval tv{wait / 1000, (wait % 1000) * 1000};
            if (select(0, nullptr, &writeSet, &errSet, &tv) > 0 && FD_ISSET(s, &writeSet)) {
                sock = s;
            } else {
                closesocket(s);
            }
        }
        freeaddrinfo(list);
        if (sock == INVALID_SOCKET) {
            error = "cannot connect to " + host + ":" + std::to_string(port);
            return false;
        }
        u_long blocking = 0;
        ioctlsocket(sock, FIONBIO, &blocking);

        if (send(sock, request.data(), static_cast<int>(request.size()), 0) == SOCKET_ERROR) {
            error = "send to the directory failed";
            closesocket(sock);
            return false;
        }

        bool ok = false;
        while (msLeft() > 0) {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(sock, &readSet);
            int wait = msLeft();
            timeval tv{wait / 1000, (wait % 1000) * 1000};
            int ready = select(0, &readSet, nullptr, nullptr, &tv);
            if (ready <= 0) break;
            char buffer[4096];
            int n = recv(sock, buffer, sizeof(buffer), 0);
            if (n <= 0) { // closed by the server: whatever we have is the whole reply
                ok = !reply.empty();
                break;
            }
            reply.append(buffer, buffer + n);
            if (complete && complete(reply)) {
                ok = true;
                break;
            }
        }
        closesocket(sock);
        if (!ok && error.empty()) error = reply.empty() ? "the directory did not answer" : "incomplete reply from the directory";
        return ok;
    };
}

StationKind KindOf(const std::string& callsign) {
    auto endsWith = [&](const char* suffix) {
        size_t n = strlen(suffix);
        return callsign.size() >= n && callsign.compare(callsign.size() - n, n, suffix) == 0;
    };
    if (endsWith("-L")) return StationKind::Link;
    if (endsWith("-R")) return StationKind::Repeater;
    if (!callsign.empty() && callsign[0] == '*') return StationKind::Conference;
    return StationKind::Station;
}

std::string BuildLoginRequest(const Settings& settings, Presence presence, const std::string& localTime) {
    const std::string head = "l" + Upper(settings.callsign) + "\254\254" + settings.password + "\015";
    const std::string desc = Truncate(settings.description, 27);
    switch (presence) {
        case Presence::Online: return head + "ONLINE3.38(" + localTime + ")\015" + desc + "\015";
        case Presence::Busy: return head + "BUSY3.40(" + localTime + ")\015" + desc + "\015";
        case Presence::Offline: break;
    }
    return head + "OFF-V3.40\015" + desc + "\015";
}

Result Login(const Settings& settings, Presence presence, const TcpExchangeFn& exchange, int timeoutMs) {
    Result result;
    std::string request = BuildLoginRequest(settings, presence, LocalTimeHHMM());
    std::string reply, error;
    // The reply is a short "OK"; anything else is text for the user (bad password, being validated, ...).
    auto complete = [](const std::string& r) {
        return r.compare(0, 2, "OK") == 0 || r.find("+++") != std::string::npos;
    };
    if (!exchange(settings.directoryHost, kPort, request, complete, timeoutMs, reply, error)) {
        result.message = error;
        return result;
    }
    if (reply.compare(0, 2, "OK") == 0) {
        result.ok = true;
        result.message = "OK";
        return result;
    }
    // A refusal arrives in the station-list format: pull the readable lines out of it.
    std::vector<Station> ignored;
    std::string serverMessage;
    if (ParseStationList(reply, ignored, serverMessage) && !serverMessage.empty()) {
        result.message = Trim(serverMessage);
    } else {
        std::string printable;
        for (char c : reply) printable.push_back((c >= 32 && c < 127) ? c : ' ');
        result.message = Trim(printable);
    }
    if (result.message.empty()) result.message = "the directory refused the login";
    return result;
}

bool ParseStationList(const std::string& reply, std::vector<Station>& stations, std::string& serverMessage) {
    stations.clear();
    serverMessage.clear();

    std::vector<std::string> lines;
    {
        size_t pos = 0;
        while (pos <= reply.size()) {
            size_t nl = reply.find('\n', pos);
            if (nl == std::string::npos) {
                lines.push_back(reply.substr(pos));
                break;
            }
            lines.push_back(reply.substr(pos, nl - pos));
            pos = nl + 1;
        }
    }
    if (lines.size() < 2 || lines[0] != "@@@") return false;

    int count = atoi(lines[1].c_str());
    size_t i = 2;
    for (int n = 0; n < count && i + 3 < lines.size() + 0; ++n, i += 4) {
        if (i + 3 >= lines.size()) break;
        Station st;
        st.callsign = lines[i];
        st.description = lines[i + 1];
        st.id = atoi(lines[i + 2].c_str());
        st.ip = Trim(lines[i + 3]);
        if (st.callsign == ".") continue;                                     // a header line from the server
        if (st.callsign == " ") {                                             // free text from the server
            serverMessage += Trim(st.description) + "\n";
            continue;
        }
        st.callsign = Trim(st.callsign);
        if (st.callsign.empty()) continue;
        st.kind = KindOf(st.callsign);
        stations.push_back(std::move(st));
    }
    // Messages ("Incorrect password") use the "." entries; collect those too.
    for (size_t k = 2; k + 3 < lines.size(); k += 4) {
        if (lines[k] == ".") {
            std::string text = Trim(lines[k + 1]);
            size_t bracket = text.find("[");
            if (bracket != std::string::npos) text = Trim(text.substr(0, bracket));
            if (!text.empty() && serverMessage.find(text) == std::string::npos) serverMessage = text + "\n" + serverMessage;
        }
    }
    return true;
}

Result FetchStations(const Settings& settings, const TcpExchangeFn& exchange, std::vector<Station>& stations) {
    Result result;
    std::string reply, error;
    auto complete = [](const std::string& r) { return r.size() >= 3 && r.find("\n+++") != std::string::npos; };
    if (!exchange(settings.directoryHost, kPort, "s", complete, 60000, reply, error)) {
        result.message = error;
        return result;
    }
    std::string serverMessage;
    if (!ParseStationList(reply, stations, serverMessage)) {
        result.message = "unexpected reply to the station list request";
        return result;
    }
    result.ok = true;
    result.message = Trim(serverMessage);
    return result;
}

std::wstring CachePath() {
    std::wstring ini = IniConfig::DefaultPath();
    size_t slash = ini.find_last_of(L'\\');
    return (slash == std::wstring::npos ? L"" : ini.substr(0, slash + 1)) + L"EchoLink_Stations.txt";
}

std::vector<Station> LoadCache() {
    std::vector<Station> list;
    std::ifstream in(CachePath());
    std::string line;
    while (std::getline(in, line)) {
        std::stringstream ss(line);
        Station st;
        std::string id;
        if (std::getline(ss, st.callsign, '|') && std::getline(ss, st.description, '|') && std::getline(ss, st.ip, '|')) {
            st.kind = KindOf(st.callsign);
            list.push_back(std::move(st));
        }
    }
    return list;
}

void SaveCache(const std::vector<Station>& stations) {
    std::ofstream out(CachePath(), std::ios::trunc);
    for (const Station& st : stations) {
        std::string desc = st.description;
        std::replace(desc.begin(), desc.end(), '|', '/');
        out << st.callsign << '|' << desc << '|' << st.ip << '\n';
    }
}

} // namespace Bridge::EchoLink::Directory
