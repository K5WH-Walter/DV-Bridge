#pragma once

#include <string>
#include <vector>

#include "AllStarTypes.h"

namespace Bridge::AllStar::Directory {

// The public AllStar node list (allmondb). Fetch downloads it (about 1.5 MB);
// the cache lives beside config.ini so the node picker opens instantly.
struct FetchResult {
    bool ok = false;
    std::string message;
};
FetchResult FetchNodes(std::vector<NodeInfo>& out);
std::vector<NodeInfo> ParseNodeList(const std::string& body);
std::wstring CachePath();
std::vector<NodeInfo> LoadCache();
void SaveCache(const std::vector<NodeInfo>& nodes);
// Age of the cache file in hours (large if missing).
double CacheAgeHours();

// Where a node can be reached: AllStarLink publishes `<node>.nodes.allstarlink.org`
// with a TXT record carrying IP and port.
struct Address {
    std::string ip;
    uint16_t port = 4569;
};
bool ResolveNode(const std::string& node, Address& out, std::string& error);

// Tells AllStarLink where our node is (HTTPS POST, repeat every `refreshSeconds`).
struct RegisterResult {
    bool ok = false;
    std::string message;     // a short explanation when not ok
    std::string perceivedIp; // our public address as the server saw it
    int refreshSeconds = 60;
};
RegisterResult Register(const Settings& settings);

// Pure helpers, split out for testing.
std::string BuildRegisterJson(const std::string& node, const std::string& password, uint16_t port);
RegisterResult ParseRegisterReply(const std::string& body);

} // namespace Bridge::AllStar::Directory
