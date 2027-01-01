// The trusted link: a program that lets players in on behalf of others, such as a bridge from another network, says who
// each of its connections is for. The server believes it only with proof that it knows a secret both were given.
//
// It is a login credential of a form of its own, sent where a client sends its guest credential:
//
//   magic[16] | proof[32] | u8 n, name[n] | u8 n, address[n] | u32 LE computer id | u32 LE created |
//     guest credential (the rest)
//
//   proof = HMAC-SHA256(secret, magic | u32 LE length of the nonce | nonce | everything after the proof)
//
// `created` is the day the player's account was made, counted from 1970-01-01; 0 when it is not known. The nonce is the
// one the server made for this login, so what was sent for one login is worth nothing for another. Its length keeps a
// false server from sending a longer one, whose end would count as the start of a player's description. The proof
// covers the login only.
#pragma once
#include <string>
#include "bytes.h"

namespace within::net {

constexpr size_t kLinkSecretMin = 32;

struct LinkedLogin {
    std::string name;         // the player's key, NAME@REALM; empty for a guest, whom `guest` names
    std::string address;      // the player's own
    uint32_t computerId = 0;  // 0: none is known
    uint32_t createdDay = 0;  // see above
    Bytes guest;
};

Bytes writeLinkedLogin(const std::string& secret, const Bytes& nonce, const LinkedLogin& who);
bool isLinkedLogin(const Bytes& credential);  // of any version
// Empty, or why it is refused.
std::string readLinkedLogin(const std::string& secret, const Bytes& nonce, const Bytes& credential, LinkedLogin& out);

// Whether a player may get this key over a link: NAME@REALM in letters, digits, `_`, `-` and `.`, with a letter or
// digit on both sides.
bool linkedNameOk(const std::string& name);

Bytes sha256(const Bytes& data);
Bytes hmacSha256(const std::string& key, const Bytes& data);

}  // namespace within::net
