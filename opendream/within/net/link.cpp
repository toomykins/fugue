#include "link.h"
#include <algorithm>
#include <bit>
#include <cstring>

namespace within::net {

namespace {

constexpr char kMagic[17] = "within link 2\0\0\0";
constexpr size_t kMagicLen = 16, kVersionAt = 12, kProofLen = 32, kMost = 512, kNameMost = 64;

uint32_t get32be(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
}

void sha256Block(uint32_t (&h)[8], const uint8_t* p) {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = get32be(p + i * 4);
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t v[8];
    std::copy(h, h + 8, v);
    for (int i = 0; i < 64; i++) {
        const uint32_t s1 = std::rotr(v[4], 6) ^ std::rotr(v[4], 11) ^ std::rotr(v[4], 25);
        const uint32_t t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        const uint32_t s0 = std::rotr(v[0], 2) ^ std::rotr(v[0], 13) ^ std::rotr(v[0], 22);
        const uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        std::copy_backward(v, v + 7, v + 8);
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

// In a time that does not depend on where they differ.
bool same(const uint8_t* a, const uint8_t* b, size_t n) {
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) diff = diff | (a[i] ^ b[i]);
    return diff == 0;
}

Bytes proofOf(const std::string& secret, const Bytes& nonce, const uint8_t* body, size_t n) {
    Bytes m(kMagic, kMagic + kMagicLen);
    put32le(m, uint32_t(nonce.size()));
    m.insert(m.end(), nonce.begin(), nonce.end());
    m.insert(m.end(), body, body + n);
    return hmacSha256(secret, m);
}

bool alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

}  // namespace

Bytes sha256(const Bytes& data) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    Bytes m = data;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; i--) m.push_back(uint8_t(uint64_t(data.size()) * 8 >> (8 * i)));
    for (size_t at = 0; at < m.size(); at += 64) sha256Block(h, m.data() + at);
    Bytes out;
    for (uint32_t x : h)
        for (int i = 3; i >= 0; i--) out.push_back(uint8_t(x >> (8 * i)));
    return out;
}

Bytes hmacSha256(const std::string& key, const Bytes& data) {
    Bytes k(key.begin(), key.end());
    if (k.size() > 64) k = sha256(k);
    k.resize(64);
    Bytes inner, outer;
    for (uint8_t c : k) inner.push_back(c ^ 0x36), outer.push_back(c ^ 0x5c);
    inner.insert(inner.end(), data.begin(), data.end());
    inner = sha256(inner);
    outer.insert(outer.end(), inner.begin(), inner.end());
    return sha256(outer);
}

bool linkedNameOk(const std::string& name) {
    const size_t at = name.find('@');
    if (name.size() > kNameMost || at == std::string::npos) return false;
    bool before = false, after = false;
    for (size_t i = 0; i < name.size(); i++) {
        if (alnum(name[i]))
            (i < at ? before : after) = true;
        else if (i != at && name[i] != '_' && name[i] != '-' && name[i] != '.')
            return false;
    }
    return before && after;
}

Bytes writeLinkedLogin(const std::string& secret, const Bytes& nonce, const LinkedLogin& who) {
    FieldWriter w;
    for (const std::string* s : {&who.name, &who.address}) {
        const size_t n = std::min<size_t>(s->size(), 255);
        w.putByte(uint8_t(n));
        w.putBytes(Bytes(s->begin(), s->begin() + ptrdiff_t(n)));
    }
    w.putInt32(who.computerId);
    w.putInt32(who.createdDay);
    w.putBytes(who.guest);
    const Bytes body = w.take(), proof = proofOf(secret, nonce, body.data(), body.size());
    Bytes out(kMagic, kMagic + kMagicLen);
    out.insert(out.end(), proof.begin(), proof.end());
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

bool isLinkedLogin(const Bytes& c) { return c.size() >= kMagicLen && std::memcmp(c.data(), kMagic, kVersionAt) == 0; }

std::string readLinkedLogin(const std::string& secret, const Bytes& nonce, const Bytes& c, LinkedLogin& out) {
    if (!isLinkedLogin(c)) return "not a linked login";
    if (secret.size() < kLinkSecretMin) return "this server has no link secret";
    if (std::memcmp(c.data(), kMagic, kMagicLen) != 0) return "the bridge is of another version";
    if (c.size() < kMagicLen + kProofLen || c.size() > kMost) return "wrong length";
    const size_t at = kMagicLen + kProofLen;
    const Bytes proof = proofOf(secret, nonce, c.data() + at, c.size() - at);
    if (!same(proof.data(), c.data() + kMagicLen, kProofLen)) return "wrong proof";
    LinkedLogin who;
    FieldReader r(c.data() + at, c.size() - at);
    for (std::string* s : {&who.name, &who.address}) {
        uint8_t n = 0;
        Bytes b;
        if (!r.getByte(n) || !r.getBytes(n, b)) return "cut short";
        s->assign(b.begin(), b.end());
    }
    if (!r.getInt32(who.computerId) || !r.getInt32(who.createdDay) || !r.getBytes(r.remaining(), who.guest))
        return "cut short";
    if (!who.name.empty() && !linkedNameOk(who.name)) return "a name it may not give";
    out = std::move(who);
    return {};
}

}  // namespace within::net
