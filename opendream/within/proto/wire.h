// Little-endian byte helpers for the proto codecs. (within/proto builds without within/net, so this
// is its own small copy rather than an include across directories.)
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace within::proto {

using Bytes = std::vector<uint8_t>;

inline uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline void put16(Bytes& b, uint16_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
inline void put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}
inline void putStr(Bytes& b, std::string_view s) {
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}
inline void putRaw(Bytes& b, std::string_view s) { b.insert(b.end(), s.begin(), s.end()); }
inline uint32_t f32bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
inline float f32from(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// cstr: bytes up to the first NUL. Returns the number consumed (NUL included), or the whole buffer
// when there is no NUL -- the lenient reader. n == 0 only for an empty input.
inline std::string cstr(const uint8_t* p, size_t len, size_t& n) {
    for (size_t i = 0; i < len; i++)
        if (p[i] == 0) {
            n = i + 1;
            return std::string(reinterpret_cast<const char*>(p), i);
        }
    n = len;
    return std::string(reinterpret_cast<const char*>(p), len);
}
// cstrz: the strict form; the terminator is required. False when missing.
inline bool cstrz(const uint8_t* b, size_t len, size_t pos, std::string& out, size_t& next) {
    if (pos > len) return false;
    for (size_t i = pos; i < len; i++)
        if (b[i] == 0) {
            out.assign(reinterpret_cast<const char*>(b + pos), i - pos);
            next = i + 1;
            return true;
        }
    return false;
}

}  // namespace within::proto
