#include "resid.h"
#include <array>

namespace within::net {
namespace {

std::array<uint32_t, 256> makeTable() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i << 24;
        for (int k = 0; k < 8; k++) c = (c & 0x80000000u) ? (c << 1) ^ 0xAFu : c << 1;
        t[i] = c;
    }
    return t;
}

uint32_t wang(uint32_t k) {
    k = k + 0x7ed55d16u + (k << 12);
    k = (k ^ 0xc761c23cu) ^ (k >> 19);
    k = k + 0x165667b1u + (k << 5);
    k = (k + 0xd3a2646cu) ^ (k << 9);
    k = k + 0xfd7046c5u + (k << 3);
    k = (k ^ 0xb55a4f09u) ^ (k >> 16);
    return k;
}

}  // namespace

uint32_t resId(const uint8_t* data, size_t n) { return resIdAdd(kResIdStart, data, n); }

uint32_t resIdAdd(uint32_t crc, const uint8_t* data, size_t n) {
    static const std::array<uint32_t, 256> t = makeTable();
    for (size_t i = 0; i < n; i++) crc = (crc << 8) ^ t[uint8_t(crc >> 24) ^ data[i]];
    return crc;
}

Bytes encodeResource(const Bytes& src, uint32_t id) {
    Bytes out(src);
    ResourceCipher(id).encode(out.data(), out.size());
    return out;
}

void ResourceCipher::encode(uint8_t* p, size_t n) {
    uint32_t s = s_;
    for (size_t i = 0; i < n; i++) {
        p[i] ^= uint8_t(s);
        s = wang(uint32_t(p[i]) + s);
    }
    s_ = s;
}

Bytes decodeResource(const Bytes& payload, uint32_t id) {
    Bytes out(payload.size());
    uint32_t s = id;
    for (size_t i = 0; i < payload.size(); i++) {
        uint8_t c = payload[i];
        out[i] = c ^ uint8_t(s);
        s = wang(uint32_t(c) + s);
    }
    return out;
}

}  // namespace within::net
