#pragma once

#include <functional>
#include <string>
#include <vector>

#include "EchoLinkTypes.h"

namespace Bridge::EchoLink {

// A way to run one request/response exchange with the directory server over
// TCP: connect to host:port, send `request`, then collect the reply until
// `complete(reply)` says it is all there (or the server closes / time runs out).
// The direct implementation opens a socket; the proxy implementation tunnels
// the same thing through the EchoLink proxy.
using TcpExchangeFn = std::function<bool(const std::string& host, uint16_t port, const std::string& request,
                                         const std::function<bool(const std::string&)>& complete, int timeoutMs,
                                         std::string& reply, std::string& error)>;

// The EchoLink directory ("servers.echolink.org", TCP 5200). Every request is
// its own short connection.
namespace Directory {

constexpr uint16_t kPort = 5200;

TcpExchangeFn DirectExchange();

struct Result {
    bool ok = false;
    std::string message; // the server's text or our error
};

// Logs the station in (or out). Must be repeated about every 5 minutes to stay listed.
Result Login(const Settings& settings, Presence presence, const TcpExchangeFn& exchange, int timeoutMs = 12000);

// Downloads the list of everything that is online right now.
Result FetchStations(const Settings& settings, const TcpExchangeFn& exchange, std::vector<Station>& stations);

// Pure parsers, split out so they can be tested without a network.
std::string BuildLoginRequest(const Settings& settings, Presence presence, const std::string& localTime);
bool ParseStationList(const std::string& reply, std::vector<Station>& stations, std::string& serverMessage);
StationKind KindOf(const std::string& callsign);

// The last downloaded list, kept on disk so the station picker has something to show at once.
std::wstring CachePath();
std::vector<Station> LoadCache();
void SaveCache(const std::vector<Station>& stations);

} // namespace Directory

} // namespace Bridge::EchoLink
