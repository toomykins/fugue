// The asserted key is read out of an account blob only: trusted on its own for a 127.0.0.1 peer, and otherwise still
// subject to the hub certificate before it names the player.
#pragma once
#include <atomic>
#include <string>
#include "bytes.h"

namespace within::net {

constexpr uint16_t kMsgConnect = 0x0000;
constexpr uint16_t kMsgHandshake = 0x0001;
constexpr uint16_t kMsgWorldLogin = 0x001a;
constexpr uint16_t kMsgReboot = 0x001e;       // empty: the world reboots, log in again on this connection
constexpr uint16_t kMsgHostMessage = 0x00b6;  // a line of text from the host
constexpr uint16_t kMsgTopic = 0x0083;        // a world-topic query, and its reply, on a fresh connection

struct ClientHandshake {
    uint32_t proto = 0, field2 = 0, field3 = 0, extra1 = 0, extra2 = 0;
    uint16_t tail = 0;
    float zone = 0;         // hours ahead of UTC: a float over extra2's high half and the tail
    bool extended = false;  // proto > 511: extra1/extra2 were on the wire
    uint32_t baseKey() const { return field3 + (field2 << 16) + proto; }
    uint16_t buildMinor() const { return uint16_t(extra1 >> 16); }
};

// Strict parse: the full 14-byte (proto<=511) or 22-byte shape. False on truncation.
bool parseClientHandshake(const Bytes& payload, ClientHandshake& out);
// What the server needs of a handshake: the first three u32s, nothing else required; extra1/extra2 are taken
// (and `extended` set) when a proto>511 client sent them.
bool parseClientHandshakeLenient(const Bytes& payload, ClientHandshake& out);
// The handshake a client sends after kMsgReboot: extra1 is the build alone, a u16.
bool parseRelogHandshake(const Bytes& payload, ClientHandshake& out);
// Server admission gates; returns an empty string when the client may proceed.
std::string acceptHandshake(const ClientHandshake& h, uint32_t serverProto, uint32_t serverMajor);

// K_login = base + (the u32 after the first nonce word that fails the continue test).
uint32_t loginKey(uint32_t base, const uint8_t* nonce, size_t n);
inline uint32_t loginKey(uint32_t base, const Bytes& nonce) { return loginKey(base, nonce.data(), nonce.size()); }

uint32_t rekey(const std::string& certStr, uint32_t seed);
uint32_t rekeyedLoginKey(const std::string& certStr, uint32_t kOld);

// What the credential of a client without an account starts with.
extern const uint8_t kGuestScaffold[16];

struct LoginBlob {
    Bytes credential;
    bool guestShaped = false, accountShaped = false;
    bool accountParsed = false;  // the account record was well formed, whatever key it names
    std::string accountKey;      // asserted display key (as client.key spells it), empty unless an account blob parsed
    uint32_t cauthKey = 0;       // the account blob's per-endpoint key, relayed to the hub for certification
    std::string machine;         // 32 lower-case hex of the computer-id digest; empty if the blob cannot be certified
    Bytes identityBytes;         // the 4-byte window [16:20] when guestShaped
    std::string fingerprint() const;  // "len=N fnv=XXXXXXXX": no secret bytes
    uint32_t computerId() const;      // DM client.computer_id, zero if unavailable
    bool stableId(uint32_t& id) const;
};
// What a deciphered credential is.
LoginBlob loginBlob(Bytes credential);
// Deciphers under key and checks the trailing checksum. False for a body under 2 bytes or a bad checksum.
bool parseLoginBlob(const Bytes& enc, uint32_t key, LoginBlob& out);

std::string ckey(std::string_view key);
bool accountKeyOk(std::string_view key);

bool nonceOk(const uint8_t* nonce, size_t n);
// 20 bytes from the OS RNG (from the clock without one, and `strong` is then false), reject-sampled through nonceOk
Bytes newNonce(bool* strong = nullptr);

constexpr uint32_t kServerMajor = 516;
constexpr uint16_t kServerBuild = 1684;
// The plaintext type-0x01 reply body; the caller enciphers it under the base key.
Bytes buildHandshakeReply(const Bytes& nonce, uint32_t major = kServerMajor);

}  // namespace within::net
