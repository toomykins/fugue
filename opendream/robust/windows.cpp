#include "player.h"
#include <algorithm>
#include <cmath>

namespace robust {
namespace {

uint32_t le32(const std::string& d, size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; i++) v |= uint32_t(uint8_t(d[at + i])) << (8 * i);
    return v;
}

float length(const std::string& d) {
    if (d.starts_with("OggS")) {  // the last page says how many samples there were, the first how fast they go
        const size_t last = d.rfind("OggS"), at = d.find("\x01vorbis");
        if (d.size() < last + 14 || at == d.npos || d.size() < at + 16) return 0;
        const uint32_t rate = le32(d, at + 12);
        const uint64_t samples = le32(d, last + 6) | uint64_t(le32(d, last + 10)) << 32;
        return rate ? float(double(samples) / rate) : 0;
    }
    uint32_t speed = 0;
    for (size_t at = 12; at + 8 <= d.size();) {
        const size_t size = le32(d, at + 4);
        if (d.compare(at, 4, "fmt ") == 0 && at + 20 <= d.size())
            speed = le32(d, at + 16);
        else if (d.compare(at, 4, "data") == 0)
            return speed ? float(std::min(size, d.size() - at - 8)) / float(speed) : 0;
        at += 8 + size + size % 2;
    }
    return 0;
}

}  // namespace

bool Player::window(const std::string& name, BitReader& r) {
    if (name == "MsgOutput") {
        const std::string text = r.text(), control = r.string();
        if (control.empty())
            bs_text(byond_, text.c_str());
        else
            page([=, this] { bs_output(byond_, control.c_str(), text.c_str()); });
    } else if (name == "MsgLink") {
        page([url = r.string(), this] {
            // A world that restarts sends its players a link to itself. That is an OpenDream server, which a BYOND
            // client cannot join, so it is sent to us.
            const size_t port = url.rfind(':');
            if (!url.starts_with("byond://") || port < 8 || std::atoi(url.c_str() + port + 1) != options_.port)
                return bs_link(byond_, url.c_str());
            returnBy_ = seconds() + 300;
            restarting_ = true;  // not at once: this is in the middle of reading the session
        });
    } else if (name == "MsgWinSet" || name == "MsgWinClone") {
        const std::string control = r.string(), what = r.string();
        const bool clone = name == "MsgWinClone";
        page([=, this] { (clone ? bs_winclone : bs_winset)(byond_, control.c_str(), what.c_str()); });
    } else if (name == "MsgWinGet" || name == "MsgWinExists") {
        const uint32_t id = uint32_t(r.varI32());
        const std::string control = r.string();
        const bool exists = name == "MsgWinExists";
        const std::string property = exists ? "" : r.string();
        page([=, this] { bs_winget(byond_, id, control.c_str(), property.c_str(), exists); });
    } else if (name == "MsgMeasureText") {
        const uint32_t id = uint32_t(r.varI32());
        const std::string text = r.text();
        bs_measure(byond_, id, text.c_str(), r.varI32());
    } else if (name == "MsgBrowse") {
        const bool hasWindow = r.boolean(), hasHtml = r.boolean();
        r.pad();
        const std::string window = hasWindow ? r.string() : "";
        std::string options = hasWindow ? "window=" + window : "";
        const std::string html = hasHtml ? r.text() : "";
        const int w = r.u16(), h = r.u16();
        // The server drops "display=0", with which games store a list for their pages. Shown, it would replace the chat.
        const size_t start = html.find_first_not_of(" \t\r\n");
        if (!hasWindow && start != html.npos && (html[start] == '{' || html[start] == '[')) return true;
        // 480x480 is what the server says when the game names no size, and then a window that is open keeps its own.
        const bool open = hasHtml ? !browsed_.insert(window).second : !browsed_.erase(window);
        if (hasWindow && !(open && w == 480 && h == 480))
            options += ";size=" + std::to_string(w) + "x" + std::to_string(h);
        page([=, this] { bs_browse(byond_, hasHtml ? html.c_str() : nullptr, options.c_str()); });
    } else if (name == "MsgFtp") {
        const int file = r.i32();
        toSave_.emplace(file, r.string());
        request(file);
    } else if (name == "MsgBrowseResource") {
        const std::string file = r.string(), hash = r.bytes(32);
        if (auto it = pageFiles_.find(file); it != pageFiles_.end() && it->second == hash) return true;
        pageFiles_[file] = hash;
        if (pageFilesAsked_.insert(file).second) send("MsgBrowseResourceRequest", BitWriter().string(file));
    } else if (name == "MsgBrowseResourceResponse") {
        const std::string file = r.string();
        const std::string data = r.bytes(size_t(r.varI32()));
        if (!pageFilesAsked_.erase(file)) return true;
        bs_page_file(byond_, file.c_str(), reinterpret_cast<const uint8_t*>(data.data()), int32_t(data.size()));
        if (pageFilesAsked_.empty())
            for (auto& show : std::exchange(pages_, {})) show();
    } else if (name == "MsgAlert") {
        const uint32_t id = uint32_t(r.varI32());
        std::string s[5];
        for (std::string& x : s) x = r.text();
        const char* const buttons[3] = {s[2].c_str(), s[3].c_str(), s[4].c_str()};
        bs_alert(byond_, id, s[0].c_str(), s[1].c_str(), buttons);
    } else if (name == "MsgPrompt") {
        const uint32_t id = uint32_t(r.varI32());
        const int types = r.u16();
        const std::string title = r.text(), text = r.text(), value = r.text();
        auto only = [&](std::initializer_list<const char*> names) {
            int rest = types;
            for (const char* n : names)
                if (auto it = types_.find(n); it != types_.end()) rest &= ~it->second;
            return types && !rest;
        };
        if (!takesFiles_ && only({"File", "Icon", "Sound", "Null"}) && !only({"Null"})) {
            bs_text(byond_, "The game asks for a file, but its server cannot take one. It gets none.");
            return answer(id, bs_arg{}), true;
        }
        if (auto it = types_.find("Color"); it != types_.end() && types & it->second) colors_.insert(id);
        bs_input(byond_, id, title.c_str(), text.c_str(), value.c_str(), mask(types), nullptr, 0);
    } else if (name == "MsgPromptList") {
        const uint32_t id = uint32_t(r.varI32());
        const std::string title = r.text(), text = r.text(), value = r.text();
        const bool cancel = r.boolean();
        std::vector<std::string> choices;
        for (int n = r.varI32(); n > 0; n--) choices.push_back(r.text());
        std::vector<const char*> c;
        for (auto& s : choices) c.push_back(s.c_str());
        bs_input(byond_, id, title.c_str(), text.c_str(), value.c_str(), cancel ? 0x80 : 0, c.data(),
                 int32_t(c.size()));
    } else if (name == "MsgRequestUpload") {
        const int id = r.varI32();
        const bool wanted = r.boolean();
        const auto it = gifts_.find(id);
        uint32_t size = 0;
        const uint8_t* data = it == gifts_.end() ? nullptr : bs_file(byond_, it->second, &size);
        if (it != gifts_.end()) gifts_.erase(it);
        if (!wanted) return true;
        BitWriter w;
        w.varI32(id).varI32(int32_t(size)).bytes({reinterpret_cast<const char*>(data), size});
        send("MsgUpload", w, Delivery::ReliableUnordered);
    } else if (name == "MsgSound") {
        sound(r);
    } else if (name == "MsgSoundQuery") {
        soundQuery(r.varI32());
    } else if (name == "MsgUpdateStatPanels") {
        statPanels(r);
    } else if (name == "MsgSelectStatPanel") {
        const std::string tab = r.string();
        if (std::ranges::any_of(stat_, [&](auto& s) { return s.first == tab; })) statTab_ = tab, statChanged_ = true;
    } else {
        return false;
    }
    return true;
}

// A page may use a file that is still on its way, so it waits, and what the world does to windows keeps its order
void Player::page(std::function<void()> show) {
    if (pageFilesAsked_.empty())
        show();
    else
        pages_.push_back(std::move(show));
}

void Player::answer(uint32_t id, const bs_arg& a) {
    BitWriter w;
    w.varI32(int32_t(id));
    auto type = [&](const char* name) { w.u16(uint16_t(types_[name])); };
    const bool color = colors_.erase(id);
    if (a.kind == BS_ARG_NUM) {
        type("Num");
        w.f32(a.num);
    } else if (a.kind == BS_ARG_FILE) {
        type("File");
        w.varI32(give(a)).string(a.text).varI32(int32_t(a.size));
    } else if (a.kind == BS_ARG_TEXT && color) {
        type("Color");
        const std::string text = a.text ? a.text : "";
        unsigned c[4] = {255, 255, 255, 255};
        const std::string hex = text.starts_with('#') ? text.substr(1) : text;
        if (hex.find_first_not_of("0123456789abcdefABCDEF") == hex.npos) {
            const size_t each = hex.size() == 3 || hex.size() == 4 ? 1 : hex.size() == 6 || hex.size() == 8 ? 2 : 0;
            for (size_t i = 0; each && i < hex.size() / each; i++)
                c[i] = unsigned(std::stoi(hex.substr(i * each, each), nullptr, 16)) * (each == 1 ? 17 : 1);
        }
        for (unsigned x : c) w.u8(uint8_t(x));
    } else if (a.kind == BS_ARG_TEXT) {
        type("Text");
        w.string(a.text ? a.text : "");
    } else {
        type("Null");
    }
    send("MsgPromptResponse", w);
}

// Tells the server of a file, which it may ask for later. It says nothing about those of a verb it does not run.
int Player::give(const bs_arg& file) {
    if (gifts_.size() >= 8) gifts_.erase(gifts_.begin());
    gifts_[gift_] = file.file;
    return gift_++;
}

void Player::sound(BitReader& r) {
    Sound s;
    s.channel = r.u16(), s.volume = r.u16();
    s.offset = r.f32(), s.length = r.f32();
    s.repeat = r.u8();
    s.file = r.string();
    const bool has = r.boolean();
    const int file = has ? r.i32() : 0;
    if (s.channel || !has) {
        std::erase_if(soundsToCome_, [&](auto& x) { return !s.channel || x.second.channel == s.channel; });
        std::erase_if(playing_, [&](auto& x) { return !s.channel || x.first.channel == s.channel; });
    }
    if (!has) {
        bs_sound(byond_, BS_NO_ICON, s.channel, 0, 0);
    } else if (files_.count(file)) {
        play(file, std::move(s));
    } else {
        soundsToCome_.push_back({file, std::move(s)});
        if (asked_.insert(file).second) request(file);
    }
}

void Player::soundCame(int file, const std::string& data) {
    soundLengths_[file] = length(data);
    std::erase_if(soundsToCome_, [&](auto& s) {
        if (s.first != file) return false;
        play(file, s.second);
        return true;
    });
}

void Player::play(int file, Sound s) {
    bs_sound(byond_, files_[file], s.channel, s.repeat, s.volume);
    stillPlaying();
    s.length = soundLengths_[file];
    for (uint16_t free = 1024; !s.channel && free; free--)  // the player's client picks one of its own
        if (std::ranges::none_of(playing_, [&](auto& p) { return p.first.channel == free; })) s.channel = free;
    playing_.push_back({std::move(s), seconds()});
}

void Player::stillPlaying() {
    std::erase_if(playing_, [](auto& p) { return !p.first.repeat && seconds() - p.second >= p.first.length; });
}

void Player::soundQuery(int id) {
    stillPlaying();
    BitWriter w;
    w.varI32(id).u16(uint16_t(playing_.size()));
    for (auto& [s, from] : playing_) {
        float offset = float(seconds() - from);
        if (s.length > 0) offset = std::fmod(offset, s.length);
        w.u16(s.channel).u16(s.volume).f32(offset).f32(s.length).u8(s.repeat).string(s.file);
    }
    send("MsgSoundQueryResponse", w);
}

// OpenDream sends every tab in each tick, and fills only the one it was told is selected.
void Player::statPanels(BitReader& r) {
    stat_.clear();
    for (int tabs = r.varI32(); tabs > 0; tabs--) {
        auto& [title, rows] = stat_.emplace_back(r.string(), std::vector<Row>{});
        for (int n = r.varI32(); n > 0; n--) {
            Row row{r.text(), r.text(), ""};
            if (r.boolean()) {
                row.atom = r.string();
                if (statLooks_) r.varU32();
            }
            rows.push_back(std::move(row));
        }
    }
    statChanged_ = true;
    const bool there = statTab_ && std::ranges::any_of(stat_, [&](auto& s) { return s.first == *statTab_; });
    if (!stat_.empty() && !there && (!statTab_ || !statTab_->empty())) pickStat(stat_[0].first);
}

void Player::pickStat(const std::string& tab) {
    statTab_ = tab;
    statChanged_ = true;
    send("MsgSelectStatPanel", BitWriter().string(tab));
}

void Player::clickStat(uint32_t id, const std::string& how) {
    auto atom = std::ranges::find_if(statRefs_, [&](auto& r) { return r.second == id; });
    if (atom == statRefs_.end()) return;
    const std::string all = ";" + how + ";";
    auto has = [&](const char* key) {
        const std::string k = std::string(";") + key;
        return all.find(k + "=") != all.npos || all.find(k + ";") != all.npos;
    };
    Value v = schema_->make("OpenDreamShared.Input.SharedMouseInputSystem+StatClickedEvent");
    v.at("AtomRef") = schema_->text(atom->first);
    Value& p = v.at("Params");
    p.at("ScreenLoc") = schema_->make("OpenDreamShared.Dream.ScreenLocation");
    p.at("Right").i = has("right");
    p.at("Middle").i = has("middle");
    p.at("Shift").i = has("shift");
    p.at("Ctrl").i = has("ctrl");
    p.at("Alt").i = has("alt");
    session_->event(v);
}

void Player::stat() {
    if (!std::exchange(statChanged_, false)) return;
    std::vector<const char*> tabs;
    int selected = 0;
    const std::vector<Row>* rows = nullptr;
    for (auto& [title, lines] : stat_) {
        if (statTab_ && title == *statTab_) selected = int(tabs.size()), rows = &lines;
        tabs.push_back(title.c_str());
    }
    std::map<std::string, uint32_t> refs;
    std::vector<bs_stat_row> out;
    for (size_t i = 0; rows && i < rows->size(); i++) {
        const Row& row = (*rows)[i];
        uint32_t ref = 0;
        if (!row.atom.empty()) {
            uint32_t& id = refs[row.atom];
            if (!id) id = statRefs_.count(row.atom) ? statRefs_[row.atom] : ++lastStatRef_;
            ref = id;
        }
        out.push_back({row.name.c_str(), row.value.c_str(), ref});
    }
    statRefs_ = std::move(refs);
    bs_set_stat(byond_, tabs.data(), int32_t(tabs.size()), statTab_ && statTab_->empty() ? -1 : selected, out.data(),
                int32_t(out.size()));
}

}  // namespace robust
