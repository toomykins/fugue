#include "play.h"

#include <algorithm>
#include <bit>

#include "model/browsing.h"
#include "model/prompt.h"
#include "model/statpanel.h"
#include "net/textmacro.h"

using namespace fugue;

namespace play {
namespace {
constexpr uint32_t kOwnQuestion = 0x80000000;

int64_t steadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The parameters of a filter lie in the order of their mask bits.
Filter filterOf(const proto::Appearance::Filter& f, const model::World& w) {
    Filter o{.type = f.type, .source = f.str};
    size_t at = 0;
    auto take = [&](size_t n) {
        uint32_t v = 0;
        for (size_t i = 0; i < n && at < f.params.size(); i++) v |= uint32_t(f.params[at++]) << (8 * i);
        return v;
    };
    auto number = [&] { return std::bit_cast<float>(take(4)); };
    for (uint32_t bit = 1; bit <= 0x4000; bit <<= 1) {
        if (!(f.paramMask & bit)) continue;
        switch (bit) {
            case 0x01: o.size = number(); break;
            case 0x02: o.rgba = take(4); break;
            case 0x04: o.x = number(); break;
            case 0x08: o.y = number(); break;
            case 0x10: o.offset = number(); break;
            case 0x20: o.flags = take(2); break;
            case 0x40: o.repeat = number(); break;
            case 0x100:
                if (const uint32_t n = take(4); n < w.resources.size() && n != 0xffff) o.icon = w.resources[n].first;
                break;
            case 0x200: at += f.str.size() + 1; break;
            case 0x400:
                for (float& v : o.matrix) v = number();
                break;
            case 0x800: o.falloff = number(); break;
            case 0x1000: take(4); break;
            case 0x2000:
            case 0x4000: take(1); break;
        }
    }
    return o;
}
}  // namespace

// ---- the connection ----

std::unique_ptr<Fugue> Fugue::join(uint16_t port, const std::string& dir, std::string& error, Measure measure) {
    std::unique_ptr<Fugue> f(new Fugue(port, dir, std::move(measure)));
    error = f->net_.connectAndLogin();
    if (!error.empty()) f.reset();
    return f;
}

Fugue::Fugue(uint16_t port, const std::string& dir, Measure measure)
    : net_({.port = port, .stateDir = dir, .rscDir = dir, .humanPacing = false}),
      uploads_([this](uint16_t type, const Bytes& body) { return net_.sendInput(type, body); }) {
    net_.setObserver([this](uint16_t type, ByteSpan body) { frame(type, body); });
    net_.setResourceObserver([this](uint32_t id, const std::string& name, ByteSpan data) {
        model_.noteResource(id, data, name);
        files_.insert(id);
    });
    net_.resources().setSaver([this](uint32_t id, const std::string& name, Bytes data) {
        events_.push_back({.kind = Event::SaveFile, .id = id, .name = name, .data = std::move(data)});
    });
    if (measure) net_.setTextMeasure(std::move(measure));
    net_.setManualPrompts(true);
    net_.setWingetHandler([this](ByteSpan body) { winget(body); });
    net_.setPumpHook([this] { pump(); });
}

Fugue::~Fugue() { net_.close(); }

void Fugue::frame(uint16_t type, ByteSpan body) {
    frames_++;
    if (type == S2C::Resource) return;
    input_.setWideVerbIds(net_.wideVerbIds());
    model_.setWideVerbIds(net_.wideVerbIds());
    model_.setIngestClockNs(steadyNs());
    input_.onFrame(type, body);
    model_.ingest(type, body);
    noteUi(type, body);
    noteEffect(type, body);
}

void Fugue::pump() {
    using Step = PromptFlow::Step;
    for (Step& s : prompts_.pump(PromptFlow::Clock::now())) {
        if (s.kind == Step::Send) {
            net_.sendInput(s.type, s.body);
        } else if (s.kind == Step::VerbArgGaveUp && asked_.count(s.id)) {
            show(s.id, {});
        } else if (s.kind == Step::Show) {
            const model::Prompt& p = *s.prompt;
            const bool alert = p.kind == model::Prompt::Alert;
            events_.push_back({.kind = alert ? Event::Alert : Event::Input,
                               .id = p.id,
                               .types = p.typeMask,
                               .title = p.title,
                               .text = p.message,
                               .value = p.def,
                               .choices = alert ? p.buttons : p.choices,
                               .list = p.inList});
        }
    }
    auto due = resync_.poll(model_.worldMut(), steadyNs());
    for (auto& f : gc_.step(model_)) due.push_back(std::move(f));
    for (const auto& f : due) net_.sendInput(f.type, f.body);
}

void Fugue::run(int ms) {
    const int64_t until = steadyNs() + 20'000'000;
    uint64_t before;
    do {
        before = frames_;
        net_.run(std::chrono::milliseconds(ms));
    } while (frames_ != before && steadyNs() < until && !net_.stats().serverClosed);
    finishResolved();
}

// ---- what is seen ----

Look Fugue::look(uint32_t appid) const {
    const auto it = world().appearances.find(appid);
    if (it == world().appearances.end()) return {};
    const proto::Appearance& a = it->second.fields;
    Look l{.name = a.name,
           .state = a.iconState,
           .screenLoc = a.screenLoc,
           .overlays = a.overlays,
           .pixelX = a.pixelX,
           .pixelY = a.pixelY,
           .instead = (a.appearanceFlags & 0x40000) != 0,
           .ownDir = a.appearanceFlags & 0x20000 ? a.dir : 0,
           .layer = std::bit_cast<float>(a.layerBits)};
    if (a.iconResID < world().resources.size()) l.icon = world().resources[a.iconResID].first;
    if (a.hasColor)
        l.rgba =
            uint32_t(a.color[0]) | uint32_t(a.color[1]) << 8 | uint32_t(a.color[2]) << 16 | uint32_t(a.color[3]) << 24;
    if (a.hasTransform)
        for (size_t i = 0; i < 6; i++) l.transform[i] = std::bit_cast<float>(a.transformBits[i]);
    for (const auto& v : a.vars)
        if (v.bit == 0x2000)
            for (size_t i = 0; i < v.data.size(); i++) l.visFlags |= int(v.data[i]) << (8 * i);
    for (const auto& f : a.filters) l.filters.push_back(filterOf(f, world()));
    return l;
}

Look Fugue::tile(int x, int y, int z) const {
    const auto it = world().tiles.find({uint16_t(x - 1), uint16_t(y - 1), uint16_t(z - 1)});
    return it == world().tiles.end() ? Look{} : look(it->second);
}

std::vector<Atom> Fugue::atoms() const {
    std::vector<Atom> out;
    for (const auto& [key, a] : world().atoms)
        if (a.hasPos && a.x && !world().resync.freed.count(key))
            out.push_back({key, a.x, a.y, a.dir, a.pixelX, a.pixelY, look(a.appid), a.z + 1});
    return out;
}

Atom Fugue::atom(const std::string& name) const {
    for (Atom& a : atoms())
        if (a.key != self() && a.look.name == name) return a;
    return {};
}

Atom Fugue::me() const {
    for (Atom& a : atoms())
        if (a.key == self()) return a;
    return {};
}

std::map<uint32_t, Image> Fugue::images() const {
    const model::World& w = world();
    std::map<uint32_t, Image> out;
    for (const auto& [id, i] : w.imageInstances)
        if (i.locKind == 7) {
            if (w.imageTurfCurrent(id, i.identity, i.turfCell))
                out[id] = {.x = i.turfCell[0] + 1, .y = i.turfCell[1] + 1, .look = look(i.appid)};
        } else if (w.imageTargetCurrent(id, i.identity, i.target, i.targetIdentity)) {
            out[id] = {.key = i.target, .look = look(i.appid)};
        }
    return out;
}

std::vector<uint32_t> Fugue::held(const Spot& by) const {
    using model::VisContents;
    const auto& lists = world().vis.lists;
    const auto it = lists.find(
        by.over == Spot::Turf ? VisContents::turf(uint16_t(by.x - 1), uint16_t(by.y - 1), world().viewZ) : by.key);
    std::vector<uint32_t> out;
    if (it != lists.end())
        for (const auto& m : it->second.members)
            if (VisContents::movable(m.reference) && m.childIdentity) out.push_back(VisContents::atom(m.reference));
    return out;
}

std::vector<std::array<int, 3>> Fugue::turfsHeld(uint32_t by) const {
    std::vector<std::array<int, 3>> out;
    const auto it = world().vis.lists.find(by);
    const int w = world().bounds.maxX, h = world().bounds.maxY;
    if (it != world().vis.lists.end())
        for (const auto& m : it->second.members)
            if (const int cell = int(m.reference.ref); m.reference.kind == 1)
                out.push_back({cell % w + 1, cell / w % h + 1, cell / (w * h) + 1});
    return out;
}

std::map<uint32_t, Look> Fugue::screen() const {
    std::map<uint32_t, Look> out;
    for (const auto& [key, r] : world().hud) out[key] = look(r.appid);
    return out;
}

bool Fugue::carries(const std::string& name, bool onScreen) const {
    return std::ranges::any_of(world().usrContents, [&](const auto& c) {
        return look(c.second).name == name && onScreen == (world().hud.count(c.first) > 0);
    });
}

// ---- the mouse ----

enc::ClickCmd Fugue::mouse(const Spot& on, const Mouse& m) const {
    enc::ClickCmd c;
    c.over = on.over == Spot::Nothing ? enc::nullRef()
             : on.over == Spot::Turf  ? enc::turfRef(on.x, on.y)
             : on.key & kMob          ? enc::mobRef(on.key & ~kMob)
                                      : enc::objRef(on.key);
    if (on.x > 0 && on.y > 0) c.loc = enc::turfRef(on.x, on.y);
    c.iconX = m.iconX, c.iconY = m.iconY;
    c.screenX = m.screenX, c.screenY = m.screenY, c.screenPX = m.screenPX, c.screenPY = m.screenPY;
    c.screenTileSize = model::iconSizeOf(world());
    c.button = m.middle ? "middle" : "left";
    c.mods = {m.ctrl, m.shift, false};
    return c;
}

void Fugue::sendMouse(Bytes b) { net_.sendInput(C2S::Command, enc::mouseWireBody(std::move(b), net_.wideVerbIds())); }

bool Fugue::move(int dir) {
    const net::FrameOut f = net::stockMoveFrame(dir);
    return net_.sendInput(f.type, f.body);
}

void Fugue::click(const Spot& on, const Mouse& m, int what) {
    auto hooks = input_.hooks();
    hooks.down &= (what & Press) != 0;
    hooks.up &= (what & Release) != 0;
    hooks.click &= (what & Click) != 0;
    for (Bytes& b : enc::clickSequence(mouse(on, m), hooks)) sendMouse(std::move(b));
}

void Fugue::doubleClick(const Spot& on, const Mouse& m) {
    click(on, m);
    if (!input_.hooks().dblClick) return click(on, m);
    auto c = mouse(on, m);
    c.sub = enc::kMouseDblClick;
    sendMouse(enc::encodeMouseCmd(c));
}

void Fugue::drag(const Spot& from, const Spot& over, const Mouse& m, bool drop) {
    const auto hooks = input_.hooks();
    if (drop ? !hooks.drop : !hooks.drag) return;
    const auto a = mouse(from, m), b = mouse(over, m);
    enc::DragCmd d;
    d.drop = drop;
    d.src = a.over, d.srcLoc = a.loc;
    d.over = b.over, d.overLoc = b.loc;
    d.overLocBlank = over.over == Spot::Nothing;
    d.params = enc::clickParams(b);
    // Only a drop says where on an icon it is when there is none
    if (!drop && d.overLocBlank) d.params.erase(0, std::min(d.params.find(b.button + "=1"), d.params.size()));
    sendMouse(enc::encodeDragCmd(d));
}

// As the game window: the pointer comes and goes where a look asks for that, and moves where one asks for that.
void Fugue::hover(const Spot& on, const Mouse& m) {
    constexpr uint32_t kOver = 0x800, kMove = 0x80000;
    const model::World& w = world();
    uint32_t appid = 0, flags = 0;
    if (on.over == Spot::Turf) {
        if (auto t = w.tiles.find({uint16_t(on.x - 1), uint16_t(on.y - 1), w.viewZ}); t != w.tiles.end())
            appid = t->second;
    } else if (on.over == Spot::Atom) {
        if (auto a = w.atoms.find(on.key); a != w.atoms.end()) appid = a->second.appid;
    }
    if (auto a = w.appearances.find(appid); a != w.appearances.end()) flags = a->second.fields.appearanceFlags;
    const bool same = on.over == hovered_.over && on.key == hovered_.key && on.x == hovered_.x && on.y == hovered_.y;
    if (same ? flags & kMove : (flags | hoveredFlags_) & kOver) {
        const auto c = mouse(on, m);
        auto params = enc::hoverParams(c);
        if (on.over == Spot::Nothing) params.erase(0, params.find("screen-loc="));
        sendMouse(enc::encodeHover(c.over, c.loc, "mapwindow.map", params));
    }
    hovered_ = on, hoveredFlags_ = flags;
}

void Fugue::wheel(const Spot& on, const Mouse& m, int notches) {
    if (!input_.clientWheel()) return;
    const auto c = mouse(on, m);
    enc::WheelCmd w;
    w.over = c.over, w.dy = float(120 * notches), w.params = enc::hoverParams(c);
    sendMouse(enc::encodeWheelCmd(w));
}

void Fugue::topic(const std::string& href) { net_.sendInput(C2S::Topic, enc::encodeTopic(href)); }

// ---- verbs ----

Fugue::Candidates Fugue::candidates(const std::vector<model::VerbSrcCandidate>& in) const {
    Candidates out;
    for (const auto& c : in) {
        const bool own = c.src.kind == enc::kVerbSrcClient ||
                         (c.src.kind == enc::kVerbSrcMob && world().haveSelf && c.src.ref == world().selfRef);
        out.push_back({{c.src.kind, c.src.ref}, c.name, !own, std::nullopt, c.rank.dist, c.rank.cell, c.rank.carried});
    }
    return out;
}

net::InputModel::ArgResolver Fugue::arguments() const {
    return [this](const net::VerbArgSpec& a) -> std::optional<Candidates> {
        const model::VerbArgSpec spec{a.typeMask, a.filter, a.filterKind};
        if (!model::argResolvesLocally(spec)) return std::nullopt;
        return candidates(model::verbArgCandidates(world(), spec));
    };
}

net::CommandResult Fugue::parse(const std::string& line, bool dialogs) const {
    const auto on = [&](uint32_t id) { return candidates(model::verbSrcCandidates(world(), id, true)); };
    return input_.verbCommand(line, world().haveSelf, on, arguments(), dialogs);
}

bool Fugue::command(const std::string& line) { return finish(parse(line, false), false); }
void Fugue::menu(const std::string& verb) { finish(parse(verb, true), true); }

bool Fugue::finish(const net::CommandResult& r, bool ask) {
    if (r.resolve) {
        resolving_.push_back(*r.resolve);
        return net_.sendInput(C2S::ListResolve, net::encodeVerbExpansionRequest(r.resolve->at, r.resolve->text));
    }
    if (r.missing && ask) return this->ask(*r.missing), true;
    if (r.missing || r.srcChoice || r.frames.empty()) return false;
    return std::ranges::all_of(r.frames, [this](const auto& f) { return net_.sendInput(f.type, f.body); });
}

void Fugue::ask(const net::MissingArg& m) {
    const uint32_t id = nextAsked_++;
    const net::ArgPrompt how = net::argPrompt(m);
    asked_[id] = m;
    if (how.kind == net::ArgPrompt::List && !m.atoms)
        prompts_.askVerbArg(id, C2S::VerbExpansion, net::encodeVerbExpansionRequest(m), PromptFlow::Clock::now());
    else
        show(id, how.choices);
}

void Fugue::show(uint32_t id, const std::vector<std::string>& choices) {
    const net::ArgPrompt how = net::argPrompt(asked_.at(id));
    events_.push_back({.kind = Event::Input,
                       .id = id,
                       .title = how.title,
                       .text = how.message,
                       .choices = choices,
                       .list = !choices.empty()});
}

void Fugue::finishResolved() {
    uint8_t kind;
    uint32_t value;
    while (input_.takeListReply(kind, value)) {
        if (resolving_.empty()) continue;
        const auto pick = std::move(resolving_.front());
        resolving_.pop_front();
        if (const uint32_t* id = std::get_if<uint32_t>(&pick)) {
            const model::PromptReply r = model::PromptBook::resolvedInput(*id, kind, value);
            net_.sendInput(r.type, r.body);
        } else {
            finish(net::InputModel::completeResolve(std::get<net::ListResolve>(pick), kind, value, world().haveSelf,
                                                    arguments()),
                   true);
        }
    }
}

std::vector<model::VerbDef> Fugue::verbs() const {
    std::vector<uint32_t> ids;
    std::vector<model::VerbDef> out;
    if (!model::verbScope(world(), ids)) return out;
    for (uint32_t id : ids)
        if (const auto v = world().verbById.find(id); v != world().verbById.end())
            out.push_back(model::verbDefOf(v->second));
    return out;
}

// ---- what the world asks and tells ----

std::optional<std::string> Fugue::chat() {
    const model::World& w = world();
    const uint64_t oldest = w.chatTotal - w.chatHtml.size();
    chat_ = std::max(chat_, oldest);
    if (chat_ == w.chatTotal) return {};
    return w.chatHtml[size_t(chat_++ - oldest)];
}

bool Fugue::arrived(uint32_t ordinal) {
    const auto& list = world().resources;
    if (ordinal >= list.size()) return false;
    if (files_.count(list[ordinal].first)) return true;
    net_.resources().prioritize({list[ordinal].first});
    return false;
}

void Fugue::winget(ByteSpan b) {  // [control\0][property\0][id u32][winexists u8, may be missing]
    const std::string_view all(reinterpret_cast<const char*>(b.data()), b.size());
    const size_t a = all.find('\0'), z = a == all.npos ? a : all.find('\0', a + 1);
    if (z == all.npos || b.size() < z + 5) return;
    Event e{.kind = b.size() > z + 5 && b[z + 5] ? Event::Winexists : Event::Winget,
            .value = std::string(all.substr(a + 1, z - a - 1)),
            .name = std::string(all.substr(0, a))};
    for (size_t i = 0; i < 4; i++) e.id |= uint32_t(b[z + 1 + i]) << (8 * i);
    events_.push_back(std::move(e));
}

void Fugue::noteUi(uint16_t type, ByteSpan body) {
    uploads_.onFrame(type, body);
    const PromptFlow::Step prompt = prompts_.onFrame(type, body);
    if (prompt.kind == PromptFlow::Step::VerbArgChoices) {
        std::vector<std::string> choices;
        if (asked_.count(prompt.id) && model::parseExpansionReply(body, choices) && !choices.empty())
            show(prompt.id, choices);
    } else if (type == S2C::Browse) {
        model::BrowseFrame f;
        if (!model::parseBrowseFrame(body, f) || f.close) return;
        const model::BrowseParams p = model::parseBrowseParams(f.params);
        events_.push_back({.kind = Event::Page, .text = f.html, .name = p.window, .w = p.w});
    } else if (type == S2C::BrowseRsc) {
        for (auto& r : model::parseBrowseRscFrame(body))
            events_.push_back({.kind = Event::PageFile, .id = r.ordinal, .name = r.name});
    } else if (type == S2C::Output) {
        model::OutputFrame f;
        model::PageCall call;
        if (model::parseOutputFrame(body, f) && model::parsePageCall(f.control, f.value, call, true))
            events_.push_back({.kind = Event::Output, .value = f.value, .name = call.target + ":" + call.fn});
    } else if (type == S2C::Link) {
        model::LinkFrame f;
        if (model::parseLinkFrame(body, f) && f.kind == model::LinkFrame::External)
            events_.push_back({.kind = Event::Link, .value = f.url});
    } else if (type == S2C::Winset) {
        const auto m = proto::decodeWinset(body);
        events_.push_back({.kind = Event::Winset, .value = m.props, .name = m.control});
    }
}

// In order, so that a page comes after its files are here.
std::optional<Event> Fugue::event() {
    if (events_.empty()) return {};
    Event& next = events_.front();
    if (next.kind == Event::PageFile &&
        (!arrived(next.id) || !net_.resources().readStored(world().resources[next.id].first, next.data)))
        return {};
    Event e = std::move(next);
    events_.pop_front();
    return e;
}

void Fugue::answer(const Event& e, const std::optional<std::string>& value) {
    if (e.kind == Event::Winget || e.kind == Event::Winexists) {
        net_.replyWinget(e.id, value.value_or(""));
    } else if (e.kind == Event::Input && e.id >= kOwnQuestion) {
        const auto found = asked_.extract(e.id);
        if (!found || !value) return;
        const net::MissingArg& m = found.mapped();
        finish(net::InputModel::completeArg(m, m.atoms || !e.list ? *value : net::listPickText(*value),
                                            world().haveSelf, arguments()),
               true);
    } else {
        auto& book = prompts_.book;
        const model::PromptReply r = e.kind == Event::Alert ? book.answerAlert(e.id, value.value_or(""))
                                     : value                ? book.answerInput(e.id, *value)
                                                            : book.cancel(e.id);
        if (!r.type) return;
        net_.sendInput(r.type, r.body);
        if (r.type == C2S::InputResolve) resolving_.push_back(e.id);
    }
}

void Fugue::answerFile(const Event& e, const std::string& name, Bytes data) {
    uploads_.add(name, std::move(data), world().resources, [this, id = e.id](uint32_t ordinal) {
        const model::PromptReply r = prompts_.book.answerFile(id, ordinal);
        if (r.type) net_.sendInput(r.type, r.body);
    });
}

void Fugue::noteEffect(uint16_t type, ByteSpan body) {
    if (type == S2C::Sound) {
        const proto::Sound m = proto::decodeSound(body);
        effects_.push_back({.kind = m.resID == 0xffff ? Effect::SoundStop : Effect::Sound,
                            .channel = m.marker & 0x10 ? m.channelWide : m.channel,
                            .repeat = m.repeat,
                            .volume = m.volume / 255.0,
                            .ordinal = m.resID});
    } else if (type == S2C::FlickState) {
        const proto::FlickState m = proto::decodeFlickState(body);
        const model::World& w = world();
        if (m.iconResIndex >= w.resources.size()) return;
        Effect e{.kind = Effect::Flick, .state = m.iconState};
        if (m.loc.kind == 1) {
            const uint32_t mx = uint32_t(w.bounds.maxX), my = uint32_t(w.bounds.maxY);
            if (!mx || !my) return;
            e.x = int(m.loc.ref % mx + 1), e.y = int(m.loc.ref / mx % my + 1);
        } else {
            e.key = m.loc.ref | (m.loc.kind == 0 ? kMob : 0);
            const auto a = w.atoms.find(e.key);
            if (a == w.atoms.end() || w.resync.freed.count(e.key) ||
                (a->second.key && m.loc.aux && a->second.key != m.loc.aux))
                return;
        }
        effects_.push_back(std::move(e));
    } else if (type == S2C::Animate) {
        const proto::Animate m = proto::decodeAnimate(body);
        if (m.kind == 2 || m.kind == 3 || m.kind == 13) noteAnimation(m);
    }
}

// The model has just taken the frame in, and has worked out when each of its steps starts.
void Fugue::noteAnimation(const proto::Animate& m) {
    const model::World& w = world();
    Effect e{.kind = m.kind == 13 ? Effect::AnimateImage : Effect::Animate, .key = m.ref | (m.kind == 3 ? kMob : 0)};
    const model::Atom::Chain* chain = nullptr;
    if (m.kind == 13) {
        if (const auto i = w.imageChains.find(m.ref); i != w.imageChains.end()) chain = &i->second;
    } else if (const auto a = w.atoms.find(e.key); a != w.atoms.end()) {
        chain = &a->second.chain;
    }
    if (!chain || chain->rejected || chain->steps.size() < m.steps.size()) return;
    const size_t first = chain->steps.size() - m.steps.size();
    e.replaces = first == 0;
    for (size_t i = first; i < chain->steps.size(); i++) {
        const auto& s = chain->steps[i];
        if (i && s.startNs) break;  // it opens a sequence that runs beside this one
        const double wait = s.startNs ? double(s.startNs - model_.ingestClockNs()) / 1e6 : 0;
        e.steps.push_back({s.from, s.to, double(std::bit_cast<float>(s.timeBits)) * double(chain->tickNs) / 1e6,
                           std::max(wait, 0.0), s.loop, s.easing});
    }
    if (e.steps.empty() && !m.steps.empty()) return;
    effects_.push_back(std::move(e));
}

std::optional<Effect> Fugue::effect() {
    // A sound that waits for its file holds up nothing else
    const auto it = std::ranges::find_if(
        effects_, [this](const Effect& e) { return e.kind != Effect::Sound || arrived(e.ordinal); });
    if (it == effects_.end()) return {};
    Effect e = std::move(*it);
    effects_.erase(it);
    return e;
}

// ---- the info panel ----

Tab Fugue::tab() const {
    Tab out{.selected = world().stat.selected};
    for (const auto& name : world().stat.tabs) out.names.push_back(net::plainText(name));
    for (const auto& line : world().stat.lines) {
        Tab::Row row{net::plainText(line.name), model::statText(world(), line), {}};
        enc::AtomRef ref;
        if (model::statRowRef(world(), model::statValueOf(line.value), ref) && ref.kind != enc::RefTurfId)
            row.atom = ref;
        out.rows.push_back(std::move(row));
    }
    return out;
}

bool Fugue::selectTab(int n) {
    model::StatTabSelect s;
    return model::selectStatTab(model_.worldMut(), n, s) &&
           net_.sendInput(C2S::StatTab, model::encodeStatTabBody(s.index, s.token, s.name));
}

void Fugue::clickRow(const enc::AtomRef& atom, const Mouse& m) {
    model::StatRowClick c;
    c.button = m.middle ? "middle" : "left";
    c.mods = {m.ctrl, m.shift, false};
    c.control = "infowindow.info";
    net_.sendInput(C2S::Command, model::statRowClickBody(world(), atom, c));
}

}  // namespace play
