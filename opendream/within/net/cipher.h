// The additive self-keying body cipher. The keystream byte for each
// position is key >> (running_sum & 31); the running sum is over PLAINTEXT, mod 256.
#pragma once
#include "bytes.h"

namespace within::net {

Bytes encryptBody(const uint8_t* plain, size_t n, uint32_t key);  // appends the checksum byte
inline Bytes encryptBody(const Bytes& p, uint32_t key) { return encryptBody(p.data(), p.size(), key); }
Bytes encryptBodyNoChecksum(const Bytes& plain, uint32_t key);
Bytes decryptBodyNoChecksum(const Bytes& cipher, uint32_t key);
// Returns false for an empty body; otherwise plain is the n-1 decrypted bytes and ok is the checksum verdict.
bool decryptBody(const uint8_t* cipher, size_t n, uint32_t key, Bytes& plain, bool& ok);
inline bool decryptBody(const Bytes& c, uint32_t key, Bytes& plain, bool& ok) {
    return decryptBody(c.data(), c.size(), key, plain, ok);
}

}  // namespace within::net
