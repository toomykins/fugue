// Resource id (CRC with polynomial 0xAF, MSB first, init 0xFFFFFFFF, no final xor) and the resource
// payload cipher (Wang-hash XOR stream seeded by the id).
#pragma once
#include "bytes.h"

namespace within::net {

uint32_t resId(const uint8_t* data, size_t n);
inline uint32_t resId(const Bytes& b) { return resId(b.data(), b.size()); }
// The same over bytes that come in parts, from kResIdStart on.
constexpr uint32_t kResIdStart = 0xFFFFFFFFu;
uint32_t resIdAdd(uint32_t crc, const uint8_t* data, size_t n);

// Length preserving; the feedback uses the ciphertext byte in both directions.
Bytes encodeResource(const Bytes& src, uint32_t resId);
// The encoding side for a payload that is read in parts.
class ResourceCipher {
public:
    explicit ResourceCipher(uint32_t resId) : s_(resId) {}
    void encode(uint8_t* p, size_t n);  // in place

private:
    uint32_t s_;
};
Bytes decodeResource(const Bytes& payload, uint32_t resId);

}  // namespace within::net
