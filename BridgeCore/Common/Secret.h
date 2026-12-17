#pragma once

#include <string>

namespace Bridge::Secret {

// Passwords kept in config.ini are encrypted with Windows DPAPI, so they are only
// readable by the same Windows user on the same PC (the ini can be copied around
// or pasted into a support request without leaking them).
// Protect() returns "dpapi:<hex>"; Unprotect() accepts that, and also a plain
// legacy string (returned unchanged), and returns "" if decryption fails.
std::string Protect(const std::string& plain);
std::string Unprotect(const std::string& stored);

} // namespace Bridge::Secret
