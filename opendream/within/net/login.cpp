#include "login.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include "cipher.h"
#include "resid.h"
#include "platform.h"

namespace within::net {

static float zoneOf(uint16_t low, uint16_t high) {
    const uint32_t bits = low | uint32_t(high) << 16;
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

bool parseClientHandshake(const Bytes& payload, ClientHandshake& out) {
    FieldReader r(payload);
    ClientHandshake h;
    if (!r.getInt32(h.proto) || !r.getInt32(h.field2) || !r.getInt32(h.field3)) return false;
    if (h.proto > 511) {
        if (!r.getInt32(h.extra1) || !r.getInt32(h.extra2)) return false;
        h.extended = true;
    }
    if (!r.getInt16(h.tail)) return false;
    if (h.extended) h.zone = zoneOf(uint16_t(h.extra2 >> 16), h.tail);
    out = h;
    return true;
}

bool parseClientHandshakeLenient(const Bytes& payload, ClientHandshake& out) {
    FieldReader r(payload);
    ClientHandshake h;
    if (!r.getInt32(h.proto) || !r.getInt32(h.field2) || !r.getInt32(h.field3)) return false;
    // The words past the base key are optional here, but a client that sent them announced its build in them.
    uint32_t e1 = 0, e2 = 0;
    if (h.proto > 511 && r.getInt32(e1) && r.getInt32(e2)) {
        h.extra1 = e1;
        h.extra2 = e2;
        h.extended = true;
        if (r.getInt16(h.tail)) h.zone = zoneOf(uint16_t(e2 >> 16), h.tail);
    }
    out = h;
    return true;
}

bool parseRelogHandshake(const Bytes& payload, ClientHandshake& out) {
    FieldReader r(payload);
    ClientHandshake h;
    if (!r.getInt32(h.proto) || !r.getInt32(h.field2) || !r.getInt32(h.field3)) return false;
    uint16_t build = 0;
    if (h.proto > 511 && r.getInt16(build)) {
        h.extra1 = uint32_t(build) << 16;
        h.extended = true;
        uint16_t none = 0, low = 0;
        if (r.getInt16(none) && r.getInt16(low) && r.getInt16(h.tail)) h.zone = zoneOf(low, h.tail);
    }
    out = h;
    return true;
}

std::string acceptHandshake(const ClientHandshake& h, uint32_t serverProto, uint32_t serverMajor) {
    char buf[96];
    if (h.proto <= 489) {
        std::snprintf(buf, sizeof buf, "handshake proto %u below floor 490", h.proto);
        return buf;
    }
    if (h.proto < serverProto) {
        std::snprintf(buf, sizeof buf, "handshake proto %u below server proto %u", h.proto, serverProto);
        return buf;
    }
    if (h.field2 > serverMajor) {
        std::snprintf(buf, sizeof buf, "handshake field2 %u exceeds server major %u", h.field2, serverMajor);
        return buf;
    }
    return {};
}

uint32_t loginKey(uint32_t base, const uint8_t* nonce, size_t len) {
    size_t n = len / 4, i = 0;
    for (; i < n; i++) {
        uint32_t u = get32le(nonce + i * 4);
        if ((((u + 0x71bd632fu) >> 1) & 0x2004000u) == 0) break;
    }
    size_t j = i + 1;
    if (j >= n) return base;
    return base + get32le(nonce + j * 4);
}

namespace {
// sscanf("%x") over up to `max` leading hex digits: value, and how many matched.
int scanHexPrefix(const std::string& s, size_t max, size_t& matched) {
    int v = 0;
    for (matched = 0; matched < max && matched < s.size(); matched++) {
        const char c = s[matched];
        int d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            d = c - 'A' + 10;
        else
            break;
        v = v * 16 + d;
    }
    return v;
}
int hexDigitAt(const std::string& s, size_t pos) {
    if (pos >= s.size()) return 0;
    const char c = s[pos];
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}
}  // namespace

uint32_t rekey(const std::string& certStr, uint32_t seed) {
    if (certStr.size() <= 2) return seed;
    size_t cnt = 0;
    const int n = scanHexPrefix(certStr, 2, cnt);
    if (cnt == 0) return seed;
    if (size_t(n) * 8 + 2 > certStr.size()) return seed;
    uint32_t result = 0;
    for (unsigned shift : {0u, 4u, 8u, 12u, 16u, 20u, 24u, 28u}) {
        const uint8_t byteVal = uint8_t(seed >> shift);
        const int idx = int(uint64_t(byteVal) * uint64_t(n * 8) / 256);
        result |= uint32_t(hexDigitAt(certStr, 2 + idx)) << shift;
    }
    return result;
}

uint32_t rekeyedLoginKey(const std::string& certStr, uint32_t kOld) {
    const uint32_t sum = kOld + rekey(certStr, kOld);
    return sum == 0 ? 0x72eba290u : sum;
}

const uint8_t kGuestScaffold[16] = {0x00, 0x00, 0x7e, 0xcc, 0x5a, 0x2e, 0x89, 0x35,
                                    0x73, 0xd7, 0x6d, 0x97, 0x6c, 0xb5, 0xf6, 0x00};

namespace {
constexpr size_t kGuestIdLo = 16, kGuestIdHi = 20, kGuestCredLen = 47;

uint32_t fnv1a(const Bytes& b) {
    uint32_t h = 2166136261u;
    for (uint8_t c : b) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

// The asserted key, read out of an account credential. The credential is {cstr lead}{u8 0}{obfuscated inner
// blob}{trailer}; the trailer is 6 bytes, or 12 when its length byte is 1..5. The inner blob is undone by a backward
// running-sum subtractive cipher under an 8-byte key, then reads {u8 L}{L key bytes}{u16 day issued}{u16 day it
// expires}{u8 xor}{u8 sum}, L+7 == len. The key ends at its NUL and may carry a "|gender" suffix; client.key is the
// part before the first '|'. False on any mismatch.
bool assertedAccountKey(const Bytes& body, std::string& key) {
    static const uint8_t key1[8] = {0x3c, 0x7c, 0x33, 0x5e, 0x0a, 0x71, 0x0d, 0x5b};
    if (body.size() < 6) return false;
    size_t o = 0;
    while (o < body.size() && body[o] != 0) o++;  // skip the leading cstr
    o++;                                          // and its NUL
    const uint8_t n = body[body.size() - 6];
    const size_t trailer = n == 0 ? 6 : n <= 5 ? 12 : size_t(n) + 6;
    if (o + 1 >= body.size() || body.size() < o + 1 + trailer) return false;
    Bytes blob(body.begin() + o + 1, body.end() - trailer);  // past the inner u8 0
    const size_t m = blob.size();
    if (m < 3) return false;
    uint8_t s = 0;
    for (size_t i = m, j = 0; i-- > 0; j = (j + 1) & 7) {
        blob[i] -= uint8_t(s + key1[j]);
        s += blob[i];
    }
    uint8_t x = 0, sum = 0;
    for (size_t i = 0; i < m - 2; i++) x ^= blob[i];
    for (size_t i = 0; i < m - 1; i++) sum += blob[i];
    if (x != blob[m - 2] || sum != blob[m - 1]) return false;
    const size_t L = blob[0];
    if (L < 1 || L + 7 != m) return false;
    key.assign(blob.begin() + 1, blob.begin() + 1 + L);
    key.resize(std::min(key.find('\0'), key.size()));
    key.resize(std::min(key.find('|'), key.size()));
    return true;
}
}  // namespace

std::string LoginBlob::fingerprint() const {
    char buf[48];
    std::snprintf(buf, sizeof buf, "len=%zu fnv=%08x", credential.size(), fnv1a(credential));
    return buf;
}

uint32_t LoginBlob::computerId() const {
    if (credential.size() == kGuestCredLen && guestShaped) {
        const auto hex = toHex(credential.data() + 21, 16);
        return resId(reinterpret_cast<const uint8_t*>(hex.data()), hex.size());
    }
    // An account's digest sits at a fixed distance from the end of the record, whatever the length of the name.
    if (accountShaped && !machine.empty())
        return resId(reinterpret_cast<const uint8_t*>(machine.data()), machine.size());
    return 0;
}

bool LoginBlob::stableId(uint32_t& id) const {
    if (identityBytes.size() == 4) {
        id = get32le(identityBytes.data());
        return true;
    }
    if (credential.empty()) return false;
    id = fnv1a(credential);
    return true;
}

bool parseLoginBlob(const Bytes& enc, uint32_t key, LoginBlob& out) {
    if (enc.size() < 2) return false;
    Bytes plain;
    bool ok = false;
    if (!decryptBody(enc, key, plain, ok) || !ok) return false;
    out = loginBlob(std::move(plain));
    return true;
}

LoginBlob loginBlob(Bytes plain) {
    LoginBlob b;
    b.guestShaped =
        plain.size() == kGuestCredLen && std::memcmp(plain.data(), kGuestScaffold, sizeof kGuestScaffold) == 0;
    b.accountShaped = !b.guestShaped && !plain.empty();
    if (b.guestShaped) b.identityBytes.assign(plain.begin() + kGuestIdLo, plain.begin() + kGuestIdHi);
    if (b.accountShaped) {
        b.accountParsed = assertedAccountKey(plain, b.accountKey);
        // An account record ends with a 28-byte trailer whose first byte (the 0x16 marker) sits at
        // size-6; its per-endpoint key and computer-id digest are at fixed offsets from the end. The
        // hub certification relays both, so pull them here, length-independently.
        const size_t n = plain.size();
        if (n >= 27 && plain[n - 6] == 0x16) {
            b.cauthKey = get32le(plain.data() + n - 27);
            b.machine = toHex(plain.data() + n - 22, 16);
        }
    }
    b.credential = std::move(plain);
    return b;
}

std::string ckey(std::string_view key) {
    std::string out;
    for (char c : key) {
        if (c >= 'A' && c <= 'Z')
            out.push_back(char(c + ('a' - 'A')));
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            out.push_back(c);
    }
    return out;
}

bool accountKeyOk(std::string_view key) {
    const std::string id = ckey(key);
    if (key.size() > 30 || key.find_first_of("\"<>\\\xff") != key.npos || id.empty()) return false;
    // "Guest", or "Guest-" and nothing but letters and digits: only the dash is missing from the ckey then.
    const bool dashed = key.size() > 5 && key[5] == '-' && id.size() + 1 == key.size();
    return !(id.starts_with("guest") && (key.size() == 5 || dashed));
}

bool nonceOk(const uint8_t* nonce, size_t len) {
    size_t n = len / 4;
    auto word = [&](size_t i) { return get32le(nonce + i * 4); };
    size_t a = 0;
    while (a < n && ((((word(a) + 0x71bd632fu) >> 1) & 0x02004000u) != 0)) a++;
    if (a >= n || a + 1 >= n) return false;
    for (size_t j = a + 2; j < n; j++)
        if (((2 * word(j) + 0x2fb66dc6u) & 0x00804000u) == 0) return true;
    return false;
}

Bytes newNonce(bool* strong) {
    if (strong) *strong = true;
    Bytes b(20);
    uint64_t weak = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    do {
        if (!platform::randomBytes(b.data(), b.size())) {
            if (strong) *strong = false;
            for (uint8_t& c : b) c = uint8_t((weak = weak * 6364136223846793005u + 1442695040888963407u) >> 56);
        }
    } while (!nonceOk(b.data(), b.size()));
    return b;
}

Bytes buildHandshakeReply(const Bytes& nonce, uint32_t major) {
    FieldWriter w;
    w.putInt32(major);
    w.putInt32(490);
    w.putByte(1);
    w.putByte(1);
    w.putByte(1);
    w.putBytes(nonce);
    return w.take();
}

}  // namespace within::net
