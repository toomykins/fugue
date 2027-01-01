// Lidgren's message buffer: values are packed by the bit, lowest bit first, so a bool takes one.
#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace robust {

using Bytes = std::vector<uint8_t>;

class BitReader {
public:
    BitReader(const uint8_t* d, size_t bits) : d_(d), bits_(bits) {}

    size_t left() const { return bits_ - at_; }
    bool boolean() {
        need(1);
        bool v = d_[at_ >> 3] >> (at_ & 7) & 1;
        at_++;
        return v;
    }
    uint8_t u8() {
        need(8);
        size_t i = at_ >> 3, off = at_ & 7;
        at_ += 8;
        return off ? uint8_t(d_[i] >> off | d_[i + 1] << (8 - off)) : d_[i];
    }
    uint16_t u16() { return fixed<uint16_t>(); }
    uint32_t u32() { return fixed<uint32_t>(); }
    int32_t i32() { return int32_t(fixed<uint32_t>()); }
    uint64_t u64() { return fixed<uint64_t>(); }
    float f32() { return std::bit_cast<float>(u32()); }
    uint32_t varU32() {
        uint32_t v = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            uint8_t b = u8();
            v |= uint32_t(b & 0x7F) << shift;
            if (!(b & 0x80)) return v;
        }
        throw std::runtime_error("bad number in message");
    }
    int32_t varI32() {
        uint32_t v = varU32();
        return int32_t(v >> 1) ^ -int32_t(v & 1);
    }
    std::string bytes(size_t n) {
        if (n > left() / 8) throw std::runtime_error("message too short");
        std::string s(n, 0);
        if (at_ & 7) {
            for (char& c : s) c = char(u8());
        } else {
            std::memcpy(s.data(), d_ + (at_ >> 3), n);
            at_ += n * 8;
        }
        return s;
    }
    std::string string() { return bytes(varU32()); }
    std::string text();  // the same, for players to read
    void pad() { at_ = std::min(bits_, (at_ + 7) & ~size_t(7)); }

private:
    void need(size_t n) {
        if (n > left()) throw std::runtime_error("message too short");
    }
    template <class T>
    T fixed() {
        T v = 0;
        for (size_t i = 0; i < sizeof(T); i++) v |= T(u8()) << (8 * i);
        return v;
    }
    const uint8_t* d_;
    size_t bits_, at_ = 0;
};

// OpenDream keeps macros such as \improper in its strings as U+FF00 and up, and leaves it to the client to take them out.
inline std::string withoutMacros(std::string s) {
    for (size_t at = 0; (at = s.find("\xEF\xBC", at)) != s.npos;)
        if (at + 2 < s.size() && uint8_t(s[at + 2]) <= 0xA0)
            s.erase(at, 3);
        else
            at += 2;
    return s;
}
inline std::string BitReader::text() { return withoutMacros(string()); }

class BitWriter {
public:
    Bytes data;
    size_t bits = 0;

    BitWriter& boolean(bool v) {
        if (!(bits & 7)) data.push_back(0);
        data.back() |= uint8_t(v << (bits & 7));
        bits++;
        return *this;
    }
    BitWriter& u8(uint8_t v) {
        size_t off = bits & 7;
        if (off)
            data.back() |= uint8_t(v << off), data.push_back(uint8_t(v >> (8 - off)));
        else
            data.push_back(v);
        bits += 8;
        return *this;
    }
    BitWriter& u16(uint16_t v) { return fixed(v); }
    BitWriter& u32(uint32_t v) { return fixed(v); }
    BitWriter& u64(uint64_t v) { return fixed(v); }
    BitWriter& f32(float v) { return fixed(std::bit_cast<uint32_t>(v)); }
    BitWriter& varU32(uint32_t v) {
        for (; v >= 0x80; v >>= 7) u8(uint8_t(v | 0x80));
        return u8(uint8_t(v));
    }
    BitWriter& varI32(int32_t v) { return varU32(uint32_t(v) << 1 ^ uint32_t(v >> 31)); }
    BitWriter& bytes(std::string_view s) {
        for (char c : s) u8(uint8_t(c));
        return *this;
    }
    BitWriter& string(std::string_view s) { return varU32(uint32_t(s.size())).bytes(s); }

private:
    template <class T>
    BitWriter& fixed(T v) {
        for (size_t i = 0; i < sizeof(T); i++) u8(uint8_t(v >> (8 * i)));
        return *this;
    }
};

}  // namespace robust
