#include "json.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace robust {
namespace {

// Reads a string; at is on its opening quote, and is left behind its closing one.
std::string unquoted(const std::string& s, size_t& at) {
    std::string out;
    for (at++; at < s.size() && s[at] != '"'; at++) {
        if (s[at] != '\\') {
            out += s[at];
            continue;
        }
        if (++at >= s.size()) break;
        switch (s[at]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b':
            case 'f': break;
            case 'u': {
                if (s.size() - at < 5) return at = s.size(), out;
                const unsigned c = unsigned(std::strtoul(s.substr(at + 1, 4).c_str(), nullptr, 16));
                at += 4;
                if (c < 0x80) {
                    out += char(c);
                } else if (c < 0x800) {
                    out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
                } else {
                    out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
                }
                break;
            }
            default: out += s[at];
        }
    }
    at++;
    return out;
}

}  // namespace

std::string jsonQuoted(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\', out += c;
        } else if (uint8_t(c) < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", unsigned(uint8_t(c)));
            out += b;
        } else {
            out += c;
        }
    }
    return out + '"';
}

std::string jsonField(const std::string& json, std::string_view path) {
    struct Level {
        bool object;
        std::string name;
        bool value;  // past the colon
    };
    std::vector<Level> in;
    auto here = [&] {
        std::string p;
        for (const Level& l : in)
            if (l.object) p += (p.empty() ? "" : "/") + l.name;
        return p == path;
    };
    for (size_t at = 0; at < json.size();) {
        const char c = json[at];
        const bool value = in.empty() || !in.back().object || in.back().value;
        if (c == '"') {
            std::string s = unquoted(json, at);
            if (!value)
                in.back().name = std::move(s);
            else if (here())
                return s;
            continue;
        }
        at++;
        if (c == '{' || c == '[') {
            if (in.size() >= 32) return "";
            in.push_back({c == '{', "", false});
        } else if (c == '}' || c == ']') {
            if (in.empty()) return "";
            in.pop_back();
        } else if (c == ':') {
            if (!in.empty()) in.back().value = true;
        } else if (c == ',') {
            if (!in.empty()) in.back().value = false;
        } else if (uint8_t(c) > ' ') {
            const size_t end = std::min(json.find_first_of(",}] \t\r\n", at), json.size());
            if (value && here()) {
                std::string word = json.substr(at - 1, end - at + 1);
                return word == "null" ? "" : word;
            }
            at = end;
        }
    }
    return "";
}

}  // namespace robust
