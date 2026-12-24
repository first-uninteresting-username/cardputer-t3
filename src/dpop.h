// The device's P-256 key and the DPoP proofs (RFC 9449) it signs. The server binds the access
// token to this key, which also lets the token be renewed without pairing again.
#pragma once
#include <string>

namespace dpop {
// Loads the key, creating it on first use.
bool begin();
// Replaces the key, so tokens bound to the old one become useless.
bool rotate();
std::string proof(const char* method, const std::string& url, uint32_t now, const std::string& token);
}  // namespace dpop
