// OS seams. Everything the engine needs from the platform that is not a socket lives here; the
// socket seam is transport.h. Linux only today; the Windows body of each is noted at its definition.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace within::net::platform {

// Cryptographically strong bytes. Linux: getrandom(2). Windows: BCryptGenRandom.
bool randomBytes(uint8_t* p, size_t n);
// The usual spelling of an IPv4 or IPv6 address, an IPv4 one in IPv6 form as IPv4; empty when it is neither.
std::string plainAddress(const std::string& address);

}  // namespace within::net::platform
