#include "player.h"
#include "engines.h"
#include "server.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace robust {
namespace {

constexpr const char* kSteps[] = {".north",     ".south",     ".east",      ".west",
                                  ".northeast", ".northwest", ".southeast", ".southwest"};
constexpr int kStepDirs[] = {1, 2, 4, 8, 5, 9, 6, 10};

std::string command(std::string s) {
    for (char& c : s) c = c == ' ' ? '-' : char(std::tolower(uint8_t(c)));
    return s;
}

std::string unescape(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(uint8_t(s[i + 1])) && std::isxdigit(uint8_t(s[i + 2]))) {
            out += char(std::stoi(std::string(s.substr(i + 1, 2)), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// "2:4" as a tile and a pixel offset
std::pair<int, int> axis(const std::string& s) {
    const size_t colon = s.find(':');
    return {std::atoi(s.c_str()), colon == s.npos ? 0 : std::atoi(s.c_str() + colon + 1)};
}

constexpr const char* kFileUpload = "OpenDreamShared.Dream.FileUpload";
constexpr uint32_t kLargestFile = 15 << 20;  // FileUpload.MaxLength

}  // namespace

double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Player::Player(const Options& o) : options_(o) {
    learn();
    if (bs_abi_version() != BS_ABI_VERSION) throw std::runtime_error("byond_server is of another version");
    char err[256] = "";
    byond_ = bs_open(o.listen, o.store.c_str(), err, sizeof err);
    if (!byond_) throw std::runtime_error(err);
    bs_take_files(byond_, takesFiles_ ? kLargestFile : 0);
}

// Reads from the server's library how it speaks.
void Player::learn() {
    auto universe = std::make_unique<Universe>();
    if (!options_.engine.empty()) {
        loadEngine(*universe, options_.engine);
        universe->load(options_.library);
    } else
        for (const char* lib :
             {"Robust.Shared", "Robust.Shared.Maths", "SpaceWizards.NetSerializer", "OpenDreamShared"})
            universe->load(options_.libraries + "/" + lib + ".dll");
    auto schema = std::make_unique<Schema>(*universe);
    world_.reset();
    schema_ = std::move(schema), universe_ = std::move(universe);
    types_ = universe_->enumValues("OpenDreamShared.Dream.DreamValueType");
    statLooks_ = false;
    if (const Type* m = universe_->find("OpenDreamShared.Network.Messages.MsgUpdateStatPanels"))
        for (const Field& f : universe_->fields(m))
            if (f.name == "StatPanels" && f.type->args.size() == 2 && !f.type->args[1]->args.empty())
                statLooks_ = f.type->args[1]->args[0]->args.size() > 3;
    takesFiles_ = bool(schema_->make(kFileUpload));
    verbLists_ = bool(schema_->make("OpenDreamShared.Dream.VerbSystem+RequestVerbChoicesEvent"));
}

// The server may have been started again as another build. Throws when it cannot be joined; false when it wants an
// account.
bool Player::askAgain() {
    const ServerInfo now = askServer(options_.address, options_.libraries);
    options_.host = now.host, options_.port = now.port;
    if (now.needsAccount && !options_.account) return false;
    if (now.engine == options_.engine && now.library == options_.library) return true;
    log("the server is another build now");
    options_.engine = now.engine, options_.library = now.library;
    learn();
    bs_take_files(byond_, takesFiles_ ? kLargestFile : 0);
    return true;
}

Player::~Player() {
    leave("left");
    bs_close(byond_);
}

uint16_t Player::port() const { return bs_port(byond_); }

void Player::log(const std::string& line) const {
    std::fprintf(stderr, "%s\n", line.c_str());
    std::fflush(stderr);
}

void Player::step(int waitMs) {
    bs_event e{};
    while (bs_poll(byond_, &e)) handle(e);
    // A server that has yet to notice that we left would take us for someone else of the same name.
    if (kickAt_ && seconds() > kickAt_) {
        bs_kick(byond_);
        joined_ = false;
        kickAt_ = 0;
    }
    if (joined_ && !kickAt_ && !session_ && seconds() - leftAt_ > 0.5 && seconds() >= nextTry_) connect();
    if (!session_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
        return;
    }
    session_->poll(waitMs);
    replies();
    if (std::exchange(restarting_, false)) return comeBack();
    if (session_->net().state() == Connection::State::Closed) {
        log("the server ended the connection: " + session_->net().reason());
        if (waitForServer()) return;
        needsAccount_ = session_->net().reason().starts_with("Connecting to this server requires authentication");
        return refuse(session_->net().reason());
    }
    // Each tick, or sooner than a slow server's next, as what was waited for may have come.
    if (!world_->tick() || (tick_ == world_->tick() && seconds() - toldAt_ < 0.15)) return;
    tick_ = world_->tick();
    toldAt_ = seconds();
    if (!describe()) return;
    shows();
    stat();
    bs_flush(byond_);
    told_ = true;
    fetch();
    // What came with the join is large, and gone by now.
    if (seconds() < trimAt_) return;
    trimAt_ = seconds() + 20;
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
}

void Player::join() {
    forget();
    kickAt_ = 0;
    joined_ = true;
}

void Player::connect() {
    patience_ = seconds() + 5;
    trimAt_ = seconds() + 3;
    try {
        if (!options_.address.empty() && wasIn_ && !askAgain()) {
            needsAccount_ = true;
            return refuse("It needs an SS14 account.", false);
        }
    } catch (const std::exception& e) {
        log(e.what());
        if (!waitForServer()) return refuse(e.what(), false);
        nextTry_ = seconds() + 5;  // it did not see us, so it does not count this
        return;
    }
    wasIn_ = true;
    world_ = std::make_unique<World>(*universe_, *schema_);
    try {
        session_ = std::make_unique<Session>(*schema_, options_.host, options_.port, options_.user, options_.account);
    } catch (const std::exception& e) {
        log(e.what());
        return refuse(e.what(), false);
    }
    session_->net().loss = options_.loss;
    session_->onState = [this](const Value& v, uint32_t from, uint32_t to, bool reliable) {
        if (world_->state(v, from, to, session_->user(), reliable)) session_->acknowledge(world_->tick());
    };
    session_->onEvent = [this](const Value& v, uint32_t tick) { world_->event(v, tick); };
    session_->onMessage = [this](const std::string& name, BitReader& r) { message(name, r); };
    session_->onUnread = [this](const std::string& name, const std::string& why) {
        log("could not read a " + name + ": " + why);
    };
}

// Shows the player why there is no server any more. One who was not in yet has to be let in to see it.
void Player::refuse(std::string why, bool wasIn) {
    leave("");
    if (!joined_) return;
    worldInfo();
    std::string html = wasIn ? "The server ended the connection: " : "The server cannot be joined: ";
    for (char c : why) html += c == '<' ? "&lt;" : c == '&' ? "&amp;" : c == '\n' ? "<br>" : std::string(1, c);
    bs_text(byond_, html.c_str());
    bs_flush(byond_);
    kickAt_ = seconds() + 3;
}

// Has the BYOND client join us again, as it can only take a new world from the start.
void Player::comeBack() {
    leave("left");
    nextTry_ = seconds() + 5;  // it is still busy ending
    bs_text(byond_, "The server restarts. You join again as soon as it is back.");
    bs_link(byond_, ("byond://127.0.0.1:" + std::to_string(port())).c_str());
    bs_flush(byond_);
}

// Whether the connection ended because the server restarts, and is to be tried again.
bool Player::waitForServer() {
    if (!joined_ || seconds() > returnBy_) return false;
    if (told_) return comeBack(), true;
    leave("");
    nextTry_ = seconds() + 20;  // it blocks who joins more than three times a minute
    return true;
}

void Player::leave(std::string_view why) {
    if (session_ && !why.empty()) session_->close(why);
    if (session_) leftAt_ = seconds();
    session_.reset();
}

// The server's side of a connection starts from nothing, and so must ours
void Player::forget() {
    for (auto& [atom, a] : atoms_) bs_drop_atom(byond_, atom);
    turfs_.each([&](int x, int y, int z) { bs_set_turf(byond_, x, y, z, 0); });
    for (auto& [atom, s] : screen_) bs_drop_screen(byond_, atom);
    for (auto& [atom, look] : carried_) bs_drop_carried(byond_, atom);
    for (auto& [image, i] : images_) bs_drop_image(byond_, image);
    atoms_.clear(), turfs_.clear(), screen_.clear(), screenOrder_.clear(), carried_.clear(), images_.clear();
    holders_.clear(), held_.clear(), gone_.clear(), lookless_.clear(), newLooks_.clear();
    members_.clear(), heldStale_ = true;
    if (world_) world_->allChanged = true;
    bareTurfs_.clear(), stale_.clear(), looks_.clear(), waiting_.clear(), files_.clear(), asked_.clear();
    steps_.clear(), turfSteps_.clear(), changedTurfs_.clear(), flicks_.clear(), visTurfs_.clear();
    watched_.clear();
    browsed_.clear(), pageFiles_.clear(), pageFilesAsked_.clear(), pages_.clear(), colors_.clear();
    soundsToCome_.clear(), playing_.clear(), soundLengths_.clear();
    stat_.clear(), statTab_.reset(), statRefs_.clear();
    statChanged_ = told_ = false;
    turfsOf_ = 0, body_ = 0, tick_ = 0;
    maxX_ = maxY_ = 1, worldChanged_ = true;
    dmf_.clear(), gifts_.clear();
    hovered_ = {}, dragged_.reset(), tooMany_.clear();
}

void Player::handle(const bs_event& e) {
    const std::string text = e.text ? e.text : "";
    if (e.kind == BS_JOINED) {
        log("a player joined");
        leave("left");
        return join();
    }
    if (e.kind == BS_LEFT) {
        log("the player left: " + text);
        joined_ = false;
        kickAt_ = 0;
        return leave("left");
    }
    if (!session_) return;
    switch (e.kind) {
        case BS_ANSWER: return answer(e.id, e.args[0]);
        case BS_STAT: return pickStat(text);
        case BS_TOPIC: return send("MsgTopic", BitWriter().string(text));
        case BS_MEASURED:
            return send("MsgMeasureTextResponse", BitWriter().varI32(int32_t(e.id)).varI32(e.x).varI32(e.y));
    }
    if (!told_) return;
    switch (e.kind) {
        case BS_MOVE:
            for (int i = 0; i < 8; i++)
                if (kStepDirs[i] == e.dir) run(kSteps[i]);
            return;
        case BS_CLICK:
            if (e.over == BS_OVER_STAT) return clickStat(e.id, text);
            [[fallthrough]];
        case BS_PRESS:
        case BS_DRAG:
        case BS_DROP:
        case BS_HOVER:
        case BS_WHEEL: return mouse(e);
        case BS_VERB:
        case BS_CHOICES: {
            const Value src = reference(e.over, e.x, e.y, e.atom);
            if (!src) return;
            std::vector<Value> args;
            for (int i = 0; i < e.arg_count; i++) {
                args.push_back(value(e.args[i]));
                if (e.args[i].kind == BS_ARG_CHOICE && !args.back()) return invalid(e.args[i].text);
            }
            if (e.kind == BS_CHOICES) return choices(e, src, std::move(args));
            return runVerb(src, int(e.id), std::move(args));
        }
    }
}

void Player::message(const std::string& name, BitReader& r) {
    if (name == "MsgConVars") {
        r.varU32();
        for (int n = r.u16(); n > 0; n--) {
            const std::string key = r.string();
            switch (r.u8()) {
                case 1: {
                    const int v = r.i32();
                    if (key == "net.tickrate" && v > 0) tickRate_ = v, worldChanged_ = true;
                    break;
                }
                case 2: r.u64(); break;
                case 3: r.boolean(); break;
                case 4: {
                    std::string v = r.string();
                    if (key == "game.hostname") name_ = withoutMacros(std::move(v)), worldChanged_ = true;
                    break;
                }
                case 5: r.f32(); break;
                case 6: r.u64(); break;
                default: throw std::runtime_error("console variable of an unknown type");
            }
        }
        if (!world_->tick()) send("MsgPlayerListReq", {}, Delivery::ReliableUnordered);
    } else if (name == "MsgLoadInterface") {
        dmf_ = r.boolean() ? r.string() : "";
        worldChanged_ = true;
        send("MsgAckLoadInterface", {}, Delivery::ReliableUnordered);
    } else if (name == "MsgAllAppearances") {
        world_->appearances(r.bytes(r.left() / 8));
    } else if (name == "MsgStateLeavePvs") {
        world_->leave(r);
    } else if (name == "MsgUpdateClientInfo") {
        iconSize_ = r.i32();
        viewW_ = r.i32();
        viewH_ = r.i32();
        worldChanged_ = true;
    } else if (name == "MsgResource") {
        resource(r);
    } else if (name == "MsgNotifyResourceUpdate") {
        if (const int file = r.i32(); files_.count(file)) request(file);
    } else {
        window(name, r);
    }
}

void Player::request(int file) {
    send("MsgRequestResource", BitWriter().u32(uint32_t(file)), Delivery::ReliableUnordered);
}

void Player::resource(BitReader& r) {
    const int file = r.i32(), size = r.varI32();
    const std::string data = r.bytes(size_t(size));
    if (auto it = toSave_.find(file); it != toSave_.end()) {
        bs_save(byond_, it->second.c_str(), reinterpret_cast<const uint8_t*>(data.data()), int32_t(data.size()));
        toSave_.erase(it);
        if (files_.count(file) || !asked_.count(file)) return;  // else it is wanted for its looks too
    }
    if (files_.count(file)) {  // the file changed, and with it whatever wears it
        stale_.insert(looks_.begin(), looks_.end());
        looks_.clear();
    }
    const char* kind = data.starts_with("OggS") ? ".ogg" : data.starts_with("RIFF") ? ".wav" : nullptr;
    files_[file] = bs_resource(byond_, (std::to_string(file) + (kind ? kind : ".dmi")).c_str(),
                               reinterpret_cast<const uint8_t*>(data.data()), int32_t(data.size()));
    if (kind) soundCame(file, data);
    if (auto it = waiting_.find(file); it != waiting_.end()) {
        for (uint32_t id : it->second)
            if (looks_.erase(id)) stale_.insert(id);
        waiting_.erase(it);
    }
}

void Player::invalid(std::string_view what) {
    std::string html = "Sorry, the following is not valid: ";
    for (char c : what) html += c == '<' ? "&lt;" : c == '&' ? "&amp;" : std::string(1, c);
    bs_text(byond_, html.c_str());
}

std::vector<std::pair<std::string, int64_t>> Player::mobs() {
    std::vector<std::pair<std::string, int64_t>> all;
    const auto eye = world_->place(world_->eye);
    auto add = [&](int64_t id) {
        const Entity* e = world_->entity(id);
        const Look* l = e && e->mob ? world_->find(e->look) : nullptr;
        if (l && std::ranges::none_of(all, [&](auto& m) { return m.first == l->name; })) all.push_back({l->name, id});
    };
    if (!eye) return all;
    add(world_->mob());
    for (auto& [key, a] : atoms_)
        if (a.z == eye->z && std::abs(a.x - eye->x) <= viewW_ / 2 && std::abs(a.y - eye->y) <= viewH_ / 2) add(key);
    return all;
}

void Player::choices(const bs_event& e, const Value& src, std::vector<Value> before) {
    if (!verbLists_) {
        const auto all = mobs();
        std::vector<const char*> names;
        for (auto& [name, id] : all) names.push_back(name.c_str());
        return bs_choices(byond_, e.dir, names.data(), int32_t(names.size()));
    }
    Value v = schema_->make("OpenDreamShared.Dream.VerbSystem+RequestVerbChoicesEvent");
    v.at("RequestId").i = e.dir;
    v.at("Src") = src;
    v.at("VerbId").i = int(e.id);
    v.at("Arguments") = schema_->make("System.Object[]");
    v.at("Arguments").items = std::move(before);
    v.at("Filter") = schema_->text("");
    session_->event(v);
}

void Player::replies() {
    for (const Value& v : std::exchange(world_->replies, {})) {
        if (!v.is("OpenDreamShared.Dream.VerbSystem+VerbChoicesEvent")) {
            invalid(v["Argument"].s);
            continue;
        }
        std::vector<const char*> names;
        for (const Value& n : v["Names"].items) names.push_back(n.s.c_str());
        if (v["HasMore"].i) tooMany_.insert(uint32_t(v["RequestId"].i));
        bs_choices(byond_, int32_t(v["RequestId"].i), names.data(), int32_t(names.size()));
    }
}

void Player::runVerb(const Value& src, int id, std::vector<Value> arguments) {
    Value v = schema_->make("OpenDreamShared.Dream.VerbSystem+ExecuteVerbEvent");
    v.at("Src") = src;
    v.at("VerbId").i = id;
    v.at("Arguments") = schema_->make("System.Object[]");
    v.at("Arguments").items = std::move(arguments);
    session_->event(v);
}

bool Player::run(std::string_view line) {
    for (int id : world_->mine) {
        auto it = world_->verbs.find(id);
        if (it == world_->verbs.end() || command(it->second.name) != line) continue;
        runVerb(reference(BS_OVER_CLIENT, 0, 0, 0), id, {});
        return true;
    }
    return false;
}

// DM's params of a mouse proc as OpenDream's ClickParams
Value Player::mouseParams(std::string_view rest) {
    std::map<std::string, std::string> p;
    while (!rest.empty()) {
        const std::string_view part = rest.substr(0, rest.find(';'));
        rest.remove_prefix(std::min(rest.size(), part.size() + 1));
        if (const size_t eq = part.find('='); eq != part.npos)
            p[std::string(part.substr(0, eq))] = unescape(part.substr(eq + 1));
    }
    Value how = schema_->make("OpenDreamShared.Input.SharedMouseInputSystem+ClickParams");
    Value at = schema_->make("OpenDreamShared.Dream.ScreenLocation");
    std::string loc = p["screen-loc"];
    if (const size_t colon = loc.find(':'); colon != loc.npos && colon > 0 && std::isalpha(uint8_t(loc[0]))) {
        std::string control = loc.substr(0, colon);
        for (char& c : control) c = char(std::toupper(uint8_t(c)));
        at.at("MapControl") = schema_->text(control);
        loc.erase(0, colon + 1);
    }
    if (const size_t comma = loc.find(','); comma != loc.npos) {
        const auto [x, px] = axis(loc.substr(0, comma));
        const auto [y, py] = axis(loc.substr(comma + 1));
        at.at("X").i = x - 1, at.at("PixelOffsetX").i = px;
        at.at("Y").i = y - 1, at.at("PixelOffsetY").i = py;
    }
    how.at("ScreenLoc") = at;
    how.at("Right").i = p.count("right");
    how.at("Middle").i = p.count("middle");
    how.at("Shift").i = p.count("shift");
    how.at("Ctrl").i = p.count("ctrl");
    how.at("Alt").i = p.count("alt");
    how.at("IconX").i = std::atoi(p["icon-x"].c_str());
    how.at("IconY").i = std::atoi(p["icon-y"].c_str());
    return how;
}

void Player::mouse(const bs_event& e) {
    const std::string kMouse = "OpenDreamShared.Input.SharedMouseInputSystem+";
    const Value what = reference(e.over, e.x, e.y, e.atom), how = mouseParams(e.text ? e.text : "");
    if (e.kind == BS_HOVER) return hover(e, what, how);
    if (!what && e.kind != BS_WHEEL) return;
    const Value control = schema_->text("mapwindow.map");
    // Where a button is let go of, or what it is dragged over; only some servers have it.
    auto over = [&](Value& o, const Value& atom, const Value& on) {
        o.at("Atom") = atom, o.at("ControlId") = on, o.at("Params") = how;
    };
    Value v;
    switch (e.kind) {
        case BS_PRESS:
            dragged_.reset();
            v = schema_->make(kMouse + "AtomPressedEvent");
            v.at("Atom") = what, v.at("ControlId") = control, v.at("Params") = how;
            break;
        case BS_CLICK:
            v = schema_->make(kMouse + "AtomClickedEvent");
            v.at("ClickedAtom") = what, v.at("Params") = how;
            if (Value& o = v.at("Release")) over(o, what, control);
            break;
        case BS_DRAG:
        case BS_DROP: {
            const bs_arg& on = e.args[0];
            const Value onto = on.kind == BS_ARG_REF ? reference(on.over, on.x, on.y, on.atom) : Value{};
            const Spotted at = on.kind == BS_ARG_REF ? Spotted{on.over, on.x, on.y, on.atom} : Spotted{};
            v = schema_->make(kMouse + "AtomDraggedEvent");
            v.at("SrcAtom") = what;
            if (Value& o = v.at("Over")) {
                if (e.kind == BS_DRAG && dragged_ == at) return;  // it hears only of something else
                dragged_ = at;
                over(o, onto, on.text && *on.text ? schema_->text(on.text) : Value{});
                v.at("SrcControlId") = control, v.at("Dropped").i = e.kind == BS_DROP;
            } else {
                if (e.kind == BS_DRAG) return;  // this server has drops alone
                v.at("OverAtom") = onto, v.at("Params") = how;
            }
            break;
        }
        case BS_WHEEL:
            v = schema_->make(kMouse + "MouseWheelEvent");
            v.at("Atom") = what, v.at("ControlId") = control, v.at("Params") = how;
            v.at("Delta").at("X").i = int(e.args[0].num), v.at("Delta").at("Y").i = int(e.args[1].num);
            break;
    }
    if (v) session_->event(v);
}

// The mouse moved: tells what it left and what it is on now, as far as they ask for it.
void Player::hover(const bs_event& e, const Value& what, const Value& how) {
    constexpr int kEnter = 8, kExit = 16, kMove = 32;  // AtomMouseEvents
    auto asks = [&](const Spotted& on) {
        const auto eye = world_->place(world_->eye);
        const Entity* it = world_->entity(on.over == BS_OVER_SELF ? world_->mob() : int64_t(on.atom));
        const Look* l = on.over == BS_OVER_TURF ? eye ? world_->find(turfs_.get(on.x, on.y, eye->z)) : nullptr
                        : it                    ? world_->find(it->look)
                                                : nullptr;
        return l ? l->mouseEvents : 0;
    };
    auto tell = [&](const char* event, const Value& atom) {
        Value v = schema_->make(std::string("OpenDreamShared.Input.SharedMouseInputSystem+") + event);
        v.at("Atom") = atom, v.at("Params") = how;
        if (v) session_->event(v);
    };
    const Spotted now{what ? e.over : int32_t(BS_OVER_NOTHING), e.x, e.y, e.atom};
    if (now == hovered_) {
        if (what && asks(now) & kMove) tell("MouseMoveEvent", what);
        return;
    }
    if (hovered_.over != BS_OVER_NOTHING && asks(hovered_) & kExit)
        tell("MouseExitedEvent", reference(hovered_.over, hovered_.x, hovered_.y, hovered_.atom));
    hovered_ = now;
    if (what && asks(now) & kEnter) tell("MouseEnteredEvent", what);
}

Value Player::reference(int32_t over, int x, int y, uint32_t atom) {
    if (over == BS_OVER_NOTHING || (over == BS_OVER_SELF && !world_->mob())) return {};
    Value v = schema_->make("OpenDreamShared.Dream.ClientObjectReference");
    if (over == BS_OVER_CLIENT) return v;
    v.at("Type").i = over == BS_OVER_TURF ? 1 : 2;
    if (over == BS_OVER_TURF) {
        const auto eye = world_->place(world_->eye);
        v.at("TurfX").i = x, v.at("TurfY").i = y, v.at("TurfZ").i = eye ? eye->z : 1;
    } else {
        v.at("Entity").at("Id").i = over == BS_OVER_SELF ? world_->mob() : int64_t(atom);
    }
    return v;
}

Value Player::value(const bs_arg& a) {
    switch (a.kind) {
        case BS_ARG_TEXT: return schema_->text(a.text ? a.text : "");
        case BS_ARG_NUM: return schema_->number("System.Single", a.num);
        case BS_ARG_REF: return reference(a.over, a.x, a.y, a.atom);
        case BS_ARG_CHOICE: {
            if (!verbLists_) {
                for (auto& [name, id] : mobs())
                    if (std::ranges::equal(name, std::string_view(a.text), [](char x, char y) {
                            return std::tolower(uint8_t(x == ' ' ? '-' : x)) ==
                                   std::tolower(uint8_t(y == ' ' ? '-' : y));
                        }))
                        return reference(id == world_->mob() ? BS_OVER_SELF : BS_OVER_ATOM, 0, 0, uint32_t(id));
                return {};
            }
            Value v = schema_->make("OpenDreamShared.Dream.VerbSystem+VerbArgChoice");
            v.at("Name") = schema_->text(a.text);
            if (a.file && !tooMany_.count(a.file)) v.at("RequestId") = schema_->number("System.Int32", a.file);
            return v;
        }
        case BS_ARG_FILE:
            Value v = schema_->make(kFileUpload);
            if (!v) return v;
            v.at("Id").i = give(a), v.at("Name") = schema_->text(a.text), v.at("Length").i = a.size;
            return v;
    }
    return {};
}

// OpenDream's types as BYOND's input mask. An argument of no stated type is text.
uint32_t Player::mask(int types) const {
    static const std::pair<const char*, uint32_t> kMasks[] = {
        {"Null", 0x80}, {"Text", 0x4},      {"Obj", 0x2},    {"Mob", 0x1},       {"Turf", 0x20},
        {"Num", 0x8},   {"Message", 0x800}, {"Area", 0x100}, {"Color", 0x20000}, {"CommandText", 0x10000},
        {"File", 0x10}, {"Icon", 0x200},    {"Sound", 0x400}};
    uint32_t m = 0;
    for (auto& [name, bit] : kMasks)
        if (auto it = types_.find(name); it != types_.end() && types & it->second) m |= bit;
    return (m & ~0x80u) == 0 ? m | 0x4 : m;
}

// Says what the world looks like now. False while a body to look out of may still come; without one the player sees no
// map, but does get text.
bool Player::describe() {
    World& w = *world_;
    const int64_t mob = w.mob();
    const Entity* me = w.entity(mob);
    if (!me && !told_ && seconds() < patience_) return false;
    for (uint32_t id : w.changedLooks) {
        if (!looks_.erase(id)) continue;
        newLooks_.insert(id);
        if (w.find(id))
            stale_.insert(id);
        else
            bs_drop_look(byond_, id), visTurfs_.erase(id);
    }
    w.changedLooks.clear();
    const auto again = std::exchange(stale_, {});
    for (uint32_t id : again) look(id);
    turfs();
    worldInfo();
    verbs();
    animate();

    const int sees = me ? me->seeInvisible : 0;
    const bool all = w.allChanged || sees != sees_ || mob != me_;
    w.allChanged = false, sees_ = sees, me_ = mob;
    atoms(sees, all);
    hud(sees);
    images(sees);
    held(sees);

    const Look* own = me ? worn(me->look, body_) : nullptr;
    body_ = 0;
    if (own) {
        look(own->id);
        body_ = own->id;
    }
    // Of a body in something, that is what stands on the map
    const auto at = w.place(mob).value_or(World::Place{}), eye = w.place(w.eye).value_or(World::Place{});
    const Spot body = at.inside ? Spot{} : Spot(at);
    bs_set_self(byond_, me ? uint32_t(mob) : 0, body.x, body.y, body.z, body_, uint32_t(me ? me->sight : 0), sees);
    bs_set_eye(byond_, w.eye == mob ? BS_OVER_SELF : BS_OVER_ATOM, eye.on == mob ? 0 : uint32_t(eye.on), eye.x, eye.y,
               eye.z);
    return true;
}

void Player::tell(uint32_t key, const Atom& a) {
    const auto [it, fresh] = atoms_.try_emplace(key, a);
    const bool same =
        !fresh && it->second.x == a.x && it->second.y == a.y && it->second.z == a.z && it->second.look == a.look;
    it->second = a;
    if (!same) bs_set_atom(byond_, key, a.x, a.y, a.z, a.look);
}

// Looks only at what changed: there are thousands of things, and most stay as they are.
void Player::atoms(int sees, bool all) {
    World& w = *world_;
    auto todo = std::exchange(w.changedEntities, {});
    todo.merge(std::exchange(lookless_, {}));
    if (all) {
        for (auto& [key, e] : w.entities) todo.insert(key);
        for (auto& [key, a] : atoms_) todo.insert(key);
        for (auto& [key, l] : carried_) todo.insert(key);
    } else if (!newLooks_.empty()) {
        for (auto& [key, l] : carried_)
            if (newLooks_.count(l)) todo.insert(key);
        for (auto& [key, a] : atoms_)
            if (newLooks_.count(a.look)) todo.insert(key);
    }
    const int64_t mob = w.mob();
    heldStale_ |= all || !newLooks_.empty();
    newLooks_.clear();
    for (int64_t id : todo) {
        const uint32_t key = uint32_t(id);
        const Entity* e = id == mob ? nullptr : w.entity(id);
        const auto was = atoms_.find(key);
        const Look* l = nullptr;
        std::optional<World::Place> at;
        if (e && e->sprite && e->look >= 0 && !e->away) {
            if (!w.find(e->look)) lookless_.insert(id);
            at = w.place(id);
            if (at && !at->inside) l = worn(e->look, was == atoms_.end() ? 0 : was->second.look);
        }
        const auto had = carried_.find(key);
        const uint32_t hadLook = had == carried_.end() ? 0 : had->second;
        if (const Look* in = e && e->sprite && e->look >= 0 && !e->away && mob && e->parent == mob
                                 ? worn(e->look, hadLook)
                                 : nullptr) {
            look(in->id);
            if (in->id != hadLook) bs_set_carried(byond_, key, carried_[key] = in->id);
        } else if (had != carried_.end()) {
            carried_.erase(had);
            bs_drop_carried(byond_, key);
        }
        heldStale_ |= holders_.erase(key) || members_.count(key);
        if (l && l->invisibility <= sees) {
            look(l->id);
            if (l->holds()) holders_.insert(key), heldStale_ = true;
            tell(key, {at->x, at->y, at->z, l->id});
        } else if (was != atoms_.end() && !was->second.held) {
            gone_.insert(key);
        }
    }
}

void Player::hud(int sees) {
    std::set<uint32_t> now;
    std::map<uint32_t, size_t> places;
    for (size_t i = 0; i < screenOrder_.size(); i++) places[screenOrder_[i]] = i;
    std::vector<uint32_t> order;
    size_t last = 0;
    bool moved = false;
    for (int64_t o : world_->screen) {
        const Entity* e = world_->entity(o);
        const uint32_t key = uint32_t(o);
        const auto it = screen_.find(key);
        const Look* l = e && !e->screen.empty() ? worn(e->look, it == screen_.end() ? 0 : it->second.first) : nullptr;
        if (!l || l->invisibility > sees) continue;
        look(l->id);
        if (!now.insert(key).second) continue;
        order.push_back(key);
        // What was taken off the screen and put back at once comes last now, in front of the others.
        if (const auto place = places.find(key); place != places.end()) {
            if (moved |= place->second < last) bs_drop_screen(byond_, key), it->second.first = 0;
            last = place->second;
        }
        std::pair shown{l->id, e->screen};
        if (it != screen_.end() && it->second == shown) continue;
        bs_set_screen(byond_, key, l->id, e->screen.c_str());
        screen_[key] = std::move(shown);
        heldStale_ = true;
    }
    screenOrder_ = std::move(order);
    std::erase_if(screen_, [&](auto& s) {
        if (now.count(s.first)) return false;
        bs_drop_screen(byond_, s.first);
        heldStale_ = true;
        return true;
    });
}

void Player::verbs() {
    World& w = *world_;
    for (int id : w.freshVerbs) {
        const Verb& v = w.verbs[id];
        std::vector<uint32_t> types;
        for (size_t i = 0; i < v.types.size(); i++) {
            // One of the map's things the client finds itself, but it knows no mob from an obj, the player aside.
            constexpr uint32_t kMob = 0x1, kNull = 0x80, kOnMap = 0x122, kAnything = 0x1000;
            uint32_t m = mask(v.types[i]);
            if (v.listed[i] && !(m & (kOnMap | kMob))) m = (m & kNull) | kAnything;
            if (!(m & kOnMap) && (v.listed[i] || m & kMob)) m |= BS_ARG_LISTED;
            types.push_back(m);
        }
        const std::string_view where = v.access.starts_with("In") ? std::string_view(v.access).substr(2) : v.access;
        bs_verb b{};
        b.name = v.name.c_str();
        b.category = v.category.c_str();
        b.hidden = v.hidden || v.name == ".center";  // built in, and BYOND has no such verb to list
        b.no_popup = !v.popup;
        b.src = where == "View"       ? BS_SRC_VIEW
                : where == "OView"    ? BS_SRC_OVIEW
                : where == "Range"    ? BS_SRC_RANGE
                : where == "ORange"   ? BS_SRC_ORANGE
                : where == "World"    ? BS_SRC_WORLD
                : v.access == "InUsr" ? BS_SRC_USR_CONTENTS
                : where == "UsrLoc"   ? BS_SRC_USR_LOC
                                      : BS_SRC_USR;
        b.src_is = b.src != BS_SRC_USR && !v.access.starts_with("In");
        b.range = v.range;
        b.arg_types = types.data();
        b.arg_count = int32_t(types.size());
        bs_set_verb(byond_, uint32_t(id), &b);
    }
    w.freshVerbs.clear();
    if (!std::exchange(w.mineChanged, false)) return;
    // The eight steps come as moves, which the player's skin sends of itself
    std::vector<uint32_t> ids;
    for (int id : w.mine)
        if (auto it = w.verbs.find(id);
            it != w.verbs.end() && std::ranges::find(kSteps, it->second.name) == std::end(kSteps))
            ids.push_back(uint32_t(id));
    bs_set_client_verbs(byond_, ids.data(), int32_t(ids.size()));
}

void Player::turfs() {
    World& w = *world_;
    const auto eye = w.place(w.eye);
    const int z = eye ? eye->z : 0;
    auto now = std::exchange(bareTurfs_, {});
    std::erase_if(now, [&](auto& t) { return t.first.z != z && !watched_.count(t.first); });
    const bool fresh = turfsOf_ != z;
    if (fresh) {
        const auto level = eye ? w.level(z) : decltype(now){};
        now.insert(now.end(), level.begin(), level.end());
        turfsOf_ = level.empty() ? 0 : z;  // 0: read them all again
    }
    for (auto& t : w.changedTurfs)
        if (t.first.z == z ? z && !fresh : watched_.count(t.first) > 0) now.push_back(t);
    w.changedTurfs.clear();
    for (auto& [at, id] : now) {
        const uint32_t was = at.x < 0 || at.y < 0 ? 0 : turfs_.get(at.x, at.y, at.z);
        if (turf(at, id)) changedTurfs_[at] = was;
    }
}

// Says what a turf looks like now. False when that is nothing new, or not known yet.
bool Player::turf(const Spot& at, uint32_t id) {
    const Look* l = world_->find(id);
    if (!l) {
        bareTurfs_.push_back({at, id});
        return false;
    }
    look(id);
    if (l->holds()) heldStale_ |= visTurfs_.insert(id).second;
    if (at.x < 0 || at.y < 0) return false;
    uint32_t& had = turfs_.at(at.x, at.y, at.z);
    if (had == id) return false;
    had = id;
    bs_set_turf(byond_, at.x, at.y, at.z, id);
    worldChanged_ |= at.x > maxX_ || at.y > maxY_;
    maxX_ = std::max(maxX_, at.x);
    maxY_ = std::max(maxY_, at.y);
    return true;
}

void Player::worldInfo() {
    if (!std::exchange(worldChanged_, false)) return;
    bs_world w{};
    w.max_x = maxX_, w.max_y = maxY_, w.view_w = viewW_, w.view_h = viewH_;
    w.icon_size = iconSize_;
    w.tick_ms = 1000.f / float(tickRate_);
    w.name = name_.c_str();
    w.dmf = dmf_.c_str();
    bs_set_world(byond_, &w);
}

namespace {
// `icon`: the server's number of the file it needs, 0 = none. Its strings are v's.
bs_filter filterOf(const Value& v, int& icon) {
    static const std::map<std::string_view, int> kTypes = {
        {"Blur", 1},         {"Outline", 2}, {"DropShadow", 3}, {"MotionBlur", 4}, {"Wave", 5},
        {"Ripple", 6},       {"Alpha", 7},   {"Displace", 8},   {"Color", 9},      {"RadialBlur", 10},
        {"AngularBlur", 11}, {"Layer", 13},  {"Bloom", 14}};
    constexpr std::string_view kPrefix = "OpenDreamShared.Dream.DreamFilter";
    bs_filter f{};
    f.icon = BS_NO_ICON, f.render_source = "";
    if (!v || !v.type->open.starts_with(kPrefix)) return f;
    const auto type = kTypes.find(std::string_view(v.type->open).substr(kPrefix.size()));
    if (type == kTypes.end()) return f;
    f.type = type->second;
    auto number = [&](const char* name) { return float(v[name].f + double(v[name].i)); };
    f.size = number("Size"), f.x = number("X"), f.y = number("Y"), f.offset = number(f.type == 6 ? "Radius" : "Offset");
    f.repeat = number("Repeat"), f.falloff = number("Falloff"), f.blend = int32_t(number("BlendMode"));
    f.flags = uint32_t(int32_t(number(f.type == 9 ? "Space" : "Flags")));
    f.render_source = v["RenderSource"].s.c_str();
    icon = int(v["Icon"].i);
    const Value& color = v[f.type == 14 ? "Threshold" : "Color"];
    auto byte = [](double x) { return uint32_t(std::clamp(x, 0., 255.) + .5); };
    if (color["R"]) {
        f.rgba = byte(color["R"].f * 255) | byte(color["G"].f * 255) << 8 | byte(color["B"].f * 255) << 16 |
                 byte(f.type == 14 ? number("Alpha") : color["A"].f * 255) << 24;
        for (int i = 0; i < 4; i++) f.matrix[i * 5] = 1;
    } else {
        for (int i = 0; i < 20; i++) {
            const char cell[] = {'c', char('1' + i / 4), char('1' + i % 4), 0};
            f.matrix[i] = float(color[cell].f);
        }
    }
    return f;
}
}  // namespace

void Player::look(uint32_t id) {
    if (looks_.count(id)) return;
    const Look* found = world_->find(id);
    if (!found || !dressing_.insert(id).second) return;
    const Look& a = *found;
    for (uint32_t part : a.overlays) look(part);
    for (uint32_t part : a.underlays) look(part);
    dressing_.erase(id);
    looks_.insert(id);

    bs_look l{};
    l.icon = BS_NO_ICON;
    if (a.icon >= 0) {
        if (auto it = files_.find(a.icon); it != files_.end()) {
            l.icon = it->second;
        } else {
            l.icon_missing = 1;
            waiting_[a.icon].push_back(id);
        }
    }
    std::vector<bs_filter> filters;
    for (const Value& v : a.filters) {
        int needs = 0;
        bs_filter f = filterOf(v, needs);
        if (needs) {
            const auto it = files_.find(needs);
            if (it == files_.end()) {
                waiting_[needs].push_back(id);
                if (asked_.insert(needs).second) request(needs);
                continue;
            }
            f.icon = it->second;
        }
        if (f.type) filters.push_back(f);
    }
    std::vector<uint32_t> verbs(a.verbs.begin(), a.verbs.end()), vis;
    std::vector<int32_t> visTurfs;
    for (const auto& at : a.visTurfs) visTurfs.insert(visTurfs.end(), at.begin(), at.end());
    for (int v : a.visContents)
        if (v) vis.push_back(uint32_t(v));
    l.name = a.name.c_str(), l.icon_state = a.iconState.c_str(), l.maptext = a.maptext.c_str();
    l.render_source = a.renderSource.c_str(), l.render_target = a.renderTarget.c_str();
    l.dir = a.dir, l.inherits_dir = a.inheritsDir;
    l.pixel_x = a.pixelX, l.pixel_y = a.pixelY, l.pixel_w = a.pixelW, l.pixel_z = a.pixelZ;
    l.plane = a.plane, l.blend = a.blend, l.invisibility = a.invisibility;
    l.opaque = a.opacity, l.mouse_opacity = a.mouseOpacity;
    l.maptext_w = a.maptextW, l.maptext_h = a.maptextH, l.maptext_x = a.maptextX, l.maptext_y = a.maptextY;
    l.flags = uint32_t(a.appearanceFlags);
    l.rgba = uint32_t(a.color[0]) | uint32_t(a.color[1]) << 8 | uint32_t(a.color[2]) << 16 | uint32_t(a.alpha) << 24;
    l.layer = a.layer, l.glide_size = a.glide;
    for (int i = 0; i < 6; i++)
        l.transform[i] = a.transform[size_t(i < 3 ? i * 2 : (i - 3) * 2 + 1)];  // a d b e c f there
    if (a.matrix.size() == 20) {
        bool plain = true;
        for (size_t i = 0; i < 20; i++) {
            l.color_matrix[i] = a.matrix[i];
            plain &= a.matrix[i] == (i < 16 && i % 5 == 0 ? 1.f : 0.f);
        }
        l.has_color_matrix = !plain;
    }
    l.overlays = a.overlays.data(), l.overlay_count = int32_t(a.overlays.size());
    l.underlays = a.underlays.data(), l.underlay_count = int32_t(a.underlays.size());
    l.verbs = verbs.data(), l.verb_count = int32_t(verbs.size());
    l.vis = vis.data(), l.vis_count = int32_t(vis.size());
    l.vis_turfs = visTurfs.data(), l.vis_turf_count = int32_t(a.visTurfs.size());
    l.vis_flags = a.visFlags, l.override = a.override;
    l.filters = filters.data(), l.filter_count = int32_t(filters.size());
    bs_set_hover(byond_, id, a.mouseEvents & 24, a.mouseEvents & 32);  // AtomMouseEvents: Enter and Exit, Move
    bs_set_look(byond_, id, &l);
}

// Asks the server for the icons of what the player sees
void Player::fetch() {
    uint32_t ids[256];
    int n;
    do {
        n = bs_wanted(byond_, ids, 256);
        for (int i = 0; i < n; i++)
            if (const Look* l = world_->find(ids[i]); l && l->icon >= 0 && asked_.insert(l->icon).second)
                request(l->icon);
    } while (n == 256);
}

}  // namespace robust
