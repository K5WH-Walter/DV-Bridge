#pragma once

#include <cstdint>
#include <string>

namespace Bridge::AllStar {

struct Settings {
    std::string node;       // our own AllStar node number (identifies us to the other node)
    std::string password;   // its AllStarLink password - only used to register (so we can be called back)
    std::string callsign;   // shown to the other node
    std::string target;     // the node to link to
    bool register_ = true;  // register with AllStarLink (needs the password)
    bool allowIncoming = false;
    std::string allowedCallers; // blank = any registered node; else node numbers separated by space/comma
    uint16_t localPort = 4569;  // IAX2 port (UDP); other nodes reach us on it when forwarded
};

struct NodeInfo {
    std::string node;
    std::string callsign;
    std::string description;
    std::string location;
};

} // namespace Bridge::AllStar
