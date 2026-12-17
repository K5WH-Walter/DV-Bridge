#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Bridge::EchoLink {

// Everything the user configures for EchoLink.
struct Settings {
    std::string callsign;    // the validated EchoLink login, e.g. "K5WH-L" (links) or "K5WH" (a station)
    std::string password;
    std::string description = "DV-Bridge"; // shown beside the callsign in the directory (27 chars max)

    // Outbound: the station / conference (e.g. "*ECHOTEST*", "W1AW-R") to connect to and hold the
    // connection to. Empty = just wait for incoming connections.
    std::string target;

    // Inbound: let other stations connect to us. If `allowedCallers` is not empty
    // it is a comma separated list of callsigns that may (others are refused).
    bool allowIncoming = true;
    std::string allowedCallers;

    // EchoLink proxy: carries the directory login and all audio over one TCP
    // connection, for networks where UDP 5198/5199 cannot be opened.
    bool useProxy = false;
    std::string proxyHost;
    uint16_t proxyPort = 8100;
    std::string proxyPassword;

    std::string directoryHost = "servers.echolink.org";
};

enum class StationKind { Station, Repeater, Link, Conference };

struct Station {
    std::string callsign;
    std::string description; // "Panama City, Fl. [0/8]     [ON 16:08]"
    std::string ip;
    int id = 0;
    StationKind kind = StationKind::Station;
};

enum class Presence { Online, Busy, Offline };

} // namespace Bridge::EchoLink
