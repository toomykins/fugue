#include "pager/connectlink.h"
#include <regex>
#include "pager/target.h"

namespace fugue::pager {

std::optional<ConnectLink> parseConnectLink(std::string_view url, std::string* err) {
    auto fail = [&](std::string m) {
        if (err) *err = std::move(m);
        return std::nullopt;
    };
    std::optional<std::string> t = parseTarget(url, err);
    if (!t) return std::nullopt;
    ConnectLink out;
    out.hostPort = std::move(*t);
    const size_t q = url.find('?');
    if (q != std::string_view::npos) {
        std::string_view p = url.substr(q + 1);
        if (const size_t h = p.find('#'); h != std::string_view::npos) p = p.substr(0, h);
        while (!p.empty() && (p.back() == ' ' || p.back() == '\t' || p.back() == '\r' || p.back() == '\n')) p.remove_suffix(1);
        if (p.size() > kMaxConnectParams) return fail("the link's parameters are longer than " + std::to_string(kMaxConnectParams));
        for (char c : p)
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return fail("the link's parameters hold a control character");
        out.params.assign(p);
    }
    return out;
}

bool isQuitCommand(std::string_view c) {
    while (!c.empty() && (c.front() == ' ' || c.front() == '\t')) c.remove_prefix(1);
    while (!c.empty() && (c.back() == ' ' || c.back() == '\t' || c.back() == '\r' || c.back() == '\n')) c.remove_suffix(1);
    if (c.size() != 5 || c[0] != '.') return false;
    const char* w = "quit";
    for (size_t i = 0; i < 4; i++) {
        char x = c[i + 1];
        if (x >= 'A' && x <= 'Z') x = char(x + 32);
        if (x != w[i]) return false;
    }
    return true;
}

bool RedirectQuitGuard::consumeQuit(int64_t nowMs, bool fromPage, std::string_view command, const std::string& page,
                                    uint64_t pageGeneration) {
    if (!fromPage || !isQuitCommand(command)) return false;
    const bool inWindow = armedAt_ >= 0 && nowMs >= armedAt_ && nowMs - armedAt_ <= kWindowMs;
    const bool same = page == page_ && pageGeneration == generation_;
    if (same) armedAt_ = -1;  // used (a quit from another page leaves the cover for the page that linked)
    else if (!inWindow) armedAt_ = -1;
    return inWindow && same;
}

bool RedirectLimiter::allow(int64_t nowMs) {
    int keep = 0;
    for (int i = 0; i < n_; i++)
        if (nowMs - stamps_[i] < kWindowMs && nowMs >= stamps_[i]) stamps_[keep++] = stamps_[i];
    n_ = keep;
    if (n_ >= kMax) return false;
    stamps_[n_++] = nowMs;
    return true;
}
}  // namespace fugue::pager
