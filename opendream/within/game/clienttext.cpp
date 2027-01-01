#include "clienttext.h"

#include <cstdint>
#include <cstdlib>
#include <map>
#include <vector>

namespace within::game {

namespace {

bool isWordByte(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

void appendCodePoint(std::string& b, uint32_t r) {
    // UTF-8 without a surrogate check: `\ud83d` arrives as the three bytes ED A0 BD.
    if (r < 0x80) {
        b += char(r);
    } else if (r < 0x800) {
        b += char(0xc0 | (r >> 6));
        b += char(0x80 | (r & 0x3f));
    } else if (r < 0x10000) {
        b += char(0xe0 | (r >> 12));
        b += char(0x80 | ((r >> 6) & 0x3f));
        b += char(0x80 | (r & 0x3f));
    } else {
        b += char(0xf0 | (r >> 18));
        b += char(0x80 | ((r >> 12) & 0x3f));
        b += char(0x80 | ((r >> 6) & 0x3f));
        b += char(0x80 | (r & 0x3f));
    }
}

bool hexVal(const std::string& s, uint32_t& v) {
    v = 0;
    for (unsigned char c : s) {
        if (c >= '0' && c <= '9')
            v = v << 4 | uint32_t(c - '0');
        else if (c >= 'a' && c <= 'f')
            v = v << 4 | uint32_t(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v = v << 4 | uint32_t(c - 'A' + 10);
        else
            return false;
    }
    return true;
}

const std::map<std::string, uint8_t>& articleMacros() {
    static const std::map<std::string, uint8_t> m = {{"a", 0x06},  {"an", 0x06},  {"A", 0x07},
                                                     {"An", 0x07}, {"the", 0x08}, {"The", 0x09}};
    return m;
}
const std::map<std::string, uint8_t>& plainMacros() {
    static const std::map<std::string, uint8_t> m = {
        {"he", 0x0a},   {"she", 0x0a},  {"He", 0x0b},  {"She", 0x0b},     {"his", 0x0c},     {"His", 0x0d},
        {"hers", 0x0e}, {"Hers", 0x0f}, {"him", 0x10}, {"himself", 0x11}, {"herself", 0x11}, {"s", 0x14}};
    return m;
}
const std::map<std::string, uint8_t>& toggleMacros() {
    static const std::map<std::string, uint8_t> m = {{"b", 0x17},      {"bold", 0x17}, {"i", 0x18},
                                                     {"italic", 0x18}, {"u", 0x19},    {"o", 0x1a}};
    return m;
}
const std::map<std::string, uint8_t>& colorMacros() {
    static const std::map<std::string, uint8_t> m = {{"red", 0x1f},   {"green", 0x20}, {"blue", 0x21},
                                                     {"black", 0x22}, {"white", 0x23}, {"yellow", 0x24}};
    return m;
}

struct Parser {
    const std::string& in;
    size_t i = 0;
    std::string out;
    std::map<uint8_t, bool> toggles;
    std::vector<uint8_t> colors;

    explicit Parser(const std::string& s) : in(s) {}

    void emit(uint8_t sel) {
        out += char(0xff);
        out += char(sel);
    }
    void eatNext() {  // `x\b y` arrived as x FF17 y; a tab is kept
        if (i < in.size() && in[i] == ' ') i++;
    }
    void eatPrev() {
        if (!out.empty() && out.back() == ' ') out.pop_back();
    }
    bool codePointWord(const std::string& w) {
        size_t digits = 0;
        switch (w[0]) {
            case 'x': digits = 2; break;
            case 'u': digits = 4; break;
            case 'U': digits = 6; break;
            default: return false;
        }
        if (w.size() < 1 + digits) return false;
        uint32_t r;
        if (!hexVal(w.substr(1, digits), r) || r == 0 || r > 0x10ffff) return false;
        if (r != 0x10ffff) appendCodePoint(out, r);  // `\U10FFFF` vanishes
        out += w.substr(1 + digits);
        return true;
    }
    void word(const std::string& w) {
        if (codePointWord(w)) return;
        if (auto it = articleMacros().find(w); it != articleMacros().end() && i < in.size() && in[i] == ' ') {
            emit(it->second);
            i++;
            return;
        }
        if (auto it = plainMacros().find(w); it != plainMacros().end()) {
            emit(it->second);
            return;
        }
        if (auto it = toggleMacros().find(w); it != toggleMacros().end()) {
            uint8_t sel = it->second;
            if (toggles[sel]) {
                eatPrev();
                emit(sel);
            } else {
                emit(sel);
                eatNext();
            }
            toggles[sel] = !toggles[sel];
            return;
        }
        if (auto it = colorMacros().find(w); it != colorMacros().end()) {
            uint8_t sel = it->second;
            if (colors.empty()) {
                emit(sel);
                eatNext();
                colors.push_back(sel);
            } else if (colors.back() == sel) {
                eatPrev();
                emit(0x1e);
                colors.pop_back();
            } else {
                eatPrev();
                emit(sel);
                colors.push_back(sel);
            }
            return;
        }
        if (w == "her" || w == "Her") {
            out += char(0xff);  // a lone 0xFF, no selector
            return;
        }
        if (w == "proper" || w == "improper") {
            emit(w == "proper" ? 0x15 : 0x16);
            eatNext();
            return;
        }
        if (w == "th" || w == "icon" || w == "ref" || w == "roman" || w == "Roman") return;
        if (w == "l") {
            if (toggles[0x28]) {
                eatPrev();
                emit(0x29);
            } else {
                emit(0x28);
            }
            toggles[0x28] = !toggles[0x28];
            return;
        }
        if (w == "f" || w == "font") {
            eatPrev();
            emit(0x1d);
            return;
        }
        if (w == "c") {
            if (!colors.empty()) {
                eatPrev();
                emit(0x1e);
                colors.pop_back();
            } else if (i == in.size()) {
                emit(0x1c);
            } else {
                emit(0x1e);
            }
            return;
        }
        if (w[0] == 'n') {
            out += '\n';
            out += w.substr(1);
        } else if (w[0] == 't') {
            out += '\t';
            out += w.substr(1);
        } else {
            out += '\\';
            out += w;
        }
    }
    std::string run() {
        while (i < in.size()) {
            unsigned char c = static_cast<unsigned char>(in[i]);
            if (c != '\\') {
                out += char(c);
                i++;
                continue;
            }
            if (i + 1 == in.size()) {  // a trailing lone backslash is kept
                out += '\\';
                i++;
                continue;
            }
            unsigned char n = static_cast<unsigned char>(in[i + 1]);
            if (isWordByte(n)) {
                size_t j = i + 1;
                while (j < in.size() && isWordByte(static_cast<unsigned char>(in[j]))) j++;
                std::string w = in.substr(i + 1, j - i - 1);
                i = j;
                word(w);
                continue;
            }
            switch (n) {
                case '\\':
                case '"':
                case '\'':
                case '[':
                case ']': out += char(n); break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '&': out += "&amp;"; break;
                case ' ': break;  // `x\ y` arrived as `xy`
                case '.':
                    // `\...` is a macro (0x12) unless a word byte follows it
                    if (in.compare(i + 1, 3, "...") == 0 &&
                        (i + 4 >= in.size() || !isWordByte(static_cast<unsigned char>(in[i + 4])))) {
                        emit(0x12);
                        i += 4;
                        continue;
                    }
                    out += '\\';
                    i++;
                    continue;
                default:
                    out += '\\';  // `\;` `\%` `\<LF>`: the backslash stays, the byte is plain text
                    i++;
                    continue;
            }
            i += 2;
        }
        return out;
    }
};

const std::map<uint8_t, const char*>& escToggleWords() {
    static const std::map<uint8_t, const char*> m = {
        {0x17, "bold"}, {0x18, "italic"}, {0x19, "underline"}, {0x1a, "strike"}};
    return m;
}
const std::map<uint8_t, const char*>& escColorWords() {
    static const std::map<uint8_t, const char*> m = {{0x1f, "red"},   {0x20, "green"},  {0x21, "blue"},
                                                     {0x22, "black"}, {0x23, "white"},  {0x24, "yellow"},
                                                     {0x25, "cyan"},  {0x26, "magenta"}};
    return m;
}

}  // namespace

std::string dmUnescapeClientText(const std::string& s) {
    if (s.find('\\') == std::string::npos) return s;
    Parser p(s);
    return p.run();
}

std::string dmEscapeDefault(const std::string& s) {
    if (s.find_first_of("\xff\\\"[\n\t") == std::string::npos) return s;
    std::string b;
    std::map<uint8_t, bool> open;
    std::vector<std::string> colors;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '\\' || c == '"' || c == '[') {
            b += '\\';
            b += c;
            continue;
        }
        if (c == '\n') {
            b += "\\n";
            continue;
        }
        if (c == '\t') {
            b += "\\t";
            continue;
        }
        if (static_cast<unsigned char>(c) != 0xff) {
            b += c;
            continue;
        }
        if (i + 1 >= s.size()) {
            b += c;
            break;
        }
        uint8_t sel = static_cast<uint8_t>(s[++i]);
        if (auto it = escToggleWords().find(sel); it != escToggleWords().end()) {
            if (open[sel])
                b += std::string(" \\") + it->second;
            else
                b += std::string("\\") + it->second + " ";
            open[sel] = !open[sel];
            continue;
        }
        if (auto it = escColorWords().find(sel); it != escColorWords().end()) {
            b += std::string("\\") + it->second + " ";
            colors.push_back(it->second);
            continue;
        }
        switch (sel) {
            case 0x1c:
                b += "\\color";
                colors.push_back("color");
                break;
            case 0x1e: {
                std::string w = "color";
                if (!colors.empty()) {
                    w = colors.back();
                    colors.pop_back();
                }
                b += " \\" + w;
                break;
            }
            case 0x1d: b += " \\font"; break;
            case 0x28: b += "\\link"; break;
            case 0x29: b += " \\link"; break;
            case 0x12: b += "\\..."; break;
            case 0x15: b += "\\proper "; break;
            case 0x16: b += "\\improper "; break;
            default:
                b += c;
                b += char(sel);
                break;
        }
    }
    return b;
}

}  // namespace within::game
