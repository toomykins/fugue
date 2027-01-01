#include "byond_server.h"
#include "turfmap.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game/clienttext.h"
#include "game/wire.h"
#include "net/platform.h"
#include "net/resid.h"
#include "net/server.h"
#include "proto/messages.h"
#include "proto/resource_msgs.h"

namespace net = within::net;
namespace proto = within::proto;
using namespace within::game;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t kSelf = 1;  // the player's id in the client's mob table
constexpr uint16_t kSelfKey = 1;
constexpr uint32_t kNoLook = 0xffff;       // what the wire says for nothing
constexpr uint32_t kAreaAppid = 1;         // what gridPreambleBody20 binds every cell to
constexpr uint32_t kFirstAppid = 0x10000;  // clear of kNoLook
constexpr uint8_t kRefFile = 5;
constexpr uint32_t kNoPlace = 0xffff;                                                     // in the list of files
constexpr uint8_t kRefObj = 1, kRefMob = 2, kRefTurf = 3, kRefTurfId = 7, kSubClick = 3;  // what a click names, and is
constexpr uint8_t kSubDoubleClick = 4, kSubDown = 6;
constexpr uint16_t kDropped = 0x0092, kDragged = 0x0093, kWheel = 0x010a;
// What the client tells of the mouse: Click, MouseDown, MouseDrop, MouseDrag, and with the second word MouseWheel. The
// caller tells double clicks by their time; a client that is asked for them sends one in place of the second click.
constexpr uint32_t kMouse = 0x80000000u | 0x01000000 | 0x00800000 | 0x00400000 | 0x0004, kMouseMore = 0x02;
constexpr uint32_t kHoverOver = 0x0800, kHoverMove = 0x80000 | 0x100000;
constexpr uint16_t kProd = 0x00b7, kDeclareRsc = 0x003c;  // client -> server
constexpr uint16_t kTopic = 0x0081, kChoices = 0x0064, kPick = 0x0063;
constexpr uint16_t kHud = 0x0076, kLink = 0x0079, kBrowse = 0x0084, kWinset = 0x00a8, kWinget = 0x00a9,
                   kOutput = 0x00a7, kWinclone = 0x00b1, kAlert = 0x0092, kInput = 0x0062, kPageFiles = 0x00fe,
                   kGift = 0x0028, kGiftDone = 0x0029, kSound = 0x006d, kAnimate = 0x00f0, kFlick = 0x006c,
                   kTurfVis = 0x00d8, kChoiceList = 0x003f, kPicked = 0x0039,
                   kMeasure = 0x00fc;  // server -> client; kMeasure both ways
constexpr uint32_t kApprOverride = 0x40000;
constexpr uint8_t kTagObj = 0x02;  // DM's tag of an obj
constexpr uint8_t kStatText = 0x06, kStatTabs = 0x02, kStatSelected = 0x04;
constexpr uint32_t kNullRef = 0xffff0000u;
constexpr uint8_t kPickedText = 0x06, kFilterList = 0x40, kFilterView = 0x01, kClientView = 0x7d;
constexpr uint8_t kVerbPlain = 0x04, kVerbHidden = 0x01, kVerbSrcIs = 0x02, kVerbNoPopup = 0x40;
constexpr uint32_t kAtomArg = 0x0123;  // mob, obj, turf, area
constexpr uint16_t kFreed = 0x0073, kLookPoll = 0x000c, kObjPoll = 0x003d, kObjGone = 0x006f;
constexpr uint8_t kKindFile = 0, kKindSound = 2, kKindIcon = 3, kKindGif = 0x0d;

std::string str(const char* s) { return s ? s : ""; }

uint32_t rd32(const Bytes& b, size_t at) {
    return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}

uint8_t kindOf(const uint8_t* d, size_t n) {
    auto starts = [&](const char* m, size_t len) { return n >= len && std::memcmp(d, m, len) == 0; };
    if (starts("\x89PNG", 4)) return kKindIcon;
    if (starts("GIF8", 4)) return kKindGif;
    if (starts("OggS", 4) || starts("RIFF", 4) || starts("MThd", 4) || starts("ID3", 3)) return kKindSound;
    return kKindFile;
}

// A filter as the wire has it: the parameters its type takes, in the order of their bits. `icon`: its place in the list.
ApprFilter wireFilter(const bs_filter& f, uint32_t icon) {
    static const std::map<int, uint32_t> kTakes = {{1, 0x01},  {2, 0x23},    {3, 0x1f},  {4, 0x0c},  {5, 0x3d},
                                                   {6, 0x87d}, {7, 0x32c},   {8, 0x32d}, {9, 0x420}, {10, 0x1d},
                                                   {11, 0x1d}, {13, 0x672c}, {14, 0x13}};
    ApprFilter o;
    const auto takes = kTakes.find(f.type);
    if (takes == kTakes.end()) return o;
    o.type = uint8_t(f.type), o.mask = takes->second;
    auto number = [&](float v) { put32(o.params, std::bit_cast<uint32_t>(v)); };
    for (uint32_t bit = 1; bit <= 0x4000; bit <<= 1) {
        if (!(o.mask & bit)) continue;
        switch (bit) {
            case 0x01: number(f.size); break;
            case 0x02: put32(o.params, f.rgba); break;
            case 0x04: number(f.x); break;
            case 0x08: number(f.y); break;
            case 0x10: number(f.offset); break;
            case 0x20: put16(o.params, uint16_t(f.flags)); break;
            case 0x40: number(f.repeat); break;
            case 0x100: put32(o.params, icon); break;
            case 0x200:
                for (char c : str(f.render_source)) o.params.push_back(uint8_t(c));
                o.params.push_back(0);
                break;
            case 0x400:
                for (float v : f.matrix) number(v);
                break;
            case 0x800: number(f.falloff); break;
            case 0x2000: o.params.push_back(uint8_t(f.blend)); break;
            case 0x4000: o.params.push_back(0); break;  // no transform
        }
    }
    return o;
}

struct Spot {
    int x = 0, y = 0, z = 0;
    bool operator==(const Spot&) const = default;
    auto operator<=>(const Spot&) const = default;
};
struct Look {
    bool given = false;  // by bs_set_look: until then it is only a name that others use
    ApprArgs args;
    uint32_t icon = BS_NO_ICON;
    bool missing = false, asked = false;  // the icon
    std::vector<uint32_t> overlays, underlays, verbs, vis;
    std::vector<Spot> visTurfs;
    bool holds() const { return !vis.empty() || !visTurfs.empty(); }
    uint32_t hover = 0;
    int pins = 0;          // animations that use it
    bool dropped = false;  // but for those and its owners
    std::array<int16_t, 4> offset{};
    // The appearance id, by the icon it inherits, whether the offsets are in it, and its place on the screen.
    std::map<std::tuple<uint32_t, bool, std::string>, uint32_t> wire;
    std::set<uint32_t> owners;  // the looks that wear this one
};
struct Atom {
    Spot at;
    uint32_t look = 0;
    uint32_t slot = 0;  // its place in the client's obj table
    uint16_t key = 0;
    // Shown is on the map; held is off it, as part of something else.
    bool shown = false, held = false;
    Spot shownAt;
    uint32_t shownAs = 0;
    uint32_t birth = 0;  // of the client's record of it
    bool known = false;  // the client has a record of it, on its map or not
    uint64_t left = 0;   // when it left the client's map, by bs_server::leaves; 0 while it is on it
};
struct Def {
    const Bytes* body;            // the key in appids
    std::vector<uint32_t> parts;  // overlays and underlays
};
struct Hud {
    uint32_t atom = 0, look = 0;
    std::string loc;
    uint32_t slot = 0;
    uint16_t key = 0;
    bool shown = false;
    uint32_t shownAs = 0;
};
struct Carried {  // as the client was told
    uint32_t slot = 0, as = 0;
    bool own = false;  // the slot is not that of a Hud
};
// Something the client has a record of, as the wire names it.
struct Target {
    enum Kind : uint8_t { None = 0, Turf = 1, Obj = 2, Mob = 3, Image = 13 } kind = None;
    uint32_t ref = 0;
    uint16_t key = 0;
    uint32_t birth = 0;
    explicit operator bool() const { return kind != None; }
    uint64_t id() const { return uint64_t(kind) << 32 | ref; }
    bool operator==(const Target&) const = default;
};
struct Member {  // of a vis_contents, by its Target kind
    uint8_t type = 0;
    uint32_t value = 0;
    bool operator==(const Member&) const = default;
};
struct Image {
    int over = 0;
    uint32_t atom = 0, look = 0;
    Spot at;
    Target told;
    uint32_t shownAs = 0;
    std::vector<Member> vis, visTold;
};
struct Subject {  // of an animation
    int over = 0;
    uint32_t id = 0;
    Spot at;
    auto operator<=>(const Subject&) const = default;
};
// animate() calls on one thing: sequences of steps, each beginning at a time of its own.
struct Run {
    struct Step {
        uint32_t from = 0, to = 0;  // looks
        double ms = 0;
        int loop = 1, easing = 0;
        uint32_t flags = 0;
        bool head = false;
        Clock::time_point at;  // of a head
    };
    std::vector<Step> steps;
    bool dirty = true, endless = false;
    Clock::time_point ends;
    Target told;
    std::vector<uint32_t> as;  // the appearances sent
};
struct Flash {
    Subject on;
    uint32_t icon = 0;
    std::string state;
};
struct Question {
    uint32_t id = 0;
    std::vector<std::string> choices;
    int picked = -1;
};
struct Queued {
    bs_event e{};
    std::string text;
    std::vector<bs_arg> args;
    std::vector<std::string> strings;  // of args, one each
};
struct File {
    uint32_t id = 0;
    uint8_t kind = 0;
    std::string name;
    size_t size = 0;
};
struct StatRow {
    std::string name, value;
    uint32_t ref = 0;
    bool operator==(const StatRow&) const = default;
};
struct Stat {
    std::vector<std::string> tabs;
    int selected = 0;  // told: the client's index, which past the tabs is one of verbs
    std::vector<StatRow> rows;
};
struct Frame {
    uint16_t type;
    Bytes body;
};

}  // namespace

struct bs_server {
    std::unique_ptr<net::Server> net;
    std::vector<net::Event> inbox;
    size_t inboxAt = 0;
    std::deque<Queued> events;
    Queued handed;

    // the scene
    int maxX = 1, maxY = 1, viewW = 15, viewH = 15, iconSize = 32;
    int tickMs = 100;
    std::string name = "OpenDream", dmf;
    std::unordered_map<uint32_t, Look> looks;
    TurfMap turfs;
    std::unordered_map<uint32_t, Atom> atoms;
    std::set<uint32_t> changed;            // atoms
    std::vector<Hud> screen;               // in the client's order
    std::map<uint32_t, uint32_t> carried;  // atom -> look
    std::map<uint32_t, Carried> carriedTold;
    bool carriedChanged = false;
    std::map<uint32_t, Image> images;
    std::map<Subject, Run> runs;
    std::vector<Flash> flashes;
    std::map<uint64_t, std::vector<Member>> visTold;  // by holder
    std::set<uint64_t> visStale;                      // the client may have lost these
    size_t visLooks = 0;                              // how many looks hold something
    size_t turfLooks = 0;                             // and how many of them turfs
    std::set<uint32_t> turfAtoms;                     // the atoms with such a look
    // The turfs that something shown holds, by cell, and the appearance the client was told; 0: none, or it is in the
    // window, where the grid tells it.
    std::map<uint32_t, uint32_t> watched;
    std::vector<uint32_t> unwatched;  // to take back
    bool visChanged = false;
    uint32_t births = 0;
    std::map<uint32_t, proto::VerbEntry> verbs;
    std::vector<uint32_t> clientVerbs;
    std::vector<File> files;
    std::unordered_map<uint32_t, size_t> fileAt;
    Spot self;  // z 0: not on the map
    uint32_t selfAtom = 0, selfLook = 0, sight = 0;
    struct Eye {
        Spot at;
        uint32_t atom = 0;  // 0: the body
        int over = BS_OVER_SELF;
    };
    std::optional<Eye> eyeSet;
    int seeInvisible = 0;
    std::vector<uint32_t> wanted;
    std::map<Bytes, uint32_t> appids;  // by content, with a zero for the id
    std::unordered_map<uint32_t, Def> defs;
    std::filesystem::path store;
    uint32_t nextAppid = kFirstAppid, nextSlot = 0;
    std::unordered_map<uint32_t, uint32_t> bySlot;
    // The client keeps the record of what leaves its map until it is told that it is gone: the longest away first, past
    // kMostAway of them, or the client's work would grow with every step the player takes.
    static constexpr size_t kMostAway = 2000;
    std::deque<std::pair<uint32_t, uint64_t>> away;  // atom, its `left`
    uint64_t leaves = 0;
    std::vector<uint32_t> gone;  // slots to say so of
    bool turfsChanged = false, looksChanged = false, screenChanged = true;

    // the session
    net::ConnId player = 0;
    enum class Phase { None, Waiting, Prod, Drain, Live } phase = Phase::None;
    Clock::time_point due;
    bool prodded = false, declared = false, listed = false;
    std::vector<Frame> burst;
    std::vector<Frame> early;  // what came before the player was in
    std::vector<Question> lists;
    std::set<uint32_t> verbsWanted, verbsTold;
    bool clientVerbsChanged = false;
    size_t burstAt = 0;
    std::unordered_set<uint32_t> sent;
    size_t filesTold = 0;
    uint32_t largestGift = 0;
    struct Gift : File {
        std::ofstream out;
        size_t got = 0;
        uint32_t packet = 0;  // the one to come
    };
    std::optional<Gift> gift;  // a file on its way from the player
    Bytes lent;
    std::deque<Bytes> outgoing;                   // resource data, let out as the connection drains
    std::map<uint32_t, File> kept;                // those bs_save offered, which are in no list
    std::deque<std::pair<File, uint32_t>> asked;  // files, and the packet to go on from
    struct {
        int x0 = 0, y0 = 0, w = 0, h = 0, z = 0;
    } win;
    std::vector<uint32_t> cells;
    Spot selfTold, bodyTold, eyeTold;  // bodyTold: where the body stands, or what it is in
    EyeSel eyeOnTold;
    bool selfShown = false, inTold = false;  // inTold: the client knows what the body is in
    uint32_t selfAs = 0, sightTold = 0;
    int seeTold = 0;
    Stat stat, statTold;
    bool statChanged = false;
    uint8_t statToken = 0;                             // the client's count of its picks, which our frames repeat
    std::unordered_map<uint32_t, uint32_t> statSlots;  // the ref of a row -> its place in the client's obj table
    std::set<uint32_t> statWorn;

    // ---- sending ----

    std::vector<Frame>* into = nullptr;  // the login burst while it is being built
    void send(uint16_t type, Bytes body) {
        if (into)
            into->push_back({type, std::move(body)});
        else if (player)
            net->send(player, type, body);
    }

    Bytes metricBody() const {
        Bytes b;
        put32(b, uint32_t(tickMs));
        put32(b, uint32_t(tickMs));
        return b;
    }

    void ui(uint16_t type, Bytes body) {
        if (phase == Phase::Live)
            send(type, std::move(body));
        else if (player)
            early.push_back({type, std::move(body)});
    }

    void tellVerbs(const std::vector<uint32_t>& ids) {
        for (uint32_t id : ids) {
            verbsWanted.insert(id);
            auto it = verbs.find(id);
            if (it != verbs.end() && verbsTold.insert(id).second)
                send(ft::VerbEntry, proto::encodeVerbEntry(it->second));
        }
    }

    static Bytes verbSection(const std::vector<uint32_t>& ids) {
        return verbSectionIds(std::vector<uint16_t>(ids.begin(), ids.end()), true);
    }

    // The /client's own look, which is what carries its verbs.
    void bindClient() {
        clientVerbsChanged = false;
        tellVerbs(clientVerbs);
        ApprArgs c;
        c.flags = kFlagsClient, c.name = "client", c.w = c.h = 32;
        c.verbSection = verbSection(clientVerbs);
        const uint32_t look = define(c);
        tell(look);
        Bytes b;
        put32(b, look);
        b.resize(12);
        send(ft::Bind38, b);
    }

    void tellFiles() {
        if (filesTold == files.size() && listed) return;
        Bytes b;
        for (; filesTold < files.size(); filesTold++) {
            put32(b, files[filesTold].id);
            b.push_back(files[filesTold].kind);
            if (b.size() >= 32000) send(ft::ResourceList, std::exchange(b, {}));
        }
        if (!b.empty() || !listed) send(ft::ResourceList, std::move(b));
        listed = true;
    }

    // The appearance id of a look, which goes out first if the client lacks it. `icon`: what its owner has. An atom's
    // pixel offsets travel in its own record (offsetOf), and those of a turf or an overlay in the appearance.
    uint32_t wire(uint32_t id, bool placed, uint32_t icon = BS_NO_ICON, int depth = 0,
                  const std::string& screenLoc = {}) {
        auto it = looks.find(id);
        if (it == looks.end() || !it->second.given || depth > 16) return blank();
        Look& l = it->second;
        if (l.missing && !l.asked) l.asked = true, wanted.push_back(id);
        const uint32_t own = l.icon == BS_NO_ICON ? icon : l.icon;
        ApprArgs a = l.args;
        if (depth && !(a.extraFlags & kApprDirValid)) a.dir = 2;  // any other says that it has a dir of its own
        // A part that is never given is one that draws nothing, OpenDream's look 0: vg's doors have it, by `overlays = 0`.
        for (uint32_t o : l.overlays)
            if (given(o)) a.overlays.push_back(wire(o, true, own, depth + 1));
        for (uint32_t o : l.underlays)
            if (given(o)) a.underlays.push_back(wire(o, true, own, depth + 1));
        if (depth == 0) tellVerbs(l.verbs);
        auto w = l.wire.find({own, placed, screenLoc});
        if (w != l.wire.end() && !whole(w->second)) l.wire.erase(w), w = l.wire.end();
        if (w == l.wire.end()) {
            if (auto f = fileAt.find(own); f != fileAt.end())
                a.iconResId = uint32_t(f->second);  // its place in the list
            a.attrs.screenLoc = screenLoc;
            if (placed) {
                a.attrs.pixelX = l.offset[0], a.attrs.pixelY = l.offset[1];
                a.attrs.pixelW = l.offset[2], a.attrs.pixelZ = l.offset[3];
            }
            w = l.wire.emplace(std::tuple(own, placed, screenLoc), define(a)).first;
        }
        tell(w->second);
        return w->second;
    }

    bool given(uint32_t look) const {
        const auto it = looks.find(look);
        return it != looks.end() && it->second.given;
    }

    uint32_t define(ApprArgs a) {
        a.appid = 0;
        Bytes b = atomAppearance(a);
        std::vector<uint32_t> parts(a.overlays.begin(), a.overlays.end());
        parts.insert(parts.end(), a.underlays.begin(), a.underlays.end());
        auto [it, fresh] = appids.emplace(b, nextAppid);
        if (fresh) { defs[nextAppid++] = {&it->first, std::move(parts)}; }
        return it->second;
    }

    // Whether the appearance and all its parts are still defined.
    bool whole(uint32_t appid) const {
        auto it = defs.find(appid);
        return it != defs.end() && std::ranges::all_of(it->second.parts, [&](uint32_t p) { return whole(p); });
    }

    void tell(uint32_t appid) {
        if (!sent.insert(appid).second) return;
        tellFiles();
        Bytes b = *defs.at(appid).body;
        for (int i = 0; i < 4; i++) b[size_t(i)] = uint8_t(appid >> (8 * i));
        send(ft::Appearance, std::move(b));
    }

    uint32_t blank() {
        ApprArgs a;
        a.marker = kMarkerObj, a.flags = kFlagsObj;
        a.w = a.h = uint16_t(iconSize);
        const uint32_t id = define(a);
        tell(id);
        return id;
    }

    void forget(uint32_t id, int depth = 0) {
        auto it = looks.find(id);
        if (it == looks.end() || depth > 16) return;
        it->second.wire.clear();
        for (uint32_t o : it->second.owners) forget(o, depth + 1);
    }

    // ---- the view ----

    bool wide() const { return maxX > viewW; }
    bool tall() const { return maxY > viewH; }
    Spot eye() const { return eyeSet ? eyeSet->at : self; }
    int eyeX() const { return wide() ? eye().x : maxX / 2 + 1; }  // of the middle of the picture
    int eyeY() const { return tall() ? eye().y : maxY / 2 + 1; }

    ActEnv env() const {
        ActEnv e;
        e.scrollX = wide(), e.scrollY = tall();
        e.maxX = maxX, e.maxY = maxY, e.iconSize = iconSize;
        e.sight = sight, e.seeInvisible = uint8_t(std::clamp(seeInvisible, 0, 255));
        // The view glides at the rate of the player's mob
        if (auto it = looks.find(selfLook); it != looks.end())
            e.glideSize = it->second.args.attrs.glideSize, e.apprFlags = it->second.args.attrs.appearanceFlags;
        return e;
    }

    // Sends the block of turfs around the eye when it no longer covers the view, or one of them changed.
    void slide() {
        const int z = eye().z;
        if (!z && win.w) return;  // nowhere: the client keeps the picture it has
        auto span = [](int view, int most) { return std::max(1, std::min(2 * (view / 2 + 6) + 1, most)); };
        auto origin = [](int eye, int n, int most) { return std::clamp(eye - 1 - (n - 1) / 2, 0, most - n); };
        const int w = span(viewW, maxX), h = span(viewH, maxY);
        const int lx = std::max(eyeX() - 1 - viewW / 2, 0), hx = std::min(eyeX() - 1 + viewW / 2, maxX - 1);
        const int ly = std::max(eyeY() - 1 - viewH / 2, 0), hy = std::min(eyeY() - 1 + viewH / 2, maxY - 1);
        const bool covers = win.z == z && win.w == w && win.h == h && lx >= win.x0 && hx < win.x0 + w && ly >= win.y0 &&
                            hy < win.y0 + h;
        if (covers && !turfsChanged && !looksChanged) return;
        if (!covers) win = {origin(eyeX(), w, maxX), origin(eyeY(), h, maxY), w, h, z};
        turfsChanged = false;
        std::vector<uint32_t> now;
        for (int y = win.y0 + 1; y <= win.y0 + h; y++)
            for (int x = win.x0 + 1; x <= win.x0 + w; x++) {
                const uint32_t look = turfs.get(x, y, win.z);
                now.push_back(look ? wire(look, true) : blank());
            }
        if (covers && now == cells) return;
        cells = std::move(now);
        for (const auto& [id, list] : visTold)
            if (id >> 32 == Target::Turf && inWindow(spotOf(uint32_t(id)))) visStale.insert(id);
        send(ft::Grid61, mapGridBody61(cells, win.x0, win.y0, win.z - 1));
        AreaBinds binds;
        if (into) binds.emplace_back(0, kAreaAppid);
        send(ft::Grid20, areaGridBody20(std::vector<uint32_t>(cells.size(), 0), binds));
    }

    bool inWindow(const Spot& s) const {
        return s.x > win.x0 && s.x <= win.x0 + win.w && s.y > win.y0 && s.y <= win.y0 + win.h && s.z == win.z;
    }

    bool onMap(const Spot& s) const {
        return s.x > 0 && s.x <= maxX && s.y > 0 && s.y <= maxY && s.z > 0 &&
               uint64_t(s.z) * uint64_t(maxX) * uint64_t(maxY) <= 0xffffffff;
    }
    bool shows(const Spot& s) const {
        return inWindow(s) || (!watched.empty() && onMap(s) && watched.count(cellOf(s)));
    }

    // Finds the turfs that something shown holds, and says whether they are others than before.
    bool watch(bool all) {
        if ((!all && !visChanged) || (!turfLooks && watched.empty())) return false;
        std::set<uint32_t> now;
        std::vector<uint32_t> todo;
        auto add = [&](uint32_t look) {
            if (auto it = looks.find(look); it != looks.end())
                for (const Spot& t : it->second.visTurfs)
                    if (onMap(t) && now.insert(cellOf(t)).second) todo.push_back(turfs.get(t.x, t.y, t.z));
        };
        if (turfLooks) {
            for (const Hud& h : screen) add(h.look);
            for (const auto& [id, i] : images) add(i.look);
            add(selfLook);
            for (int y = win.y0 + 1; y <= win.y0 + win.h; y++)
                for (int x = win.x0 + 1; x <= win.x0 + win.w; x++) add(turfs.get(x, y, win.z));
            std::set<uint32_t> others = turfAtoms;
            do {
                while (!todo.empty()) {
                    const uint32_t look = todo.back();
                    todo.pop_back();
                    add(look);
                }
                std::erase_if(others, [&](uint32_t id) {
                    const Atom& a = atoms.at(id);
                    if (a.at.x && !inWindow(a.at) && !(onMap(a.at) && now.count(cellOf(a.at)))) return false;
                    add(a.look);
                    return true;
                });
            } while (!todo.empty());
        }
        const size_t before = watched.size();
        std::erase_if(watched, [&](const auto& t) {
            if (now.count(t.first)) return false;
            unwatched.push_back(t.first);
            return true;
        });
        bool other = watched.size() != before;
        for (uint32_t cell : now) other |= watched.emplace(cell, 0).second;
        return other;
    }

    void moveAtoms(bool all) {
        std::vector<InViewObj> fresh;
        std::vector<proto::InViewRec> off;
        auto one = [&](uint32_t id, Atom& a) {
            if (!shows(a.at)) {
                if (a.shown) {
                    off.push_back({a.slot, a.key});
                    a.left = ++leaves;
                    away.emplace_back(id, a.left);
                }
                a.shown = false;
                return;
            }
            if (a.held) off.push_back({a.slot, a.key});
            a.held = false, a.left = 0;
            const uint32_t as = wire(a.look, false);
            if (!a.shown) {
                fresh.push_back(record(a, as));
            } else if (a.shownAs != as || a.shownAt != a.at) {
                const auto px = offsetOf(a.look);
                const bool worn = a.shownAs != as;
                send(ft::InView, inView08Update(a.slot, a.key, a.shownAt != a.at, a.at.x, a.at.y, a.at.z, worn,
                                                dirOf(a.look), worn, as, worn ? px.data() : nullptr));
            }
            a.shown = true, a.shownAt = a.at, a.shownAs = as;
        };
        if (all) {
            std::map<uint32_t, uint32_t> order;
            for (auto& [id, a] : atoms) order[a.slot] = id;
            for (auto& [slot, id] : order) one(id, atoms.at(id));
        } else {
            for (uint32_t id : changed)
                if (auto it = atoms.find(id); it != atoms.end()) one(id, it->second);
        }
        changed.clear();
        takeOff(off);
        while (away.size() > kMostAway) {
            const auto [id, left] = away.front();
            away.pop_front();
            auto it = atoms.find(id);
            if (it == atoms.end() || it->second.left != left || it->second.held) continue;
            it->second.known = false, it->second.left = 0;
            gone.push_back(it->second.slot);
        }
        if (!gone.empty()) {
            Bytes b;
            for (uint32_t slot : gone) put32(b, slot);
            gone.clear();
            send(kObjGone, std::move(b));
        }
        if (!fresh.empty())
            for (Bytes& c : inView08Chunks(fresh)) send(ft::InView, std::move(c));
    }

    // Off the client's map. Together, as it puts its objs in order anew after every frame that takes one off.
    void takeOff(const std::vector<proto::InViewRec>& off) {
        for (size_t i = 0; i < off.size(); i += 250) {
            proto::InView08 v;
            v.flags = 1, v.hasTail = true;
            v.neu.assign(off.begin() + long(i), off.begin() + long(std::min(i + 250, off.size())));
            send(ft::InView, proto::encodeWorld(v));
        }
    }

    InViewObj record(Atom& a, uint32_t as) {
        InViewObj r;
        r.slot = a.slot, r.ref = a.key, r.x = a.at.x, r.y = a.at.y, r.z = a.at.z, r.appid = as;
        r.dir = dirOf(a.look);
        const auto px = offsetOf(a.look);
        r.pixelX = px[0], r.pixelY = px[1], r.pixelW = px[2], r.pixelZ = px[3];
        a.birth = ++births, a.known = true;
        visStale.insert(Target{Target::Obj, a.slot}.id());
        return r;
    }

    // ---- what things hold, images, animations ----

    uint32_t cellOf(const Spot& s) const {
        return uint32_t(s.x - 1) + uint32_t(maxX) * (uint32_t(s.y - 1) + uint32_t(maxY) * uint32_t(s.z - 1));
    }
    Spot spotOf(uint32_t cell) const {
        const uint32_t w = uint32_t(maxX), h = uint32_t(maxY);
        return {int(cell % w) + 1, int(cell / w % h) + 1, int(cell / (w * h)) + 1};
    }

    Target atomTarget(uint32_t id) const {
        if (id == selfAtom && id) return {Target::Mob, kSelf, kSelfKey, 0};
        auto it = atoms.find(id);
        if (it != atoms.end() && it->second.shown)
            return {Target::Obj, it->second.slot, it->second.key, it->second.birth};
        for (const Hud& h : screen)
            if (h.atom == id && h.shown && h.look) return {Target::Obj, h.slot, h.key, 0};
        if (it != atoms.end() && it->second.held)
            return {Target::Obj, it->second.slot, it->second.key, it->second.birth};
        return {};
    }

    Target target(int over, uint32_t id, const Spot& at) const {
        if (over == BS_OVER_SELF) return {Target::Mob, kSelf, kSelfKey, 0};
        if (over == BS_OVER_TURF) return shows(at) ? Target{Target::Turf, cellOf(at)} : Target{};
        if (over == BS_OVER_ATOM) return atomTarget(id);
        if (over == BS_OVER_IMAGE)
            if (auto it = images.find(id); it != images.end() && it->second.told)
                return {Target::Image, id, 0, it->second.told.birth};
        return {};
    }

    const Look* holderOf(uint32_t look) const {
        auto it = looks.find(look);
        return it == looks.end() || !it->second.holds() ? nullptr : &it->second;
    }

    // A holder's list names the client's records, so what is not on the player's map or screen gets one off the map.
    void moveVis(bool all) {
        if (!all && !visChanged) return;
        visChanged = false;
        if (!visLooks && visTold.empty() && images.empty() && watched.empty() && unwatched.empty()) {
            visStale.clear();
            return;
        }
        std::unordered_multimap<uint32_t, Image*> on;
        for (auto& [id, i] : images)
            if (i.over == BS_OVER_ATOM) on.emplace(i.atom, &i);
        std::map<uint64_t, std::vector<Member>> now;
        std::map<uint32_t, uint32_t> heldBy;  // of the turfs that hold something, their looks
        std::set<uint32_t> restate;           // turfs
        std::map<uint64_t, uint16_t> keys;
        std::vector<InViewObj> fresh;
        std::vector<Bytes> after;
        std::set<uint32_t> needed;
        std::vector<uint32_t> todo;
        auto items = [&](uint32_t look) {
            std::vector<Member> out;
            const Look* holder = holderOf(look);
            if (!holder) return out;
            for (uint32_t id : holder->vis) {
                Target t = atomTarget(id);
                auto it = atoms.find(id);
                if (it != atoms.end() && !it->second.shown && (!t || it->second.held) && id != selfAtom) {
                    Atom& a = it->second;
                    const uint32_t as = wire(a.look, false);
                    if (!a.held) {
                        InViewObj r = record(a, as);
                        r.offView = true;
                        fresh.push_back(r);
                    } else if (a.shownAs != as) {
                        const auto px = offsetOf(a.look);
                        after.push_back(
                            inView08Update(a.slot, a.key, false, 0, 0, 0, true, dirOf(a.look), true, as, px.data()));
                    }
                    a.held = true, a.shownAs = as;
                    if (needed.insert(id).second) todo.push_back(id);
                    t = {Target::Obj, a.slot};
                }
                if (t) out.push_back({uint8_t(t.kind), t.ref});
            }
            for (const Spot& t : holder->visTurfs)
                if (onMap(t)) out.push_back({Target::Turf, cellOf(t)});
            return out;
        };
        auto holds = [&](const Target& t, uint32_t look) {
            if (!holderOf(look)) return;
            keys[t.id()] = t.key;
            now[t.id()] = items(look);
        };
        auto pictures = [&](uint32_t atom) {
            for (auto [i, end] = on.equal_range(atom); i != end; ++i) i->second->vis = items(i->second->look);
        };
        for (auto& [id, a] : atoms)
            if (a.shown) holds({Target::Obj, a.slot, a.key}, a.look), pictures(id);
        for (Hud& h : screen)
            if (h.shown) holds({Target::Obj, h.slot, h.key}, h.look), pictures(h.atom);
        holds({Target::Mob, kSelf, kSelfKey}, selfLook);
        for (auto& [id, i] : images)
            if (i.over == BS_OVER_SELF || (i.over == BS_OVER_TURF && shows(i.at))) i.vis = items(i.look);
        auto ground = [&](const Spot& s) {
            const uint32_t turf = turfs.get(s.x, s.y, s.z);
            if (!turf || !holderOf(turf)) return;
            const Target cell{Target::Turf, cellOf(s)};
            holds(cell, turf);
            heldBy[cell.ref] = turf;
        };
        if (visLooks) {
            for (int y = win.y0 + 1; y <= win.y0 + win.h; y++)
                for (int x = win.x0 + 1; x <= win.x0 + win.w; x++) ground({x, y, win.z});
            for (const auto& [cell, as] : watched)
                if (const Spot s = spotOf(cell); !inWindow(s)) ground(s);
        }
        while (!todo.empty()) {
            const uint32_t id = todo.back();
            todo.pop_back();
            const Atom& a = atoms.at(id);
            holds({Target::Obj, a.slot, a.key}, a.look), pictures(id);
        }
        std::vector<proto::InViewRec> off;
        for (auto& [id, a] : atoms)
            if (a.held && !needed.count(id)) {
                off.push_back({a.slot, a.key});
                a.held = false, a.left = ++leaves;
                away.emplace_back(id, a.left);
            }
        takeOff(off);
        if (!fresh.empty())
            for (Bytes& c : inView08Chunks(fresh)) send(ft::InView, std::move(c));
        for (Bytes& b : after) send(ft::InView, std::move(b));

        proto::InView08 objs, mobs;
        proto::CellRefresh cellsNow;
        auto tellVis = [&](uint64_t id, const std::vector<Member>& list) {
            const auto kind = uint8_t(id >> 32);
            const auto ref = uint32_t(id);
            if (kind == Target::Turf) {
                restate.insert(ref);
                return;
            }
            proto::InViewVisContents v;
            v.rec = {ref, keys.count(id) ? keys[id] : keyOf(ref)};
            if (kind == Target::Mob) v.rec.key = kSelfKey;
            for (const auto& i : list) v.items.push_back({i.type, i.value});
            (kind == Target::Mob ? mobs : objs).visContents.push_back(std::move(v));
        };
        for (auto& [id, list] : visTold)
            if (!now.count(id) && !list.empty() && (id >> 32 != Target::Obj || bySlot.count(uint32_t(id))))
                tellVis(id, {});
        for (auto& [id, list] : now) {
            auto was = visTold.find(id);
            if (was == visTold.end() ? !list.empty() : was->second != list || visStale.count(id)) tellVis(id, list);
        }
        for (uint32_t cell : unwatched)
            if (!inWindow(spotOf(cell))) restate.insert(cell);
        unwatched.clear();
        for (auto& [cell, told] : watched) {
            const Spot s = spotOf(cell);
            if (inWindow(s)) {
                told = 0;
                continue;
            }
            const uint32_t turf = turfs.get(s.x, s.y, s.z), as = turf ? wire(turf, true) : blank();
            if (std::exchange(told, as) != as) restate.insert(cell);
        }
        for (uint32_t cell : restate) {
            const Spot s = spotOf(cell);
            proto::CellRefreshRec r;
            r.tag = 1;
            r.x = uint16_t(s.x - 1), r.y = uint16_t(s.y - 1), r.z = uint16_t(s.z - 1);
            const auto list = now.find(Target{Target::Turf, cell}.id());
            if (list != now.end())
                for (const auto& i : list->second) r.contents.push_back({i.type, i.value});
            const auto seen = watched.find(cell);
            r.appid = seen != watched.end() && seen->second ? seen->second
                      : r.contents.empty()                  ? kNoLook
                                                            : wire(heldBy.at(cell), true);
            cellsNow.records.push_back(std::move(r));
        }
        std::erase_if(now, [](const auto& i) { return i.second.empty(); });
        visTold = std::move(now);
        visStale.clear();
        objs.flags = 1, objs.hasTail = true;
        if (!objs.visContents.empty()) send(ft::InView, proto::encodeWorld(objs));
        if (!mobs.visContents.empty()) {
            mobs.flags = 1, mobs.hasTail = true;
            send(ft::WorldState, proto::encodeWorld(mobs));
        }
        if (!cellsNow.records.empty()) send(kTurfVis, proto::encodeWorld(cellsNow));
    }

    // Before an obj goes: the client keeps the list of one that is gone, and may hold no more than so many members.
    void emptyVis(uint32_t slot, uint16_t key) {
        const auto told = visTold.find(Target{Target::Obj, slot}.id());
        if (told == visTold.end()) return;
        visTold.erase(told);
        proto::InView08 m;
        m.visContents.push_back({.rec = {slot, key}, .items = {}});
        m.flags = 1, m.hasTail = true;
        send(ft::InView, proto::encodeWorld(m));
    }

    uint16_t keyOf(uint32_t slot) const { return uint16_t(slot % 65000 + 1); }

    void moveImages() {
        for (auto& [id, i] : images) {
            const Target t = target(i.over, i.atom, i.at);
            proto::ImageOp op;
            op.imageId = id;
            if (i.told && i.told != t) {
                op.op = proto::type::ImageDelete;
                send(op.op, proto::encodeImageOp(op));
                i.told = {};
            }
            if (!t) continue;
            const uint32_t as = wire(i.look, true);
            if (i.told && i.shownAs == as && i.vis == i.visTold) continue;
            op.op = i.told ? proto::type::ImageModify : proto::type::ImageCreate;
            op.appid = as;
            op.locKind = t.kind == Target::Turf ? 7 : t.kind == Target::Mob ? 2 : 1;
            (t.kind == Target::Turf ? op.cell : op.locRef) = t.ref;
            for (const Member& m : i.vis) op.visContents.push_back({m.type, m.value});
            send(op.op, proto::encodeImageOp(op));
            i.told = t, i.shownAs = as, i.visTold = i.vis;
        }
    }

    // How a look goes out as a step of an animation: with the offsets in it, and a HUD object's place.
    uint32_t stepLook(const Subject& on, const Target& t, uint32_t look) {
        if (on.over == BS_OVER_ATOM && t.kind == Target::Obj)
            for (const Hud& h : screen)
                if (h.slot == t.ref) return wire(look, true, BS_NO_ICON, 0, h.loc);
        return wire(look, true);
    }

    void pin(const Run& r, int by) {
        for (const Run::Step& st : r.steps)
            for (uint32_t id : {st.from, st.to})
                if (auto it = looks.find(id); it != looks.end())
                    if (it->second.pins += by; !it->second.pins && it->second.dropped) dropLook(id);
    }

    void dropLook(uint32_t id) {
        auto it = looks.find(id);
        if (it == looks.end()) return;
        if (it->second.pins || !it->second.owners.empty()) {
            it->second.dropped = true;
            return;
        }
        if (it->second.holds()) visLooks--;
        if (!it->second.visTurfs.empty()) turfLooks--;
        const Look was = std::move(it->second);
        looks.erase(it);
        for (auto* list : {&was.overlays, &was.underlays})
            for (uint32_t o : *list)
                if (auto part = looks.find(o); part != looks.end() && part->second.owners.erase(id))
                    if (part->second.dropped) dropLook(o);
    }

    // The whole of a run goes out each time it changes or its target appears anew, each time as if from now.
    void moveRuns() {
        constexpr auto kGrace = std::chrono::milliseconds(350);  // as long as a BYOND server leaves one that has ended
        const auto now = Clock::now();
        for (auto it = runs.begin(); it != runs.end();) {
            Run& r = it->second;
            const Target t = target(it->first.over, it->first.id, it->first.at);
            proto::Animate m;
            m.kind = t.kind, m.ref = t.ref, m.ver = t.key, m.chain = 1;
            const bool over = !r.endless && now >= r.ends + kGrace;
            if (t && (over ? r.told == t : r.dirty || r.told != t || looksChanged)) {
                std::vector<uint32_t> as;
                if (!over) {
                    auto until = [&](Clock::time_point at) {  // in tenths of a second
                        return float(std::chrono::duration<double>(at - now).count() * 10);
                    };
                    m.delay = until(r.steps[0].at);
                    for (size_t i = 0; i < r.steps.size(); i++) {
                        const Run::Step& st = r.steps[i];
                        proto::AnimateStep w;
                        w.from = stepLook(it->first, t, st.from), w.to = stepLook(it->first, t, st.to);
                        w.time = float(st.ms / 100), w.loop = st.loop, w.easing = uint8_t(st.easing),
                        w.flags = st.flags;
                        if (i && st.head) w.delay = until(st.at);
                        w.tag = uint16_t(i + 1);
                        as.push_back(w.from), as.push_back(w.to);
                        m.steps.push_back(w);
                    }
                }
                if (over || r.dirty || r.told != t || as != r.as) send(kAnimate, proto::encodeWorld(m));
                r.as = std::move(as);
                r.dirty = false;
            }
            r.told = t;
            if (over)
                pin(r, -1), it = runs.erase(it);
            else
                ++it;
        }
        for (const Flash& f : flashes) {
            const Target t = target(f.on.over, f.on.id, f.on.at);
            auto file = fileAt.find(f.icon);
            if (!t || file == fileAt.end()) continue;
            tellFiles();
            if (t.kind != Target::Turf) {
                proto::Flick m;
                m.loc = {t.kind, t.ref, t.key}, m.hasAppid = true;
                m.appid = t.kind == Target::Mob ? selfAs : wornBy(t.ref);
                send(proto::type::Flick, proto::encodeFlick(m));
            }
            Bytes b{0};
            proto::putStr(b, f.state);
            b.push_back(t.kind == Target::Mob ? 0 : t.kind);
            put32(b, t.ref);
            put32(b, uint32_t(file->second));
            if (t.kind != Target::Turf) put16(b, t.key);
            send(kFlick, std::move(b));
        }
        flashes.clear();
    }

    uint32_t wornBy(uint32_t slot) const {
        for (const Hud& h : screen)
            if (h.slot == slot) return h.shownAs;
        return atoms.at(bySlot.at(slot)).shownAs;
    }

    void animate(const bs_step& s) {
        const Subject on{s.over, s.over == BS_OVER_TURF || s.over == BS_OVER_SELF ? 0 : s.id,
                         s.over == BS_OVER_TURF ? Spot{s.x, s.y, s.z} : Spot{}};
        constexpr uint32_t kEndNow = 1, kParallel = 4, kSent = 7, kHead = 0x40000000, kWide = 0x80;
        constexpr size_t kMost = 100;  // a client refuses 128
        const auto now = Clock::now();
        auto time = [](double ms) {
            return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms));
        };
        Run& r = runs[on];
        const Run before = r;
        const bool running = !r.steps.empty() && (r.endless || now < r.ends);
        if (!running || (s.flags & kEndNow) || r.steps.size() >= kMost) r.steps.clear(), r.endless = false;
        const bool first = r.steps.empty();
        const bool follows = s.chain && !first && !(s.flags & kParallel);
        Run::Step st;
        st.from = s.from, st.to = s.to, st.ms = std::max(0.f, s.ms), st.easing = s.easing;
        st.loop = s.loop ? s.loop : 1, st.flags = uint32_t(s.flags) & kSent;
        st.at = now + time(s.delay_ms);
        if (follows) {
            if (s.delay_ms > 0) r.steps.push_back({.from = s.from, .to = s.from, .ms = s.delay_ms});
        } else {
            st.head = !first;
            if (first)
                st.flags &= ~kParallel;
            else if (!(st.flags & kParallel))
                st.flags |= kHead | kWide;
        }
        r.steps.push_back(st);
        pin(r, 1), pin(before, -1);
        // When it ends: a new head ends what went before it
        r.endless = false, r.ends = now;
        for (size_t i = 0; i < r.steps.size();) {
            const Run::Step& h = r.steps[i];
            if (h.flags & kHead) r.endless = false, r.ends = h.at;
            double ms = 0;
            do ms += r.steps[i++].ms;
            while (i < r.steps.size() && !r.steps[i].head);
            if (h.loop < 0)
                r.endless = true;
            else
                r.ends = std::max(r.ends, h.at + time(std::min(ms * h.loop, 1e9)));
        }
        r.dirty = true;
    }

    void endRun(const Subject& on) {
        if (auto it = runs.find(on); it != runs.end()) it->second.endless = false, it->second.ends = {};
    }
    void stopRun(const Subject& on) {
        if (auto it = runs.find(on); it != runs.end()) pin(it->second, -1), runs.erase(it);
    }

    void moveScreen() {
        if (!into && !screenChanged && !looksChanged) return;
        screenChanged = false;
        std::vector<proto::HudSlot> slots;
        std::vector<InViewObj> fresh;
        std::vector<Bytes> after;
        std::vector<uint32_t> as;
        for (Hud& h : screen) as.push_back(h.look ? wire(h.look, false, BS_NO_ICON, 0, h.loc) : 0);
        // A removal names the place in the client's list at that moment.
        for (size_t i = 0; i < screen.size();) {
            Hud& h = screen[i];
            if (h.look) {
                i++;
                continue;
            }
            if (h.shown) {
                emptyVis(h.slot, h.key);
                slots.push_back({proto::kHudRemove, 0, uint32_t(i), 0, 0, 1});
                after.push_back(inView08Delta(h.slot, h.key));
            }
            bySlot.erase(h.slot);
            screen.erase(screen.begin() + long(i)), as.erase(as.begin() + long(i));
        }
        for (size_t i = 0; i < screen.size(); i++) {
            Hud& h = screen[i];
            if (h.shown && h.shownAs == as[i]) continue;
            slots.push_back({proto::kHudAdd, kTagObj, h.slot, h.key, as[i], 0});
            const auto px = offsetOf(h.look);
            if (h.shown) {
                after.push_back(
                    inView08Update(h.slot, h.key, false, 0, 0, 0, true, dirOf(h.look), true, as[i], px.data()));
            } else {
                InViewObj r;
                r.slot = h.slot, r.ref = h.key, r.appid = as[i], r.dir = dirOf(h.look), r.offView = true;
                r.pixelX = px[0], r.pixelY = px[1], r.pixelW = px[2], r.pixelZ = px[3];
                fresh.push_back(r);
            }
            h.shown = true, h.shownAs = as[i];
        }
        if (!slots.empty()) send(kHud, proto::encodeWorld(proto::HudList{slots}));
        for (Bytes& b : after) send(ft::InView, std::move(b));
        if (!fresh.empty())
            for (Bytes& c : inView08Chunks(fresh)) send(ft::InView, std::move(c));
    }

    // The player's contents. What is on the screen too goes by the same slot.
    void moveCarried(bool again) {
        if (!again && !carriedChanged) return;
        carriedChanged = false;
        auto onScreen = [&](uint32_t atom) {
            const auto h = std::ranges::find_if(screen, [&](const Hud& i) { return i.atom == atom && i.shown; });
            return h == screen.end() ? nullptr : &*h;
        };
        Bytes gone, now;
        uint16_t left = 0, came = 0;
        std::erase_if(carriedTold, [&](auto& told) {
            Carried& c = told.second;
            const Hud* h = onScreen(told.first);
            if (carried.count(told.first) && (h ? h->slot == c.slot : c.own)) return false;
            put32(gone, c.slot), left++;
            if (c.own) bySlot.erase(c.slot);
            return true;
        });
        for (auto [atom, look] : carried) {
            const Hud* h = onScreen(atom);
            const uint32_t as = h ? h->shownAs : wire(look, false);
            auto [it, fresh] = carriedTold.try_emplace(atom);
            Carried& c = it->second;
            if (fresh) {
                c.own = !h, c.slot = h ? h->slot : nextSlot++;
                if (c.own) bySlot[c.slot] = atom;
            } else if (c.as == as) {
                continue;
            }
            c.as = as;
            put32(now, c.slot), put32(now, as), came++;
        }
        if (!left && !came) return;
        Bytes b;
        put16(b, left), b.insert(b.end(), gone.begin(), gone.end());
        put16(b, came), b.insert(b.end(), now.begin(), now.end());
        put32(b, 0);  // no mobs: the client knows them as objs
        send(ft::InvDelta, std::move(b));
    }

    uint8_t dirOf(uint32_t look) const {
        auto it = looks.find(look);
        return it == looks.end() ? 2 : it->second.args.dir;
    }
    std::array<int16_t, 4> offsetOf(uint32_t look) const {
        auto it = looks.find(look);
        return it == looks.end() ? std::array<int16_t, 4>{} : it->second.offset;
    }

    void moveSelf() {
        if (sight != sightTold) send(ft::WorldState, sightBody(env()));
        if (seeInvisible != seeTold) send(ft::WorldState, visionBody(env()));
        sightTold = sight, seeTold = seeInvisible;
        const uint32_t as = wire(selfLook, false);
        const Spot from = eye(), body = self.z ? self : from;
        const Target on = eyeSet && eyeSet->atom ? atomTarget(eyeSet->atom) : Target{};
        const EyeSel sel = eyeOn(on);
        const bool other = sel.named != eyeOnTold.named || sel.type != eyeOnTold.type || sel.value != eyeOnTold.value ||
                           sel.flagLow != eyeOnTold.flagLow;
        const bool dx = from.z && (other || body.x != bodyTold.x || from.x != eyeTold.x);
        const bool dy = from.z && (other || body.y != bodyTold.y || from.y != eyeTold.y);
        const bool here = shows(self);
        std::vector<std::pair<uint32_t, uint16_t>> gone;
        std::vector<EyeMobRec> recs;
        if (selfShown && !here) gone.emplace_back(kSelf, kSelfKey);
        bool dressed = as == selfAs;
        if (here && (!selfShown || self != selfTold)) {
            EyeMobRec& r = recs.emplace_back();
            r.id = kSelf, r.netid = kSelfKey, r.x = self.x, r.y = self.y, r.z = self.z;
            r.dir = dirOf(selfLook), r.appid = as;
            if (!dressed || !selfShown) {
                r.dirAppr = r.pixel = dressed = true;
                std::ranges::copy(offsetOf(selfLook), r.px);
            }
        }
        if (dx || dy || !gone.empty() || !recs.empty())
            send(ft::WorldState, eyeBundleBody(env(), false, dx, dy, body.x, eyeX(), body.y, eyeY(), from.x, from.y,
                                               std::move(gone), std::move(recs), false, sel));
        if (self.z) {
            if (self.x != selfTold.x || self.y != selfTold.y || !selfTold.z)
                send(ft::StatBind, moveAck6A(self.x, self.y, maxX));
            inTold = false;
        } else if (!inTold && on.kind == Target::Obj) {
            send(ft::StatBind, containerBind6A(on.ref, on.key, wornBy(on.ref)));
            inTold = true;
        }
        if (!dressed) {
            const auto px = offsetOf(selfLook);
            // The same record an obj gets, in a world state frame: that is what makes it a mob's.
            send(ft::WorldState,
                 inView08Update(kSelf, kSelfKey, false, 0, 0, 0, true, dirOf(selfLook), true, as, px.data()));
        }
        selfTold = self, selfAs = as, selfShown = here;
        if (from.z) bodyTold = body, eyeTold = from, eyeOnTold = sel;
    }

    // How the client is told what its eye is on
    EyeSel eyeOn(const Target& on) const {
        EyeSel sel;
        if (!eyeSet || !eyeSet->atom) return sel;
        sel.named = true, sel.type = on ? uint8_t(on.kind) : uint8_t(Target::Obj), sel.value = on.ref;
        if (eyeSet->over == BS_OVER_ATOM && on.kind != Target::Mob) sel.flagLow = 4;
        return sel;
    }

    // The client puts a row at its place, over one of the same name that is there, and then does the clears. So when the
    // names differ, the rows from the first difference on are cleared before the new ones are added at the end.
    void moveStat() {
        statChanged = false;
        proto::StatPanel m;
        m.token = statToken;
        const int client = statTold.selected - int(statTold.tabs.size());
        const int selected = stat.selected >= 0 ? stat.selected : int(stat.tabs.size()) + std::max(client, 0);
        if (stat.tabs != statTold.tabs || selected != statTold.selected) {
            m.flags = kStatTabs | kStatSelected;
            m.hasTabs = m.hasSelected = true;
            m.tabs = stat.tabs, m.selected = uint16_t(selected);
            statTold = {stat.tabs, selected, {}};
        }
        std::vector<StatRow>& was = statTold.rows;
        size_t same = 0;
        while (same < was.size() && same < stat.rows.size() && was[same].name == stat.rows[same].name) same++;
        if (same < was.size()) {
            proto::StatPanel cut;
            cut.token = statToken;
            for (size_t i = was.size(); i-- > same;) cut.clears.push_back(uint16_t(i));
            send(ft::StatBind, proto::encodeWorld(cut));
        }
        statWorn.clear();
        std::unordered_map<uint32_t, uint32_t> slots;
        for (size_t i = 0; i < stat.rows.size(); i++) {
            const StatRow& r = stat.rows[i];
            proto::StatValue v;
            if (r.ref) {
                auto old = statSlots.find(r.ref);
                const uint32_t slot =
                    slots.emplace(r.ref, old == statSlots.end() ? nextSlot++ : old->second).first->second;
                ApprArgs a;
                a.marker = kMarkerObj, a.flags = kFlagsObj, a.name = r.value, a.textSet = a.name.empty();
                a.w = a.h = uint16_t(iconSize);
                const uint32_t look = define(a);
                tell(look);
                statWorn.insert(look);
                v.raw.push_back(kTagObj);
                put32(v.raw, slot);
                put16(v.raw, uint16_t(slot % 65000 + 1));
                put32(v.raw, look);
            } else {
                v.kind = kStatText, v.text = r.value;
            }
            if (i >= same || r != was[i]) m.rows.push_back({r.name, std::move(v), uint16_t(i)});
        }
        statSlots = std::move(slots);
        was = stat.rows;
        if (m.flags || !m.rows.empty()) send(ft::StatBind, proto::encodeWorld(m));
    }

    void pickStat(const proto::StatTabSelect& p) {
        statToken = p.token;
        statTold.selected = p.index, statTold.rows.clear();  // the client drops its rows
        stat.selected = p.index < statTold.tabs.size() ? p.index : -1;
        stat.rows.clear();
        statChanged = true;
        push({.kind = BS_STAT}, stat.selected < 0 ? "" : statTold.tabs[p.index]);
    }

    // ---- the login ----

    void letIn() {
        burst.clear();
        into = &burst;
        sent.clear(), cells.clear(), win = {}, filesTold = 0, listed = false;
        for (auto& [id, a] : atoms) a.shown = false;
        for (auto& [id, a] : atoms) a.held = a.known = false, a.left = 0;
        away.clear(), gone.clear();
        for (Hud& h : screen) h.shown = false;
        for (auto& [atom, c] : carriedTold)
            if (c.own) bySlot.erase(c.slot);
        carriedTold.clear(), carriedChanged = true;
        for (auto& [id, i] : images) i.told = {}, i.vis.clear();
        for (auto& [on, r] : runs) r.told = {};
        flashes.clear(), visTold.clear(), visStale.clear(), visChanged = true;
        watched.clear(), unwatched.clear();
        verbsWanted.clear(), verbsTold.clear(), choices.clear(), offered.clear();
        statTold = {}, statToken = 0, statChanged = true, statSlots.clear(), statWorn.clear();
        send(ft::ClientCommands,
             clientCommandsBody(net::kServerMajor, net::kServerBuild, int(files.size()), kMouse, kMouseMore));
        send(ft::SkinRes, Bytes{0xff, 0xff, 0xff, 0xff, 0, 0, 0});
        tellFiles();
        send(ft::BlankCd, {});
        send(ft::Metric, metricBody());
        Bytes size;
        put16(size, uint16_t(iconSize));
        put16(size, uint16_t(iconSize));
        put16(size, 0);
        send(ft::IconSize, size);
        send(ft::Bounds, boundsBody(uint16_t(maxX), uint16_t(maxY), viewW, viewH, false, false));
        send(ft::Blank8d, {});
        send(ft::SkinText, dmf.empty() ? Bytes{0, 0, 0, 0} : proto::encodeSkinText({dmf, "", true, 0, true}));
        uint32_t nonce = 0;
        net::platform::randomBytes(reinterpret_cast<uint8_t*>(&nonce), sizeof nonce);
        send(ft::WorldInfo, worldInfoBody(name, net::kServerMajor, "", nonce));
        Bytes b;
        put32(b, kSelf);
        send(ft::Signal71, b);
        selfAs = wire(selfLook, false);
        put32(b, selfAs);
        b.push_back(0);
        send(ft::Ack09, b);
        bindClient();
        send(ft::Bounds, boundsBody(uint16_t(maxX), uint16_t(maxY), viewW, viewH, true, false));
        // One area, lit: OpenDream has no darkness of its own.
        ApprArgs area;
        area.appid = kAreaAppid, area.marker = kMarkerArea, area.flags = kFlagsArea, area.name = "area";
        area.w = area.h = 32, area.layer = 1, area.attrs.luminosity = 1;
        area.appid = 0;
        defs[kAreaAppid] = {&appids.emplace(atomAppearance(area), kAreaAppid).first->first, {}};
        tell(kAreaAppid);
        slide();
        moveAtoms(true);
        moveScreen();
        // The rest waits until the player is in: see bs_flush
        // A body that is out of sight starts out where the eye is, and moveSelf puts that right.
        const Spot at = inWindow(self) ? self : eye();
        ActAtom me;
        me.appid = selfAs, me.netid = kSelfKey, me.id = kSelf, me.x = at.x, me.y = at.y, me.z = at.z;
        me.dir = dirOf(selfLook);
        const auto px = offsetOf(selfLook);
        me.pixelX = px[0], me.pixelY = px[1], me.pixelW = px[2], me.pixelZ = px[3];
        send(ft::WorldState, activationBody(env(), eyeX(), eyeY(), {me}));
        send(ft::StatBind, mobBindingBody(maxX, maxY, selfAs, int(kSelf), kSelfKey, at.x, at.y, at.z, turfUnder(at)));
        boundsTold = {maxX, maxY, viewW, viewH};
        selfTold = bodyTold = eyeTold = at, eyeOnTold = {}, selfShown = true, inTold = false;
        sightTold = sight, seeTold = seeInvisible;
        moveSelf();
        into = nullptr;
        burstAt = 0;
        looksChanged = turfsChanged = false;
        pour(ft::BlankCd, false);
        phase = Phase::Prod;
        due = Clock::now() + std::chrono::milliseconds(150);
    }

    std::tuple<int, int, int, int> boundsTold;
    void moveBounds() {
        const std::tuple now{maxX, maxY, viewW, viewH};
        if (now == boundsTold) return;
        if (std::get<0>(boundsTold) != maxX || std::get<1>(boundsTold) != maxY)
            watched.clear(), unwatched.clear();  // the cells have other numbers now
        boundsTold = now;
        send(ft::Bounds, boundsBody(uint16_t(maxX), uint16_t(maxY), viewW, viewH, true, false));
        win = {};
    }

    uint32_t turfUnder(const Spot& at) const {
        if (!inWindow(at)) return 0;
        return cells[size_t(at.y - 1 - win.y0) * size_t(win.w) + size_t(at.x - 1 - win.x0)];
    }

    // Sends the burst up to the first frame of this type, and that one too with `through`.
    void pour(uint16_t until, bool through) {
        while (burstAt < burst.size()) {
            const bool last = until && burst[burstAt].type == until;
            if (last && !through) return;
            net->send(player, burst[burstAt].type, burst[burstAt].body);
            burstAt++;
            if (last) return;
        }
    }

    void step() {
        while (player && net->queuedBytes(player) < (512u << 10)) {
            if (outgoing.empty()) {
                if (asked.empty()) break;
                const File f = asked.front().first;
                Bytes data = read(f);
                if (f.kind) data = net::encodeResource(data, f.id);
                if (data.size() || !f.size)
                    for (Bytes& part : proto::resourceDataBodies(f.id, asked.front().second, data))
                        outgoing.push_back(std::move(part));
                asked.pop_front();
                continue;
            }
            net->send(player, proto::type::ResourceData, outgoing.front());
            outgoing.pop_front();
        }
        const auto now = Clock::now();
        if (phase == Phase::Prod && (prodded || now >= due)) {
            if (prodded) burstAt++;  // the blank 0xcd asks for the prod that has already come
            pour(ft::Bind38, true);
            phase = Phase::Drain;
            due = now + std::chrono::milliseconds(50);
        } else if (phase == Phase::Drain && now >= due) {
            pour(0, true);
            burst.clear();
            phase = Phase::Live;
            tellFiles();
            for (Frame& f : early) send(f.type, std::move(f.body));
            early.clear();
        }
    }

    // ---- receiving ----

    void push(bs_event e, std::string t = {}, std::vector<std::pair<bs_arg, std::string>> args = {}) {
        Queued q;
        q.e = e, q.text = std::move(t);
        for (auto& [a, s] : args) q.args.push_back(a), q.strings.push_back(std::move(s));
        events.push_back(std::move(q));
    }
    void answer(uint32_t id, bs_arg a, std::string s = {}) {
        bs_event e{};
        e.kind = BS_ANSWER, e.id = id;
        push(e, {}, {{a, std::move(s)}});
    }

    void onEvent(net::Event& e) {
        using K = net::Event::Kind;
        if (e.kind == K::Connected) {
            if (player) {
                net->close(e.id);
                return;
            }
            player = e.id, phase = Phase::Waiting;
            prodded = declared = false;
            push({.kind = BS_JOINED}, e.ckey);
        } else if (e.id != player) {
            return;
        } else if (e.kind == K::Disconnected) {
            player = 0, phase = Phase::None;
            outgoing.clear(), asked.clear(), early.clear(), lists.clear();
            dropGift();
            while (!runs.empty()) stopRun(runs.begin()->first);
            push({.kind = BS_LEFT}, e.reason);
        } else if (e.kind == K::Frame) {
            onFrame(e);
        }
    }

    void onFrame(net::Event& e) {
        if (e.type == kProd) {
            prodded = true;
            return;
        }
        if (e.type == kGift) {
            gifted(e.body);
            return;
        }
        if (e.type == kDeclareRsc) {
            offer(e.body);
            return;
        }
        if (e.type == kTopic) {
            std::string t(e.body.begin(), e.body.end());
            if (t.starts_with("byond://")) t.erase(0, 8);
            if (t.starts_with("?")) t.erase(0, 1);
            while (!t.empty() && !t.back()) t.pop_back();
            push({.kind = BS_TOPIC}, t);
            return;
        }
        if (e.type == kMeasure) {
            if (e.body.size() == 8) {
                const auto size = rd32(e.body, 0);
                push({.kind = BS_MEASURED,
                      .x = int32_t(size & 0xffff),
                      .y = int32_t(size >> 16),
                      .id = rd32(e.body, 4)});
            }
            return;
        }
        if (e.type == kChoices) {
            if (lists.empty()) return;
            offerNames(lists.back().choices);
            return;
        }
        if (e.type == kPick) {
            pick(e.body);
            return;
        }
        if (e.type == kChoiceList || e.type == kPicked) {
            verbList(e.body, e.type == kPicked);
            return;
        }
        proto::Msg m;
        std::string err;
        if (!proto::decode(proto::Dir::ClientToServer, e.type, e.body, m, err)) return;
        if (auto* mv = std::get_if<proto::Move>(&m)) {
            push({.kind = BS_MOVE, .dir = mv->dir});
        } else if (auto* c = std::get_if<proto::Click>(&m)) {
            click(*c);
        } else if (auto* x = std::get_if<proto::MouseExt>(&m)) {
            mouse(*x);
        } else if (auto* h = std::get_if<proto::MouseHover>(&m)) {
            bs_event at{.kind = BS_HOVER, .over = BS_OVER_NOTHING};
            under(h->over, at);
            push(at, h->values.empty() ? "" : h->values.back().str);
        } else if (auto* v = std::get_if<proto::VerbInvoke>(&m)) {
            verb(*v);
        } else if (auto* w = std::get_if<proto::WingetReply>(&m)) {
            answer(w->reqId, {.kind = BS_ARG_TEXT}, w->value);
        } else if (auto* l = std::get_if<proto::AlertReply>(&m)) {
            answer(l->id, {.kind = BS_ARG_TEXT}, l->answer);
        } else if (auto* i = std::get_if<proto::InputReply>(&m)) {
            typed(*i);
        } else if (auto* r = std::get_if<proto::ResourceRequest>(&m)) {
            if (auto it = fileAt.find(r->resId); it != fileAt.end())
                asked.emplace_back(files[it->second], r->nextPacket);
            else if (auto k = kept.find(r->resId); k != kept.end())
                asked.emplace_back(k->second, r->nextPacket);
        } else if (auto* t = std::get_if<proto::StatTabSelect>(&m)) {
            pickStat(*t);
        } else if (auto* p = std::get_if<proto::AtomResync>(&m)) {
            resync(p->type, p->ids);
        } else if (auto* a = std::get_if<proto::SessionAck>(&m)) {
            if (a->type == 0x000b) {
                Bytes tail;
                put32(tail, selfAs);
                tail.push_back(0);
                send(ft::Ack09, proto::encodeAck09(a->counter, tail));
            } else if (a->type == 0x0019) {
                send(0x0018, {});
            }
        }
    }

    std::filesystem::path pathOf(uint32_t id) const {
        char n[16];
        std::snprintf(n, sizeof n, "%08x", id);
        return store / n;
    }

    void put(const File& f, const uint8_t* data) const {
        std::error_code ec;
        if (std::filesystem::file_size(pathOf(f.id), ec) == f.size && !ec && (!f.size || !read(f).empty())) return;
        std::ofstream(pathOf(f.id), std::ios::binary)
            .write(reinterpret_cast<const char*>(data), std::streamsize(f.size));
    }

    // Empty when what is there is not what was put there.
    Bytes read(const File& f) const {
        std::ifstream in(pathOf(f.id), std::ios::binary);
        Bytes b{std::istreambuf_iterator<char>(in), {}};
        return b.size() == f.size && net::resId(b.data(), b.size()) == f.id ? b : Bytes{};
    }

    // ---- files from the player ----

    std::filesystem::path giftPath() const { return store / "coming"; }
    void dropGift() {
        if (!gift) return;
        gift.reset();
        std::error_code ec;
        std::filesystem::remove(giftPath(), ec);
    }
    void giftDone(uint32_t place) {
        dropGift();
        Bytes b;
        put32(b, place);
        send(kGiftDone, std::move(b));
    }
    void askGift() {
        Bytes b;
        put32(b, gift->id);
        put32(b, 0xffffffff);
        b.push_back(0);
        put32(b, gift->packet);
        send(kGift, std::move(b));
    }

    // An offer: [id][ffffffff][0 u32][packets + 1 u32][01][size u32][kind u8][name\0]... or a part of the file:
    // [id][ffffffff][packet u32][packets + 1 u32][offset u32][bytes]. It goes to disk as it comes.
    void gifted(const Bytes& b) {
        if (b.size() < 20) return;
        const uint32_t id = rd32(b, 0), packet = rd32(b, 8);
        if (!packet) {
            const uint32_t size = rd32(b, 17);
            const auto end = b.size() > 22 ? std::find(b.begin() + 22, b.end(), 0) : b.end();
            dropGift();
            if (auto it = fileAt.find(id); it != fileAt.end()) {
                tellFiles();
                return giftDone(uint32_t(it->second));
            }
            if (size > largestGift || end == b.end()) {
                Bytes no;
                put32(no, id);
                put32(no, 0xffffffff);
                no.push_back(2);
                send(kGift, std::move(no));
                return giftDone(kNoPlace);
            }
            gift.emplace();
            gift->id = id, gift->size = size, gift->kind = b[21], gift->name.assign(b.begin() + 22, end);
            gift->out.open(giftPath(), std::ios::binary | std::ios::trunc);
            gift->packet = 1;
            if (!size) return giftWhole();
            askGift();
        } else if (gift && gift->id == id && gift->packet == packet) {
            const size_t n = b.size() - 20;
            if (rd32(b, 16) != gift->got || n > gift->size - gift->got || !n) return giftDone(kNoPlace);
            gift->out.write(reinterpret_cast<const char*>(b.data() + 20), std::streamsize(n));
            gift->got += n, gift->packet++;
            if (gift->got == gift->size) return giftWhole();
            askGift();
        }
    }
    void giftWhole() {
        gift->out.close();
        const File f = *gift;
        std::error_code ec;
        std::filesystem::rename(giftPath(), pathOf(f.id), ec);
        const Bytes data = read(f);
        if (ec || data.size() != f.size || net::resId(data.data(), data.size()) != f.id) {
            std::filesystem::remove(pathOf(f.id), ec);
            return giftDone(kNoPlace);
        }
        fileAt.emplace(f.id, files.size());
        files.push_back(f);
        tellFiles();
        giftDone(uint32_t(files.size() - 1));
    }

    // The client says which of the files it was told of it lacks, by their place in the list.
    void offer(const Bytes& body) {
        if (body.empty() || body.size() % 4) return;
        std::vector<uint32_t> want;
        if (!declared && body.size() == 4 && rd32(body, 0) == 0)
            for (uint32_t i = 0; i < files.size(); i++) want.push_back(i);
        else
            for (size_t p = 0; p < body.size(); p += 4) want.push_back(rd32(body, p));
        declared = true;
        for (uint32_t i : want)
            if (i < files.size())
                send(proto::type::ResourceData,
                     proto::resourceOfferBody(files[i].id, files[i].kind, files[i].name, files[i].size));
    }

    void resync(uint16_t type, const std::vector<uint32_t>& ids) {
        if (type == kFreed) {
            for (uint32_t id : ids) sent.erase(id);
            // One still worn goes out again at once: the client frees while our frames are on their way to it.
            std::set<uint32_t> worn(cells.begin(), cells.end());
            for (const auto& [cell, as] : watched) worn.insert(as);
            worn.insert(selfAs), worn.insert(kAreaAppid);
            worn.insert(statWorn.begin(), statWorn.end());
            for (const auto& [id, a] : atoms)
                if (a.shown || a.held) worn.insert(a.shownAs);
            for (const Hud& h : screen)
                if (h.shown) worn.insert(h.shownAs);
            for (const auto& [atom, c] : carriedTold) worn.insert(c.as);
            for (const auto& [id, i] : images)
                if (i.told) worn.insert(i.shownAs);
            for (const auto& [on, r] : runs)
                if (r.told) worn.insert(r.as.begin(), r.as.end());
            std::set<uint32_t> needed;
            auto need = [&](auto& self, uint32_t id) -> void {
                auto d = defs.find(id);
                if (d == defs.end() || !needed.insert(id).second) return;
                for (uint32_t part : d->second.parts) self(self, part);
            };
            for (uint32_t id : worn) need(need, id);
            for (uint32_t id : ids)
                if (needed.count(id))
                    tell(id);
                else if (auto d = defs.find(id); d != defs.end())
                    appids.erase(appids.find(*d->second.body)), defs.erase(d);
        } else if (type == kLookPoll) {
            for (uint32_t id : ids) {
                sent.erase(id);
                if (defs.count(id)) tell(id);
            }
        } else if (type == kObjPoll) {
            for (uint32_t slot : ids) {
                if (bySlot.count(slot) || statRef(slot)) continue;
                Bytes b;
                put32(b, slot);
                send(kObjGone, b);
            }
        } else {
            for (uint32_t id : ids) {
                Bytes b;
                put32(b, id);
                if (id == kSelf) {
                    put32(b, selfAs);
                    b.push_back(0);
                    send(ft::Ack09, b);
                } else {
                    send(ft::IdGone, b);
                }
            }
        }
    }

    // What the mouse is on; false for nothing we told the client of.
    template <class T>
    bool under(const proto::MouseRef& r, T& out) const {
        if (r.kind != kRefTurf) return named(r.kind, r.ref, out);
        out.over = BS_OVER_TURF, out.x = r.x + 1, out.y = r.y + 1;
        return true;
    }

    void click(const proto::Click& c) {
        if (c.sub != kSubClick && c.sub != kSubDoubleClick && c.sub != kSubDown) return;
        bs_event e{.kind = c.sub == kSubDown ? BS_PRESS : BS_CLICK};
        if (!under(c.over, e)) {
            e.over = BS_OVER_STAT, e.id = c.over.kind == kRefObj ? statRef(c.over.ref) : 0;
            if (!e.id || e.kind == BS_PRESS) return;
        }
        push(e, c.params);
    }

    void mouse(const proto::MouseExt& m) {
        const auto& v = m.values;
        if (v.size() == 6 && m.event == kWheel) {  // the thing, right, up, its place, the map, params
            bs_event e{.kind = BS_WHEEL, .over = BS_OVER_NOTHING};
            under(v[0].atom, e);
            push(e, v[5].str,
                 {{{.kind = BS_ARG_NUM, .num = v[1].num}, {}}, {{.kind = BS_ARG_NUM, .num = v[2].num}, {}}});
        } else if (v.size() == 7 && (m.event == kDragged || m.event == kDropped)) {
            bs_event e{.kind =
                           m.event == kDropped ? BS_DROP : BS_DRAG};  // what, over what, their places and maps, params
            if (!under(v[0].atom, e)) return;
            bs_arg over{};
            if (under(v[1].atom, over)) over.kind = BS_ARG_REF;
            push(e, v[6].str, {{over, v[5].str}});
        }
    }

    uint32_t statRef(uint32_t slot) const {
        for (auto [ref, at] : statSlots)
            if (at == slot) return ref;
        return 0;
    }

    // What a verb's src or argument names; false for nothing we told the client of.
    template <class T>
    bool named(uint8_t kind, uint32_t ref, T& out) const {
        if (kind == proto::kVerbSrcClient) {
            out.over = BS_OVER_CLIENT;
        } else if (kind == kRefMob) {
            out.over = BS_OVER_SELF;
        } else if (kind == kRefObj) {
            auto it = bySlot.find(ref);
            if (it == bySlot.end()) return false;
            out.over = BS_OVER_ATOM, out.atom = it->second;
        } else if (kind == kRefTurf || kind == kRefTurfId) {
            const uint32_t cell = ref % uint32_t(maxX * maxY);
            out.over = BS_OVER_TURF, out.x = int(cell % uint32_t(maxX)) + 1, out.y = int(cell / uint32_t(maxX)) + 1;
        } else {
            return false;
        }
        return true;
    }

    bool given(uint8_t kind, uint32_t place, bs_arg& out, std::string& name) const {
        if (kind != kRefFile || place >= files.size()) return false;
        out.file = files[place].id, out.size = uint32_t(files[place].size), name = files[place].name;
        return true;
    }

    void verb(const proto::VerbInvoke& v) {
        bs_event e{.kind = BS_VERB, .id = v.verbId};
        if (!named(v.srcKind, v.srcRef, e)) return;
        push(e, {}, arguments(v.args));
    }

    std::vector<std::pair<bs_arg, std::string>> arguments(const std::vector<proto::VerbArg>& from) const {
        std::vector<std::pair<bs_arg, std::string>> args;
        for (const proto::VerbArg& a : from) {
            bs_arg o{};
            std::string s;
            if (a.tag == 1)
                o.kind = BS_ARG_NUM, o.num = a.num;
            else if (a.tag)
                o.kind = BS_ARG_TEXT, s = a.tag == 4 ? a.str : dmUnescapeClientText(a.str);
            else if (given(a.kind, a.ref, o, s))
                o.kind = BS_ARG_FILE;
            else if (a.kind == kPickedText && a.ref < choices.size())
                o.kind = BS_ARG_CHOICE, s = choices[a.ref].first, o.file = choices[a.ref].second;
            else if (named(a.kind, a.ref, o))
                o.kind = BS_ARG_REF;
            args.emplace_back(o, std::move(s));
        }
        return args;
    }

    // An argument with BS_ARG_LISTED: [verb's low byte][0][types, and its high byte][src kind][src][count][arguments
    // before it][text]. Asks for the names to pick from, or with `picked` for the value of the one in the text.
    void verbList(const Bytes& b, bool picked) {
        if (b.size() < 13) return;
        const uint32_t id = b[0] | uint32_t(b[5]) << 8;
        size_t p = 12;
        std::vector<proto::VerbArg> before(b[11]);
        auto text = [&] {
            std::string s;
            while (p < b.size() && b[p]) s += char(b[p++]);
            p++;
            return s;
        };
        for (proto::VerbArg& a : before) {
            if (p + 5 > b.size()) return;
            a.tag = b[p++];
            if (a.tag == 2 || a.tag == 4) {
                a.str = text();
            } else if (a.tag == 1) {
                const uint32_t bits = rd32(b, p);
                std::memcpy(&a.num, &bits, 4), p += 4;
            } else {
                a.kind = b[p], a.ref = p + 5 <= b.size() ? rd32(b, p + 1) : kNullRef, p += 5;
            }
        }
        std::string name = text();
        if (!picked) {
            bs_event e{.kind = BS_CHOICES, .dir = ++question, .id = id};
            offered.clear();
            if (!named(b[6], rd32(b, 7), e)) return bs_choices(this, question, nullptr, 0);
            push(e, {}, arguments(before));
            return;
        }
        Bytes out{kPickedText};
        // From a verb menu it is the thing itself, `name.0x<DM's ref>`
        const size_t hex = name.rfind(".0x");
        const uint32_t ref = hex == name.npos ? 0 : uint32_t(std::strtoul(name.c_str() + hex + 3, nullptr, 16));
        if (ref >> 24 == kTagObj || ref >> 24 == kTagObj + 1) {
            out[0] = ref >> 24 == kTagObj ? kRefObj : kRefMob;
            put32(out, ref & 0xffffff);
        } else {
            name = dmUnescapeClientText(name);
            uint32_t from = 0;
            for (const std::string& o : offered) {
                std::string dashed = o;
                std::ranges::replace(dashed, ' ', '-');
                if (dashed != name) continue;
                name = o, from = uint32_t(question);
                break;
            }
            put32(out, uint32_t(choices.size()));
            choices.emplace_back(name, from);
        }
        put32(out, 0);
        ui(kPicked, out);
    }
    int32_t question = 0;                                   // the last
    std::vector<std::string> offered;                       // its names
    std::vector<std::pair<std::string, uint32_t>> choices;  // names picked, and from which question's

    void offerNames(std::vector<std::string> names) {
        for (std::string& c : names)
            if (!c.empty() && std::strchr("\\'\"", c[0])) c.insert(0, "\\");
        ui(kChoiceList, proto::encodeVerbExpansionReply({std::move(names)}));
    }

    // The player picked from a list: [name, escaped, spaces as '-'][0][question u32]. We answer with its place there.
    void pick(const Bytes& b) {
        const size_t n = size_t(std::find(b.begin(), b.end(), 0) - b.begin());
        if (n + 5 > b.size()) return;
        std::string name(b.begin(), b.begin() + long(n));
        if (name.ends_with(' ')) name.pop_back();
        name = dmUnescapeClientText(name);
        Bytes out{0};
        uint32_t value = kNullRef;
        for (Question& q : lists) {
            if (q.id != rd32(b, n + 1)) continue;
            q.picked = -1;
            for (size_t i = 0; i < q.choices.size() && q.picked < 0 && !name.empty(); i++) {
                std::string c = q.choices[i];
                std::ranges::replace(c, ' ', '-');
                if (c == name) q.picked = int(i), value = uint32_t(i), out[0] = kPickedText;
            }
        }
        put32(out, value);
        put32(out, 0);
        ui(kPicked, out);
    }

    void typed(const proto::InputReply& r) {
        auto q = std::ranges::find(lists, r.id, &Question::id);
        if (r.kind == 1) {
            answer(r.id, {.kind = BS_ARG_NUM, .num = r.num});
        } else if (r.kind) {
            answer(r.id, {.kind = BS_ARG_TEXT}, r.kind == 4 ? r.text : dmUnescapeClientText(r.text));
        } else if (q != lists.end() && q->picked >= 0 && !(r.refKind == 0 && r.ref == kNullRef)) {
            answer(r.id, {.kind = BS_ARG_NUM, .num = float(q->picked)});
        } else {
            bs_arg a{};
            std::string name;
            if (given(r.refKind, r.ref, a, name)) a.kind = BS_ARG_FILE;
            answer(r.id, a, name);
        }
        if (q != lists.end()) lists.erase(q);
    }
};

int32_t bs_abi_version(void) { return BS_ABI_VERSION; }

bs_server* bs_open(uint16_t port, const char* store, char* err, int32_t cap) {
    auto s = std::make_unique<bs_server>();
    s->store = store;
    std::error_code ec;
    std::filesystem::create_directories(s->store, ec);
    net::ServerConfig c;
    c.bindAddr = "127.0.0.1";
    c.port = port;
    c.maxConns = 4, c.maxFrame = proto::kMaxResourcePacketData + proto::kResourceDataHeaderLen + 1;
    s->net = std::make_unique<net::Server>(std::move(c));
    std::string why;
    if (!s->net->listen(why)) {
        if (err && cap > 0) std::snprintf(err, size_t(cap), "%s", why.c_str());
        return nullptr;
    }
    s->net->start();
    return s.release();
}

void bs_close(bs_server* s) {
    if (s) s->net->stop();
    delete s;
}

uint16_t bs_port(bs_server* s) { return s->net->port(); }

int32_t bs_poll(bs_server* s, bs_event* out) {
    if (s->events.empty()) {
        s->inbox.clear();
        s->net->poll(s->inbox);
        for (net::Event& e : s->inbox) s->onEvent(e);
        s->step();
    }
    if (s->events.empty()) return 0;
    Queued& q = s->handed = std::move(s->events.front());
    s->events.pop_front();
    for (size_t i = 0; i < q.args.size(); i++) q.args[i].text = q.strings[i].c_str();
    *out = q.e;
    out->text = q.text.c_str(), out->args = q.args.data(), out->arg_count = int32_t(q.args.size());
    return 1;
}

void bs_kick(bs_server* s) {
    if (s->player) s->net->close(s->player);
}

void bs_set_world(bs_server* s, const bs_world* w) {
    s->maxX = std::max(1, w->max_x), s->maxY = std::max(1, w->max_y);
    s->viewW = std::max(1, w->view_w), s->viewH = std::max(1, w->view_h);
    s->iconSize = std::max(1, w->icon_size);
    // A world may set its rate after the player is in: the client draws at the rate it was told last.
    if (const int ms = std::max(1, int(w->tick_ms + 0.5f)); std::exchange(s->tickMs, ms) != ms)
        s->ui(ft::Metric, s->metricBody());
    s->name = str(w->name), s->dmf = str(w->dmf);
}

uint32_t bs_resource(bs_server* s, const char* name, const uint8_t* data, int32_t length) {
    const size_t n = size_t(std::max(length, 0));
    const uint32_t id = net::resId(data, n);
    if (!s->fileAt.emplace(id, s->files.size()).second) return id;
    s->files.push_back({id, kindOf(data, n), str(name), n});
    s->put(s->files.back(), data);
    return id;
}

void bs_save(bs_server* s, const char* name, const uint8_t* data, int32_t length) {
    const size_t n = size_t(std::max(length, 0));
    const File f{net::resId(data, n), 0, str(name), n};
    if (!s->fileAt.count(f.id)) s->put(s->kept[f.id] = f, data);
    proto::ResourceOffer o;
    o.resId = f.id, o.packetTotal = proto::resourcePacketTotal(n), o.size = uint32_t(n);
    if (const auto it = s->fileAt.find(f.id); it != s->fileAt.end())
        if (const uint8_t kind = s->files[it->second].kind) o.kindByte = kind | 0x80;
    o.name = f.name, o.params = "##action=ftp";
    s->ui(proto::type::ResourceData, proto::encodeResourceOffer(o));
}

void bs_take_files(bs_server* s, uint32_t largest) { s->largestGift = largest; }

const uint8_t* bs_file(bs_server* s, uint32_t id, uint32_t* length) {
    *length = 0;
    const auto it = s->fileAt.find(id);
    if (it == s->fileAt.end()) return nullptr;
    s->lent = s->read(s->files[it->second]);
    *length = uint32_t(s->lent.size());
    return s->lent.data();
}

void bs_set_look(bs_server* s, uint32_t id, const bs_look* l) {
    Look& k = s->looks[id];
    s->forget(id);
    for (auto* list : {&k.overlays, &k.underlays})
        for (uint32_t o : *list)
            if (auto it = s->looks.find(o); it != s->looks.end()) it->second.owners.erase(id);
    ApprArgs a;
    a.marker = kMarkerObj, a.flags = kFlagsObj;
    a.name = str(l->name), a.iconState = str(l->icon_state);
    a.textSet = a.name.empty();
    a.w = a.h = uint16_t(s->iconSize);
    a.dir = uint8_t(l->dir ? l->dir : 2);
    a.layer = l->layer;
    if (l->opaque) a.flags |= kFlagOpaque;
    if (const std::string m = str(l->maptext); !m.empty()) {
        a.textSet = true, a.maptext = m;
        if (!a.name.empty()) a.text = a.name.substr(0, 1);
        if (l->maptext_w > 0) a.w = uint16_t(l->maptext_w);
        if (l->maptext_h > 0) a.h = uint16_t(l->maptext_h);
        a.maptextX = int16_t(l->maptext_x), a.maptextY = int16_t(l->maptext_y);
    }
    if (!l->inherits_dir) a.extraFlags |= kApprDirValid | kApprDirFixed;
    if (l->override) a.extraFlags |= kApprOverride;
    a.extraFlags |= k.hover;
    ApprAttrs& t = a.attrs;
    char color[8];
    std::snprintf(color, sizeof color, "#%02x%02x%02x", l->rgba & 0xff, l->rgba >> 8 & 0xff, l->rgba >> 16 & 0xff);
    if ((l->rgba & 0xffffff) != 0xffffff) t.color = color;
    t.alpha = uint8_t(l->rgba >> 24), t.alphaSet = true;
    t.invisibility = uint8_t(std::max(0, l->invisibility));
    t.glideSize = l->glide_size;
    t.blendMode = uint8_t(l->blend), t.plane = int16_t(l->plane);
    t.appearanceFlags = l->flags;
    t.mouseOpacityBits = uint32_t(l->mouse_opacity - 1) & 3;
    t.visFlags = uint16_t(l->vis_flags);
    t.renderSource = str(l->render_source), t.renderTarget = str(l->render_target);
    static const float kIdentity[6] = {1, 0, 0, 0, 1, 0};
    t.hasTransform = std::memcmp(l->transform, kIdentity, sizeof kIdentity) != 0;
    std::copy_n(l->transform, 6, t.transform);
    t.hasColorMatrix = l->has_color_matrix != 0;
    std::copy_n(l->color_matrix, 20, t.colorMatrix);
    std::map<int, uint8_t> ofType;
    for (int32_t i = 0; i < std::min(l->filter_count, 255); i++) {
        const auto file = s->fileAt.find(l->filters[i].icon);
        ApprFilter f = wireFilter(l->filters[i], file == s->fileAt.end() ? kNoLook : uint32_t(file->second));
        f.flags = ++ofType[f.type];  // it numbers those of one type
        if (f.type) t.filters.push_back(std::move(f));
    }
    k.verbs.assign(l->verbs, l->verbs + l->verb_count);
    const bool held = k.holds(), turfs = !k.visTurfs.empty();
    k.vis.assign(l->vis, l->vis + l->vis_count);
    k.visTurfs.clear();
    for (int32_t i = 0; i < l->vis_turf_count; i++)
        k.visTurfs.push_back({l->vis_turfs[i * 3], l->vis_turfs[i * 3 + 1], l->vis_turfs[i * 3 + 2]});
    s->visLooks += size_t(k.holds()) - size_t(held);
    if (turfs == k.visTurfs.empty()) {
        s->turfLooks += turfs ? size_t(-1) : 1;
        for (const auto& [atom, a] : s->atoms)
            if (a.look != id)
                continue;
            else if (turfs)
                s->turfAtoms.erase(atom);
            else
                s->turfAtoms.insert(atom);
    }
    k.dropped = false, k.given = true;
    a.verbSection = bs_server::verbSection(k.verbs);
    k.args = std::move(a);
    k.icon = l->icon;
    k.missing = l->icon_missing != 0, k.asked = false;
    k.overlays.assign(l->overlays, l->overlays + l->overlay_count);
    k.underlays.assign(l->underlays, l->underlays + l->underlay_count);
    k.offset = {int16_t(l->pixel_x), int16_t(l->pixel_y), int16_t(l->pixel_w), int16_t(l->pixel_z)};
    const std::vector<uint32_t> over = k.overlays, under = k.underlays;
    for (auto* list : {&over, &under})
        for (uint32_t o : *list) s->looks[o].owners.insert(id);
    s->looksChanged = s->visChanged = true;
}

void bs_drop_look(bs_server* s, uint32_t id) { s->dropLook(id); }

void bs_set_hover(bs_server* s, uint32_t look, int32_t over, int32_t move) {
    if (over || move || s->looks.count(look))
        s->looks[look].hover = (over || move ? kHoverOver : 0) | (move ? kHoverMove : 0);
}

void bs_set_turf(bs_server* s, int32_t x, int32_t y, int32_t z, uint32_t look) {
    if (x < 0 || y < 0) return;
    uint32_t& had = s->turfs.at(x, y, z);
    if (had == look) return;
    had = look, s->visChanged = true;
    s->endRun({BS_OVER_TURF, 0, {x, y, z}});  // it may be another turf
    if (s->inWindow({x, y, z})) s->turfsChanged = true;
}

void bs_set_atom(bs_server* s, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t look) {
    auto [it, fresh] = s->atoms.try_emplace(atom);
    Atom& a = it->second;
    if (fresh) {
        a.slot = s->nextSlot++;
        a.key = uint16_t(a.slot % 65000 + 1);
        s->bySlot[a.slot] = atom;
    }
    a.at = {x, y, z}, a.look = look, s->visChanged = true;
    if (s->turfLooks) {
        const auto l = s->looks.find(look);
        if (l != s->looks.end() && !l->second.visTurfs.empty())
            s->turfAtoms.insert(atom);
        else
            s->turfAtoms.erase(atom);
    }
    s->changed.insert(atom);
}

void bs_drop_atom(bs_server* s, uint32_t atom) {
    auto it = s->atoms.find(atom);
    if (it == s->atoms.end()) return;
    if (it->second.known) {
        if (s->phase >= bs_server::Phase::Prod) {
            s->into = s->phase == bs_server::Phase::Live ? nullptr : &s->burst;
            s->emptyVis(it->second.slot, it->second.key);
            s->into = nullptr;
        }
        s->gone.push_back(it->second.slot);
    }
    s->bySlot.erase(it->second.slot);
    s->turfAtoms.erase(atom);
    s->atoms.erase(it), s->visChanged = true;
    s->stopRun({BS_OVER_ATOM, atom});
}

void bs_set_image(bs_server* s, uint32_t image, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z,
                  uint32_t look) {
    Image& i = s->images[image];
    i.over = over, i.atom = atom, i.at = {x, y, z}, i.look = look;
    s->visChanged = true;
}

void bs_drop_image(bs_server* s, uint32_t image) {
    auto it = s->images.find(image);
    if (it == s->images.end()) return;
    if (it->second.told && s->phase >= bs_server::Phase::Prod) {
        proto::ImageOp op;
        op.op = proto::type::ImageDelete, op.imageId = image;
        s->into = s->phase == bs_server::Phase::Live ? nullptr : &s->burst;
        s->send(op.op, proto::encodeImageOp(op));
        s->into = nullptr;
    }
    s->images.erase(it), s->visChanged = true;
    s->stopRun({BS_OVER_IMAGE, image});
}

void bs_animate(bs_server* s, const bs_step* step) { s->animate(*step); }

void bs_flick(bs_server* s, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t icon,
              const char* icon_state) {
    s->flashes.push_back({{over, atom, {x, y, z}}, icon, str(icon_state)});
}

void bs_set_self(bs_server* s, uint32_t atom, int32_t x, int32_t y, int32_t z, uint32_t look, uint32_t sight,
                 int32_t see_invisible) {
    if (atom != s->selfAtom || look != s->selfLook) s->visChanged = true;
    if (atom != s->selfAtom) s->endRun({BS_OVER_SELF, 0});
    s->selfAtom = atom, s->self = {x, y, z}, s->selfLook = look, s->sight = sight, s->seeInvisible = see_invisible;
}

void bs_set_eye(bs_server* s, int32_t over, uint32_t atom, int32_t x, int32_t y, int32_t z) {
    s->eyeSet = {{x, y, z}, atom, over};
}

int32_t bs_wanted(bs_server* s, uint32_t* looks, int32_t cap) {
    const size_t n = std::min(s->wanted.size(), size_t(std::max(cap, 0)));
    std::copy_n(s->wanted.end() - long(n), n, looks);
    s->wanted.resize(s->wanted.size() - n);
    return int32_t(n);
}

void bs_flush(bs_server* s) {
    using Phase = bs_server::Phase;
    if (s->phase == Phase::Waiting) {
        s->letIn();
    } else if (s->phase == Phase::Live) {
        s->moveBounds();
        const auto was = s->win;
        s->slide();
        const bool slid = was.x0 != s->win.x0 || was.y0 != s->win.y0 || was.z != s->win.z;
        const bool others = s->watch(slid || s->looksChanged);
        s->moveAtoms(slid || s->looksChanged || others);
        const bool again = s->screenChanged || s->looksChanged;
        s->moveScreen();
        s->moveCarried(again);
        s->moveSelf();
        s->moveVis(slid || s->looksChanged);
        s->moveImages();
        s->moveRuns();
        s->looksChanged = false;
        if (s->clientVerbsChanged) s->bindClient();
        if (s->statChanged) s->moveStat();
    }
}

void bs_set_stat(bs_server* s, const char* const* tabs, int32_t tab_count, int32_t selected, const bs_stat_row* rows,
                 int32_t row_count) {
    Stat now;
    for (int i = 0; i < tab_count; i++) now.tabs.push_back(str(tabs[i]));
    now.selected = std::min(selected, std::max(tab_count - 1, 0));
    for (int i = 0; i < row_count; i++) now.rows.push_back({str(rows[i].name), str(rows[i].value), rows[i].ref});
    s->stat = std::move(now), s->statChanged = true;
}

void bs_set_screen(bs_server* s, uint32_t atom, uint32_t look, const char* screen_loc) {
    auto h = std::ranges::find_if(s->screen, [&](const Hud& i) { return i.atom == atom && i.look; });
    if (h == s->screen.end()) {
        Hud n;
        n.atom = atom, n.slot = s->nextSlot++, n.key = uint16_t(n.slot % 65000 + 1);
        s->bySlot[n.slot] = atom;
        h = s->screen.insert(h, n);
    }
    h->look = look, h->loc = str(screen_loc), s->visChanged = s->screenChanged = true;
}

void bs_drop_screen(bs_server* s, uint32_t atom) {
    for (Hud& h : s->screen)
        if (h.atom == atom) h.look = 0, s->visChanged = s->screenChanged = true;
}

void bs_set_carried(bs_server* s, uint32_t atom, uint32_t look) { s->carried[atom] = look, s->carriedChanged = true; }

void bs_drop_carried(bs_server* s, uint32_t atom) { s->carriedChanged |= s->carried.erase(atom) > 0; }

void bs_set_verb(bs_server* s, uint32_t id, const bs_verb* v) {
    if (id > 0xffff) return;
    proto::VerbEntry e;
    e.id = uint16_t(id), e.name = str(v->name), e.category = str(v->category);
    e.src = uint8_t(v->src), e.head = v->src ? uint8_t(std::clamp(v->range, 0, 127)) : 0xff;
    e.flags = uint8_t(kVerbPlain | (v->hidden ? kVerbHidden : 0) | (v->src_is ? kVerbSrcIs : 0) |
                      (v->no_popup ? kVerbNoPopup : 0));
    for (int i = 0; i < v->arg_count; i++) {
        const uint32_t t = v->arg_types[i];
        if (t & BS_ARG_LISTED) {
            e.args.push_back({(t & 0xffffff) | id >> 8 << 24, uint8_t(id), kFilterList});
            continue;
        }
        const bool atom = t & kAtomArg;
        e.args.push_back({t, atom ? kClientView : uint8_t(0), atom ? kFilterView : uint8_t(0)});
    }
    s->verbs[id] = std::move(e);
    s->verbsTold.erase(id);
    if (s->phase == bs_server::Phase::Live && s->verbsWanted.count(id)) s->tellVerbs({id});
}

void bs_choices(bs_server* s, int32_t question, const char* const* names, int32_t count) {
    if (question != s->question || s->phase != bs_server::Phase::Live) return;
    s->offered.assign(names, names + count);
    s->offerNames(s->offered);
}
void bs_set_client_verbs(bs_server* s, const uint32_t* ids, int32_t count) {
    std::vector<uint32_t> now(ids, ids + count);
    if (now == s->clientVerbs) return;
    s->clientVerbs = std::move(now), s->clientVerbsChanged = true;
}

void bs_text(bs_server* s, const char* text) { s->ui(ft::Text, proto::encodeText({str(text)})); }

void bs_sound(bs_server* s, uint32_t resource, int32_t channel, int32_t repeat, float volume) {
    auto f = s->fileAt.find(resource);
    proto::Sound m;
    m.resId = f == s->fileAt.end() ? 0xffff : uint32_t(f->second);
    m.repeat = uint8_t(repeat);
    m.volume = uint16_t(std::clamp(volume, 0.f, 100.f) * 2.55f + 0.5f);
    m.channel = uint8_t(channel);
    if (channel > 254) {  // the byte then holds it mod 254
        m.hasMarker = true, m.marker = proto::kSoundChannelOverride;
        m.channel = uint8_t(channel % 254), m.channelWide = uint16_t(channel);
    }
    if (s->phase == bs_server::Phase::Live) s->tellFiles();
    s->ui(kSound, proto::encodeSound(m));
}

void bs_output(bs_server* s, const char* control, const char* value) {
    s->ui(kOutput, proto::encodeOutput({str(value), str(control)}));
}

void bs_link(bs_server* s, const char* url) { s->ui(kLink, proto::encodeLink({str(url)})); }

void bs_browse(bs_server* s, const char* html, const char* options) {
    s->ui(kBrowse, proto::encodeBrowse({str(html), str(options), !html}));
}

void bs_page_file(bs_server* s, const char* name, const uint8_t* data, int32_t length) {
    const uint32_t id = bs_resource(s, name, data, length);
    if (s->phase == bs_server::Phase::Live) s->tellFiles();
    s->ui(kPageFiles, proto::encodeBrowseRscBatch({{{uint32_t(s->fileAt[id]), str(name)}}}));
}

void bs_winset(bs_server* s, const char* control, const char* params) {
    s->ui(kWinset, proto::encodeWinset({str(control), str(params)}));
}

void bs_winclone(bs_server* s, const char* control, const char* clone) {
    Bytes b;
    proto::putStr(b, str(control));
    proto::putStr(b, str(clone));
    s->ui(kWinclone, std::move(b));
}

void bs_measure(bs_server* s, uint32_t id, const char* text, int32_t width) {
    Bytes b;
    proto::putStr(b, str(text));
    proto::putStr(b, "");
    put32(b, uint32_t(std::clamp(width, 0, 0xffff)));
    b.resize(b.size() - 2);  // it is a u16
    put32(b, id);
    s->ui(kMeasure, std::move(b));
}

void bs_winget(bs_server* s, uint32_t id, const char* control, const char* property, int32_t exists) {
    proto::Winget q;
    q.control = str(control), q.prop = str(property), q.reqId = id, q.hasFlag = exists != 0, q.flag = 1;
    s->ui(kWinget, proto::encodeWinget(q));
}

void bs_alert(bs_server* s, uint32_t id, const char* title, const char* message, const char* const buttons[3]) {
    s->ui(kAlert, proto::encodeAlertRequest(
                      {id, str(message), str(title), {str(buttons[0]), str(buttons[1]), str(buttons[2])}}));
}

void bs_input(bs_server* s, uint32_t id, const char* title, const char* message, const char* value, uint32_t types,
              const char* const* choices, int32_t choice_count) {
    proto::InputRequest r;
    r.title = str(title), r.message = str(message), r.def = dmEscapeDefault(str(value)), r.id = id;
    r.typeMask = types;
    if (choices) {
        r.typeMask = types & 0x80, r.filterKind = kFilterList;
        Question q{id, {}, -1};
        for (int i = 0; i < choice_count; i++) q.choices.push_back(str(choices[i]));
        s->lists.push_back(std::move(q));
    }
    s->ui(kInput, proto::encodeInputRequest(r));
}
