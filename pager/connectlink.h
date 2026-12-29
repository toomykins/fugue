// A byond://host:port?params link a page or the server sends: split into the address and the connect parameters, the
// rule that lets a page's `.quit` after such a link not end the app, and the redaction of secrets in logged URLs. Pure
// (no Qt, no I/O).
//
// Stock DreamSeeker 516 hands "byond://host:port?token=x&y=1" to the new world as the TopicData of /client/New(): it
// puts `?token=x&y=1` in front of the Login frame's credential, whose leading 0x00 ends it (decrypted from a stock
// capture against a local world; the world's TopicData reads `token=x&y=1`).
#pragma once
#include <cstdint>
#include <optional>
#include <regex>
#include <string>
#include <string_view>

namespace fugue::pager {

struct ConnectLink {
    std::string hostPort;  // host:port, as parseTarget returns it
    std::string params;    // the text after '?' up to '#', verbatim ("token=x&y=1"); "" for none
};

constexpr size_t kMaxConnectParams = 2000;

// nullopt with *err when parseTarget refuses the address, or the parameters hold a control character or pass
// kMaxConnectParams (a truncated token would log a player into the wrong place).
std::optional<ConnectLink> parseConnectLink(std::string_view url, std::string* err = nullptr);

// Log-safe copy of text that may hold URLs: every parameter of a byond://host:port?... world link becomes <params>,
// and the value of a parameter named like a secret (token, auth, password, session, key-like names...) after a '?' or
// '&' becomes <redacted>, in any URL. Applied BEFORE a line is cut to a length, so a cut cannot leave a token half shown.
// Header-only so shell/ (which does not link fugue_pager) can log through it.
inline std::string redactSecretParams(std::string_view text) {
    // A world link's whole query is opaque (a token the world issued); a named secret is hidden in any URL.
    static const std::regex worldQuery(R"((byond://[^/?\s"']*[.:][^/?\s"']*/?\?)[^\s"'#]*?(?=[:.,;)\]]*(?:[\s"'#]|$)))",
                                       std::regex::icase | std::regex::optimize);
    static const std::regex named(
        R"(([?&])(token|access_token|refresh_token|id_token|auth|auth_token|authorization|session|session_id|sessionid|sid|password|passwd|pass|pwd|secret|client_secret|api_key|apikey|ticket|jwt|sig|signature|cert|otp)=[^&\s"'#]*)",
        std::regex::icase | std::regex::optimize);
    std::string s(text);
    s = std::regex_replace(s, worldQuery, "$1<params>");
    s = std::regex_replace(s, named, "$1$2=<redacted>");
    return s;
}

// True for the client command `.quit` (what a page's winset command=.quit sends).
bool isQuitCommand(std::string_view command);

// A page that follows a world link then sends `.quit` to close its own old session; with the join happening in this
// window the quit must not end the app. Rule: a `.quit` that the SAME PAGE sent (winset command=...) within kWindowMs
// after it followed a world link is consumed, once. "Same page" = its name and the session generation its content came
// from, so a page the new world shows under the same name (a newer generation) is never covered. A typed or macro
// `.quit`, a server-sent one, another page's, a second one, and one outside the window all quit as usual.
class RedirectQuitGuard {
public:
    static constexpr int64_t kWindowMs = 5000;
    void worldLinkFollowed(int64_t nowMs, const std::string& page = {}, uint64_t pageGeneration = 0) {
        armedAt_ = nowMs;
        page_ = page;
        generation_ = pageGeneration;
    }
    // fromPage: the command came out of a page's winset. True = swallow it.
    bool consumeQuit(int64_t nowMs, bool fromPage, std::string_view command, const std::string& page = {},
                     uint64_t pageGeneration = 0);

private:
    int64_t armedAt_ = -1;  // -1: no link followed (or the quit it covers was used)
    std::string page_;
    uint64_t generation_ = 0;
};

// At most `max` followed world links per `windowMs`: worlds that link to each other, or a page that clicks by itself,
// cannot make the client hop forever.
class RedirectLimiter {
public:
    static constexpr int kMax = 5;
    static constexpr int64_t kWindowMs = 60000;
    // True and counted when the link may be followed.
    bool allow(int64_t nowMs);

private:
    int64_t stamps_[kMax] = {};
    int n_ = 0;
};
}  // namespace fugue::pager
