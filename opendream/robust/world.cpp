#include "world.h"
#include <algorithm>
#include <cmath>

namespace robust {
namespace {

std::map<int64_t, std::string> names(Universe& u, std::string_view type) {
    std::map<int64_t, std::string> out;
    for (auto& [name, number] : u.enumValues(type)) out[number] = name;
    return out;
}

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(uint8_t(c)));
    return s;
}

int64_t id(const Value& entity) { return entity["Id"].i; }
Spot turfOf(const Value& reference) {
    return {int(reference["TurfX"].i), int(reference["TurfY"].i), int(reference["TurfZ"].i)};
}
double ms(const Value& span) { return double(span["_ticks"].i) / 10000; }

}  // namespace

World::World(Universe& u, Schema& s)
    : reader_(u, s),
      horizontal_(names(u, "OpenDreamShared.Dream.HorizontalAnchor")),
      vertical_(names(u, "OpenDreamShared.Dream.VerticalAnchor")),
      access_(names(u, "OpenDreamShared.Dream.VerbSystem+VerbAccessibility")) {}

const Look* World::find(int64_t look) const {
    auto it = complete_ && look > 0 ? looks_.find(uint32_t(look)) : looks_.end();
    return it == looks_.end() ? nullptr : &it->second;
}

Entity* World::entity(int64_t id) {
    auto it = entities.find(id);
    return it == entities.end() ? nullptr : &it->second;
}

void World::appearances(std::string data) {
    allChanged = true;
    for (auto& [id, l] : looks_) changedLooks.insert(id);
    looks_.clear();
    for (Look& l : reader_.read(data)) {
        changedLooks.insert(l.id);
        looks_[l.id] = std::move(l);
    }
    complete_ = true;
}

void World::remove(int64_t id) {
    if (auto it = entities.find(id); it != entities.end()) {
        allChanged |= !it->second.sprite;
        changedEntities.insert(id);
        entities.erase(it);
    }
    allChanged |= grids_.erase(id) > 0;
}

void World::hide(int64_t id, uint32_t tick) {
    Entity* e = entity(id);
    if (!e || e->seen > tick) return;
    e->away = true;
    changedEntities.insert(id);
}

bool World::state(const Value& v, uint32_t from, uint32_t to, const std::string& user, bool reliable) {
    if (to <= last_) return false;
    if (from > last_) {
        if (reliable) early_.push_back({from, to, v});
        return false;
    }
    apply(v, from, to, user);
    for (size_t i = 0; i < early_.size();) {
        if (early_[i].from > last_) {
            i++;
            continue;
        }
        const Early e = std::move(early_[i]);
        early_.erase(early_.begin() + ptrdiff_t(i));
        if (e.to > last_) apply(e.state, e.from, e.to, user);
        i = 0;
    }
    return true;
}

void World::apply(const Value& v, uint32_t from, uint32_t to, const std::string& user) {
    last_ = to;
    if (from == 0) {  // it names all there is
        std::set<int64_t> named;
        for (const Value& e : v["EntityStates"].items) named.insert(id(e["NetEntity"]));
        std::vector<int64_t> gone;
        for (auto& [key, e] : entities)
            if (!named.count(key)) gone.push_back(key);
        for (int64_t key : gone) remove(key);
    }
    for (const Value& p : v["PlayerStates"].items)
        if (p["Name"].s == user) eye = id(p["ControlledEntity"]);
    for (const Value& e : v["EntityStates"].items) {
        const int64_t key = id(e["NetEntity"]);
        Entity& mine = entities[key];
        mine.seen = to;
        mine.away = false;
        changedEntities.insert(key);
        const std::tuple was{mine.x, mine.y, mine.parent, mine.map};
        for (const Value& c : e["ComponentChanges"].items) component(key, mine, c["State"]);
        // Grids and maps have no sprite
        allChanged |= !mine.sprite && was != std::tuple{mine.x, mine.y, mine.parent, mine.map};
    }
    for (const Value& gone : v["EntityDeletions"].items) remove(id(gone));
    while (!leaving_.empty() && leaving_.begin()->first <= last_) {
        for (int64_t key : leaving_.begin()->second) hide(key, leaving_.begin()->first);
        leaving_.erase(leaving_.begin());
    }
    while (!events_.empty() && events_.front().first <= last_) {
        const Value e = std::move(events_.front().second);
        events_.pop_front();
        happen(e);
    }
}

void World::leave(BitReader& r) {
    const uint32_t tick = r.u32();
    auto& to = leaving_[tick];
    for (int32_t n = r.i32(); n > 0; n--) to.push_back(r.i32());
    if (tick > last_) return;
    for (int64_t key : to) hide(key, tick);
    leaving_.erase(tick);
}

void World::event(const Value& v, uint32_t tick) {
    if (tick <= last_)
        happen(v);
    else
        events_.emplace_back(tick, v);
}

std::string World::place(const Value& l) const {
    auto axis = [](const std::string& anchor, bool plain, int64_t tile, int64_t pixel) {
        std::string s = plain ? std::to_string(tile + 1) : anchor;
        if (!plain && tile != 0) s += (tile > 0 ? "+" : "") + std::to_string(tile);
        return pixel ? s + ":" + std::to_string(pixel) : s;
    };
    auto named = [](const std::map<int64_t, std::string>& names, int64_t n) {
        auto it = names.find(n);
        return it == names.end() ? std::string() : upper(it->second);
    };
    auto spot = [&](const Value& at) {
        const std::string h = named(horizontal_, at["HorizontalAnchor"].i),
                          v = named(vertical_, at["VerticalAnchor"].i);
        return axis(h, h == "WEST" || h.empty(), at["X"].i, at["PixelOffsetX"].i) + "," +
               axis(v, v == "SOUTH" || v.empty(), at["Y"].i, at["PixelOffsetY"].i);
    };
    const Value& control = l["MapControl"];
    const std::string first = spot(l);
    // What has no screen_loc is sent as one tile outside the view.
    if (!control && !l["Range"] && first == "0,0") return "";
    return (control ? control.s + ":" : "") + first + (l["Range"] ? " to " + spot(l["Range"]) : "");
}

void World::component(int64_t key, Entity& e, const Value& s) {
    if (s.is("OpenDreamShared.Rendering.SharedDMISpriteComponent+DMISpriteComponentState")) {
        e.sprite = true;
        e.look = s["AppearanceId"] ? s["AppearanceId"].i : -1;
        e.screen = s["ScreenLocation"] ? place(s["ScreenLocation"]) : "";
        for (const Value& call : s["Animations"].items) {
            if (uint32_t(call["Number"].i) <= e.lastAnimation) continue;  // a state repeats all that still play
            e.lastAnimation = uint32_t(call["Number"].i);
            animate(key, {}, call);
        }
    } else if (s.is("Robust.Shared.GameObjects.TransformComponentState") ||
               s.is("Robust.Shared.GameObjects.TransformComponentDeltaState")) {
        // A delta state has only what changed; the rest is null.
        if (const Value& at = s["LocalPosition"]) e.x = at.items.at(0).f, e.y = at.items.at(1).f;
        if (const Value& parent = s["ParentID"]) e.parent = id(parent);
    } else if (s.is("OpenDreamShared.Rendering.DreamMobSightComponentState")) {
        e.mob = true;
        e.sight = int(s["Sight"].i);
        e.seeInvisible = int(s["SeeInvisibility"].i);
    } else if (s.is("Robust.Shared.Map.Components.MapComponentState")) {
        e.map = int(s["MapId"]["Value"].i);
    } else if (s.is("Robust.Shared.Map.Components.MapGridComponentState")) {
        allChanged |= !grids_.count(key);
        Grid& g = grids_[key];
        g.size = std::max(1, int(s["ChunkSize"].i));
        std::set<std::pair<int, int>> have;
        for (const Value& kv : s["FullGridData"].items) {
            const int cx = int(kv["key"]["X"].i), cy = int(kv["key"]["Y"].i);
            have.insert({cx, cy});
            chunk(key, g, cx, cy, kv["value"]["TileData"]);
        }
        std::erase_if(g.chunks, [&](auto& c) { return !have.count(c.first); });
    } else if (s.is("Robust.Shared.Map.Components.MapGridComponentDeltaState")) {
        allChanged |= !grids_.count(key);
        Grid& g = grids_[key];
        g.size = std::max(1, int(s["ChunkSize"].i));
        for (const Value& kv : s["ChunkData"].items) {
            chunk(key, g, int(kv["key"]["X"].i), int(kv["key"]["Y"].i), kv["value"]["TileData"]);
        }
    }
}

void World::chunk(int64_t grid, Grid& g, int cx, int cy, const Value& tiles) {
    if (!tiles) {
        g.chunks.erase({cx, cy});
        return;
    }
    auto& old = g.chunks[{cx, cy}];
    old.resize(tiles.tiles());
    const int z = origin(grid).z;
    for (size_t n = 0; n < old.size(); n++) {
        const uint32_t look = uint32_t(tiles.tile(n));
        if (look == old[n]) continue;
        old[n] = look;
        if (look) changedTurfs.push_back({{cx * g.size + int(n) / g.size, cy * g.size + int(n) % g.size, z}, look});
    }
}

Spot World::origin(int64_t grid) const {
    double x = 0, y = 0;
    for (int depth = 0; depth < 64; depth++) {
        auto it = entities.find(grid);
        if (it == entities.end()) break;
        x += it->second.x, y += it->second.y;
        if (it->second.map) return {int(std::lrint(x)), int(std::lrint(y)), it->second.map};
        grid = it->second.parent;
    }
    return {};
}

std::optional<World::Place> World::place(int64_t key) const {
    bool inside = false;
    for (int depth = 0; depth < 64; depth++) {
        auto it = entities.find(key);
        if (it == entities.end() || it->second.away) return {};
        const Entity& e = it->second;
        if (grids_.count(e.parent)) {
            const Spot o = origin(e.parent);
            if (!o.z) return {};
            return Place{{int(std::lrint(e.x + o.x)), int(std::lrint(e.y + o.y)), o.z}, key, inside};
        }
        key = e.parent;
        inside = true;
    }
    return {};
}

uint32_t World::turf(const Spot& at) const {
    if (at.x < 0 || at.y < 0) return 0;
    for (auto& [key, g] : grids_) {
        const auto c = g.chunks.find({at.x / g.size, at.y / g.size});
        const size_t n = size_t(at.x % g.size) * size_t(g.size) + size_t(at.y % g.size);
        if (c != g.chunks.end() && n < c->second.size() && c->second[n] && origin(key).z == at.z) return c->second[n];
    }
    return 0;
}

std::vector<std::pair<Spot, uint32_t>> World::level(int z) const {
    std::vector<std::pair<Spot, uint32_t>> out;
    for (auto& [key, g] : grids_) {
        if (origin(key).z != z) continue;
        for (auto& [at, tiles] : g.chunks)
            for (size_t n = 0; n < tiles.size(); n++)
                if (tiles[n])
                    out.push_back(
                        {{at.first * g.size + int(n) / g.size, at.second * g.size + int(n) % g.size, z}, tiles[n]});
    }
    return out;
}

void World::addVerb(int id, const Value& v) {
    Verb& to = verbs[id] = {};
    to.name = withoutMacros(v["Name"].s);
    to.category = v["Category"].s;
    to.hidden = v["HiddenAttribute"].i;
    to.popup = v["ShowInPopupAttribute"].i;
    to.range = int(v["Range"].i);
    if (auto it = access_.find(v["Accessibility"].i); it != access_.end()) to.access = it->second;
    for (const Value& a : v["Arguments"].items) {
        to.types.push_back(int(a["Types"].i));
        to.listed.push_back(a["List"].i != 0);
    }
    freshVerbs.insert(id);
}

void World::animate(int64_t entity, std::optional<Spot> turf, const Value& c) {
    Animation a{.entity = entity, .turf = turf};
    // One that began before we knew of it starts now
    a.from = uint32_t(c["StartAppearanceId"].i);
    a.to = uint32_t(c["EndAppearanceId"].i);
    a.ms = ms(c["Duration"]);
    a.delayMs = std::max(0.0, ms(c["Delay"]));
    a.easing = int(c["Easing"].i);
    a.loop = int(c["Loop"].i);
    a.flags = int(c["Flags"].i);
    a.chained = c["Chained"].i;
    animations.push_back(a);
}

void World::happen(const Value& v) {
    if (v.is("OpenDreamShared.Rendering.SharedAppearanceSystem+NewAppearancesEvent")) {
        for (Look& l : reader_.read(v["Data"].s)) {
            changedLooks.insert(l.id);
            looks_[l.id] = std::move(l);
        }
    } else if (v.is("OpenDreamShared.Rendering.SharedAppearanceSystem+RemoveAppearancesEvent")) {
        for (const Value& gone : v["Appearances"].items) {
            looks_.erase(uint32_t(gone.i));
            changedLooks.insert(uint32_t(gone.i));
        }
    } else if (v.is("OpenDreamShared.Rendering.ClientMobEvent")) {
        mob_ = id(v["Mob"]);
    } else if (v.is("OpenDreamShared.Rendering.SharedAppearanceSystem+AnimationEvent")) {
        if (!id(v["Entity"]) && !v["TurfId"]) return;
        Animation a{.entity = id(v["Entity"])};
        a.to = uint32_t(v["TargetAppearanceId"].i);
        a.ms = ms(v["Duration"]);
        a.delayMs = double(v["Delay"].i) * 100;
        a.easing = int(v["Easing"].i);
        a.loop = int(v["Loop"].i);
        a.flags = int(v["Flags"].i);
        a.chained = v["ChainAnim"].i;
        animations.push_back(a);
    } else if (v.is("OpenDreamShared.Rendering.SharedAppearanceSystem+TurfAnimationEvent")) {
        animate(0, turfOf(v["Turf"]), v["Call"]);
    } else if (v.is("OpenDreamShared.Rendering.SharedAppearanceSystem+FlickEvent")) {
        const Value& on = v["ClientRef"];
        flicks.push_back({on["Type"].i == 1, id(on["Entity"]), turfOf(on), int(v["IconId"].i), v["IconState"].s});
    } else if (v.is("OpenDreamShared.Dream.VerbSystem+VerbChoicesEvent") ||
               v.is("OpenDreamShared.Dream.VerbSystem+InvalidVerbArgumentEvent")) {
        replies.push_back(v);
    } else if (v.is("OpenDreamShared.Dream.VerbSystem+AllVerbsEvent")) {
        int n = 0;
        for (const Value& verb : v["Verbs"].items) addVerb(n++, verb);
    } else if (v.is("OpenDreamShared.Dream.VerbSystem+RegisterVerbEvent")) {
        addVerb(int(v["VerbId"].i), v["VerbInfo"]);
    } else if (v.is("OpenDreamShared.Dream.VerbSystem+UpdateClientVerbsEvent")) {
        mine.clear();
        for (const Value& verb : v["VerbIds"].items) mine.push_back(int(verb.i));
        mineChanged = true;
    } else if (v.is("OpenDreamShared.Rendering.SharedScreenOverlaySystem+AddScreenObjectEvent")) {
        const int64_t o = id(v["ScreenObject"]);
        if (std::ranges::find(screen, o) == screen.end()) screen.push_back(o);
    } else if (v.is("OpenDreamShared.Rendering.SharedScreenOverlaySystem+RemoveScreenObjectEvent")) {
        std::erase(screen, id(v["ScreenObject"]));
    } else if (v.is("OpenDreamShared.Rendering.SharedClientImagesSystem+AddClientImageEvent")) {
        ImageOn on{.entity = id(v["AttachedEntity"])};
        const auto& at = v["TurfCoords"].items;
        if (at.size() == 3) on.turf = {int(at[0].f), int(at[1].f), int(at[2].f)};
        images[id(v["ImageEntity"])] = on;
    } else if (v.is("OpenDreamShared.Rendering.SharedClientImagesSystem+RemoveClientImageEvent")) {
        images.erase(id(v["ImageEntity"]));
    }
}

}  // namespace robust
