#include "skin/scriptmacros.h"

#include <cctype>
#include <vector>

namespace fugue::skin {

namespace {

bool isTagStart(std::string_view s, size_t i) {
    return s[i] == '<' && i + 1 < s.size() && std::isalpha(static_cast<unsigned char>(s[i + 1]));
}

// The script without its <tag>...</tag> blocks and comments; line breaks inside them are kept so lines stay lines.
std::string stripped(std::string_view s) {
    std::string out;
    bool quoted = false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (quoted) {
            out += c;
            if (c == '\\' && i + 1 < s.size())
                out += s[++i];
            else if (c == '"' || c == '\n')
                quoted = false;
            continue;
        }
        if (c == '"') {
            quoted = true;
            out += c;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') i++;
            if (i < s.size()) out += '\n';
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            size_t e = s.find("*/", i + 2);
            e = e == std::string_view::npos ? s.size() : e + 2;
            for (size_t j = i; j < e; j++)
                if (s[j] == '\n') out += '\n';
            i = e - 1;
        } else if (isTagStart(s, i)) {
            size_t n = i + 1;
            while (n < s.size() && std::isalnum(static_cast<unsigned char>(s[n]))) n++;
            std::string close = "</";
            for (size_t j = i + 1; j < n; j++) close += char(std::tolower(static_cast<unsigned char>(s[j])));
            size_t e = s.size();  // an unclosed block runs to the end, as the parser reports it
            for (size_t at = i + 1; at + close.size() <= s.size(); at++) {
                bool match = true;
                for (size_t j = 0; j < close.size() && match; j++)
                    match = std::tolower(static_cast<unsigned char>(s[at + j])) == close[j];
                if (!match) continue;
                const size_t gt = s.find('>', at);
                e = gt == std::string_view::npos ? s.size() : gt + 1;
                break;
            }
            for (size_t j = i; j < e; j++)
                if (s[j] == '\n') out += '\n';
            i = e - 1;
        } else {
            out += c;
        }
    }
    return out;
}

size_t indentOf(const std::string& l) {
    size_t n = 0;
    while (n < l.size() && (l[n] == ' ' || l[n] == '\t')) n++;
    return n;
}

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    return std::string(s.substr(a, b - a));
}

// `return` followed by its value: a quoted string with \" \\ \n escapes (\... is kept as written), else the rest.
bool returnValue(std::string_view rest, std::string& out) {
    std::string r = trim(rest);
    if (r.size() < 6 || r.compare(0, 6, "return") != 0 ||
        (r.size() > 6 && !std::isspace(static_cast<unsigned char>(r[6]))))
        return false;
    r = trim(std::string_view(r).substr(6));
    out.clear();
    if (r.empty() || r[0] != '"') {
        out = r;
        return true;
    }
    for (size_t i = 1; i < r.size() && r[i] != '"'; i++) {
        if (r[i] != '\\' || i + 1 >= r.size()) {
            out += r[i];
            continue;
        }
        const char e = r[++i];
        if (e == 'n')
            out += '\n';
        else if (e == '.' && r.compare(i, 3, "...") == 0) {
            out += kScriptEditSuffix;
            i += 2;
        } else
            out += e;
    }
    return true;
}

// The key spec before a `return` or `set` on an entry line, else the whole line.
std::string specOf(const std::string& line, size_t& bodyAt) {
    const std::string t = trim(line);
    for (size_t i = 0; i < t.size(); i++) {
        if (i && !std::isspace(static_cast<unsigned char>(t[i - 1]))) continue;
        for (std::string_view kw : {"return", "set"})
            if (t.compare(i, kw.size(), kw) == 0 &&
                (i + kw.size() == t.size() || std::isspace(static_cast<unsigned char>(t[i + kw.size()])))) {
                bodyAt = i;
                return trim(std::string_view(t).substr(0, i));
            }
    }
    bodyAt = t.size();
    return t;
}

}  // namespace

MacroSet parseScriptMacros(std::string_view script) {
    std::vector<std::string> lines;
    const std::string s = stripped(script);
    for (size_t a = 0; a <= s.size();) {
        size_t b = s.find('\n', a);
        if (b == std::string::npos) b = s.size();
        std::string l = s.substr(a, b - a);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(l);
        a = b + 1;
    }
    MacroSet set;
    set.name = "client.script";
    for (size_t i = 0; i < lines.size(); i++) {
        if (indentOf(lines[i]) != 0 || trim(lines[i]) != "macro") continue;
        size_t entryIndent = 0;
        while (++i < lines.size()) {
            const std::string& l = lines[i];
            if (trim(l).empty()) continue;
            const size_t ind = indentOf(l);
            if (ind == 0) {
                i--;  // the next top-level statement
                break;
            }
            if (!entryIndent) entryIndent = ind;
            if (ind != entryIndent) continue;  // a body line of an entry that has no return
            size_t bodyAt = 0;
            const std::string spec = specOf(l, bodyAt);
            std::string command;
            bool found = returnValue(trim(l).substr(bodyAt), command);
            for (size_t j = i + 1; !found && j < lines.size(); j++) {
                if (trim(lines[j]).empty()) continue;
                if (indentOf(lines[j]) <= entryIndent) break;
                found = returnValue(lines[j], command);
            }
            MacroEntry e;
            if (!found || command.empty() || !parseMacroName(spec, e.key, e.rep)) continue;
            e.spec = spec;
            e.command = command;
            set.entries.push_back(e);
        }
    }
    set.reindex();
    return set;
}

}  // namespace fugue::skin
