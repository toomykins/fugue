#include "player.h"
#include <algorithm>

namespace robust {
namespace {
constexpr double kPatience = 5;

bs_step stepOf(const Animation& e, int32_t over, uint32_t id, Spot at, uint32_t from) {
    bs_step s{};
    s.over = over, s.id = id, s.x = at.x, s.y = at.y, s.z = at.z;
    s.from = from, s.to = e.to;
    s.ms = float(e.ms), s.delay_ms = float(int(e.delayMs));
    s.loop = e.loop, s.easing = e.easing, s.flags = e.flags, s.chain = e.chained;
    return s;
}
}  // namespace

// Stock OpenDream does not send the look that an animation ends with as the thing's own: to put it on is up to us. When
// it changed the thing and animated it in one tick, its state came first and is the end already. What the player still
// sees is then the nearest there is to a beginning.
void Player::animate() {
    World& w = *world_;
    for (const Animation& e : std::exchange(w.animations, {})) {
        if (!e.entity) {
            if (e.turf)
                steps_.push_back({stepOf(e, BS_OVER_TURF, 0, *e.turf, e.from), seconds()});
            else
                turfSteps_.push_back({e, seconds()});
            continue;
        }
        Entity* thing = w.entity(e.entity);
        if (!thing || !thing->sprite) continue;
        const uint32_t id = uint32_t(e.entity);
        const int32_t over = e.entity == w.mob()        ? BS_OVER_SELF
                             : w.images.count(e.entity) ? BS_OVER_IMAGE
                                                        : BS_OVER_ATOM;
        if (e.from) {
            steps_.push_back({stepOf(e, over, id, {}, e.from), seconds()});
            continue;
        }
        uint32_t from = thing->look >= 0 ? uint32_t(thing->look) : e.to;
        if (from == e.to) {
            if (over == BS_OVER_SELF)
                from = body_;
            else if (over == BS_OVER_IMAGE)
                from = images_.count(id) ? images_[id].look : 0;
            else if (auto hud = screen_.find(id); hud != screen_.end())
                from = hud->second.first;
            else
                from = atoms_.count(id) ? atoms_[id].look : 0;
        }
        thing->look = e.to;
        w.changedEntities.insert(e.entity);
        steps_.push_back({stepOf(e, over, id, {}, from ? from : e.to), seconds()});
    }
    // A turf is known by its new look alone, so it is the one that has just taken that on
    for (auto& [at, was] : changedTurfs_) {
        size_t end = turfSteps_.size();
        while (end > 0 && turfSteps_[end - 1].first.to != turfs_.at(at.x, at.y, at.z)) end--;
        if (!was || !end) continue;
        size_t start = end - 1;
        while (start > 0 && turfSteps_[start].first.chained) start--;
        uint32_t from = was;
        for (; start < end; start++) {
            steps_.push_back({stepOf(turfSteps_[start].first, BS_OVER_TURF, 0, at, from), seconds()});
            from = turfSteps_[start].first.to;
        }
    }
    changedTurfs_.clear();
    std::erase_if(turfSteps_, [](auto& s) { return seconds() - s.second > 0.5; });
}

// What happens to things once the player knows of them
void Player::shows() {
    World& w = *world_;
    // A step can come before the looks it names. Those after it on the same thing then wait with it.
    std::set<std::array<int64_t, 5>> held;
    for (auto& [s, since] : std::exchange(steps_, {})) {
        const std::array<int64_t, 5> on{s.over, s.id, s.x, s.y, s.z};
        if (held.count(on) || !w.find(s.from) || !w.find(s.to)) {
            if (seconds() - since > kPatience) continue;
            held.insert(on);
            steps_.push_back({s, since});
            continue;
        }
        look(s.from);
        look(s.to);
        bs_animate(byond_, &s);
    }
    for (Flick& f : std::exchange(w.flicks, {})) flicks_.push_back({std::move(f), seconds()});
    std::erase_if(flicks_, [&](auto& waiting) {
        const Flick& f = waiting.first;
        auto icon = files_.find(f.icon);
        if (icon == files_.end()) {
            if (asked_.insert(f.icon).second) request(f.icon);
            return seconds() - waiting.second > kPatience;
        }
        const int32_t over = f.onTurf ? BS_OVER_TURF : f.entity == w.mob() ? BS_OVER_SELF : BS_OVER_ATOM;
        bs_flick(byond_, over, f.onTurf ? 0 : uint32_t(f.entity), f.turf.x, f.turf.y, f.turf.z, icon->second,
                 f.state.c_str());
        return true;
    });
}

void Player::images(int sees) {
    World& w = *world_;
    std::set<uint32_t> now;
    for (auto& [image, on] : w.images) {
        const Entity* e = w.entity(image);
        const uint32_t key = uint32_t(image);
        const auto was = images_.find(key);
        const Look* l = e ? worn(e->look, was == images_.end() ? 0 : was->second.look) : nullptr;
        if (!l || l->invisibility > sees) continue;
        look(l->id);
        const Image shown{!on.entity             ? BS_OVER_TURF
                          : on.entity == w.mob() ? BS_OVER_SELF
                                                 : BS_OVER_ATOM,
                          uint32_t(on.entity), on.turf, l->id};
        now.insert(key);
        if (was != images_.end() && was->second == shown) continue;
        images_[key] = shown;
        heldStale_ = true;
        bs_set_image(byond_, key, shown.over, shown.on, on.turf.x, on.turf.y, on.turf.z, l->id);
    }
    std::erase_if(images_, [&](auto& i) {
        if (now.count(i.first)) return false;
        bs_drop_image(byond_, i.first);
        heldStale_ = true;
        return true;
    });
}

// What the things the player may see hold in their vis_contents, and is not on the map itself, or is a turf
void Player::held(int sees) {
    World& w = *world_;
    auto drop = [&] {
        for (uint32_t key : std::exchange(gone_, {})) {
            atoms_.erase(key);
            bs_drop_atom(byond_, key);
        }
    };
    const Entity* me = w.entity(w.mob());
    const int64_t mine = me ? me->look : 0;
    if (!heldStale_ && mine == heldMe_) return drop();
    heldStale_ = false, heldMe_ = mine;
    members_.clear();
    std::set<uint32_t> seen;
    std::vector<uint32_t> todo;
    auto add = [&](int64_t id) {
        const Look* l = w.find(id);
        heldStale_ |= !l;  // it is still to come
        if (l && l->holds() && seen.insert(l->id).second) todo.push_back(l->id);
    };
    const std::set<Spot> watched = std::exchange(watched_, {});
    for (uint32_t key : holders_) add(atoms_.at(key).look);
    for (auto& [key, s] : screen_) add(s.first);
    for (auto& [key, i] : images_) add(i.look);
    for (uint32_t id : visTurfs_) add(id);
    if (mine > 0) add(mine);
    std::unordered_set<uint32_t> now;
    auto stands = [&](uint32_t key) {
        auto it = atoms_.find(key);
        return it != atoms_.end() && !it->second.held && !gone_.count(key);
    };
    while (!todo.empty()) {
        const Look* holder = w.find(todo.back());
        todo.pop_back();
        for (const auto& [x, y, z] : holder->visTurfs) {
            const Spot at{x, y, z};
            if (!watched_.insert(at).second) continue;
            uint32_t id = watched.count(at) ? turfs_.get(x, y, z) : 0;
            if (!id && (id = w.turf(at))) turf(at, id);
            if (id) add(id);
        }
        for (int member : holder->visContents) {
            const uint32_t id = uint32_t(member);
            members_.insert(id);
            const Entity* e = member && member != w.mob() && !stands(id) && !now.count(id) ? w.entity(member) : nullptr;
            const Look* l = e ? w.find(e->look) : nullptr;
            heldStale_ |= e && !l;
            if (!l || l->invisibility > sees) continue;
            look(l->id);
            now.insert(id);
            tell(id, {0, 0, 0, l->id, true});
            gone_.erase(id);
            add(l->id);
        }
    }
    for (uint32_t key : held_)
        if (!now.count(key) && atoms_.at(key).held) gone_.insert(key);
    drop();
    held_ = std::move(now);
}

}  // namespace robust
