// Byte buffers and the NetMsg field codec: scalars are little-endian, strings are NUL-terminated.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace within::net {

using Bytes = std::vector<uint8_t>;
using ConnId = uint64_t;

inline void put16le(Bytes& b, uint16_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
inline void put32le(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}
inline void put16be(Bytes& b, uint16_t v) {
    b.push_back(uint8_t(v >> 8));
    b.push_back(uint8_t(v));
}
inline uint16_t get16le(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t get32le(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline uint16_t get16be(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

class FieldWriter {
public:
    void putByte(uint8_t v) { b_.push_back(v); }
    void putInt16(uint16_t v) { put16le(b_, v); }
    void putInt32(uint32_t v) { put32le(b_, v); }
    void putString(std::string_view s) {
        b_.insert(b_.end(), s.begin(), s.end());
        b_.push_back(0);
    }
    void putBytes(const Bytes& v) { b_.insert(b_.end(), v.begin(), v.end()); }
    const Bytes& bytes() const { return b_; }
    Bytes take() { return std::move(b_); }

private:
    Bytes b_;
};

// A failed read leaves the cursor where it was and returns false.
class FieldReader {
public:
    FieldReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    explicit FieldReader(const Bytes& b) : p_(b.data()), n_(b.size()) {}
    bool getByte(uint8_t& v) {
        if (pos_ + 1 > n_) return false;
        v = p_[pos_++];
        return true;
    }
    bool getInt16(uint16_t& v) {
        if (pos_ + 2 > n_) return false;
        v = get16le(p_ + pos_);
        pos_ += 2;
        return true;
    }
    bool getInt32(uint32_t& v) {
        if (pos_ + 4 > n_) return false;
        v = get32le(p_ + pos_);
        pos_ += 4;
        return true;
    }
    bool getString(std::string& s) {
        for (size_t i = pos_; i < n_; i++)
            if (p_[i] == 0) {
                s.assign(reinterpret_cast<const char*>(p_ + pos_), i - pos_);
                pos_ = i + 1;
                return true;
            }
        return false;
    }
    bool getBytes(size_t n, Bytes& out) {
        if (n > n_ - pos_) return false;
        out.assign(p_ + pos_, p_ + pos_ + n);
        pos_ += n;
        return true;
    }
    size_t remaining() const { return n_ - pos_; }

private:
    const uint8_t* p_;
    size_t n_;
    size_t pos_ = 0;
};

inline std::string toHex(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) {
        s.push_back(d[p[i] >> 4]);
        s.push_back(d[p[i] & 15]);
    }
    return s;
}
inline std::string toHex(const Bytes& b) { return toHex(b.data(), b.size()); }
// "-" is the vector files' spelling of an empty byte string.
inline bool fromHex(std::string_view s, Bytes& out) {
    out.clear();
    if (s == "-") return true;
    if (s.size() % 2) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = nib(s[i]), b = nib(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(uint8_t(a << 4 | b));
    }
    return true;
}

}  // namespace within::net
