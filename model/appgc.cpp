#include "model/appgc.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <set>
#include <vector>

#include "model/anomaly.h"
#include "model/statpanel.h"

namespace fugue::model {

namespace {
void chainAppids(const Atom::Chain& c, std::unordered_set<uint32_t>& out) {
    for (const Atom::AnimStep& st : c.steps) {
        out.insert(st.from);
        out.insert(st.to);
    }
}

void usedAppids(const World::Uses& uses, std::unordered_set<uint32_t>& out) {
    for (const auto& [id, n] : uses.n) out.insert(id);
}

template <class Table>
void usedAppids(World::Uses& uses, const Table& table, std::unordered_set<uint32_t>& out) {
    if (uses.total != table.size()) {
        uses = {};
        for (const auto& [k, id] : table) uses.add(id);
    }
    usedAppids(uses, out);
}
}  // namespace

void collectAppearanceRoots(const Session& s, std::unordered_set<uint32_t>& roots, std::vector<uint32_t>* absent) {
    const World& w = s.world();
    const World::AtomIndex& atoms = w.atomIndex();
    usedAppids(atoms.uses, roots);
    for (uint32_t key : atoms.chained) chainAppids(w.atoms.at(key).chain, roots);
    usedAppids(w.tileUses, w.tiles, roots);
    usedAppids(w.refBindUses, w.refBind, roots);
    for (const auto& [k, id] : w.turfBinds) roots.insert(id);
    for (const auto& [k, id] : w.usrContents) roots.insert(id);
    for (const auto& [k, id] : w.hudAppid) roots.insert(id);
    for (const auto& [k, im] : w.images) roots.insert(im.appid);
    for (const auto& [k, slot] : w.hud) roots.insert(slot.appid);
    for (const auto& [k, c] : w.imageChains) chainAppids(c, roots);
    chainAppids(w.clientChain, roots);
    if (w.haveClientAppid) roots.insert(w.clientAppid);
    for (const World::StatLine& l : w.stat.lines)
        if (l.value.hasAppid) roots.insert(l.value.appid);
    for (uint32_t id : s.cells().appids) roots.insert(id);
    for (uint32_t id : w.grid.cells) roots.insert(id);
    // Close over the overlays and underlays of what is present.
    std::vector<uint32_t> work(roots.begin(), roots.end());
    while (!work.empty()) {
        uint32_t id = work.back();
        work.pop_back();
        auto it = w.appearances.find(id);
        if (it == w.appearances.end()) {
            if (absent) absent->push_back(id);
            continue;
        }
        for (const auto* list : {&it->second.fields.overlays, &it->second.fields.underlays})
            for (uint32_t c : *list)
                if (roots.insert(c).second) work.push_back(c);
    }
}

bool AppearanceGc::fromEnv() {
    const char* e = std::getenv("FUGUE_APPEARANCE_GC");
    return !(e && e[0] == '0');
}

void AppearanceGc::collect(Session& s, const std::unordered_set<uint32_t>& roots, std::vector<ResyncFrame>& out) {
    World& w = s.worldMut();
    const uint64_t tick = w.resync.tick;
    lastGcTick_ = tick;
    gcApps_ = w.resync.appearances;
    std::vector<uint32_t> dead;
    for (const auto& [id, a] : w.appearances) {
        if (tick - std::max(a.namedTick, a.heldTick) < kAppIdleTicks || roots.count(id)) continue;
        if (tick - lastScanTick_ < kAppIdleTicks && held_.count(id)) continue;  // held until the last scan
        dead.push_back(id);
    }
    if (dead.size() <= kAppGcMinFree) return;
    for (uint32_t id : dead) {
        w.appearances.erase(id);
        if (w.changes.on) w.changes.appearances.insert(id);
        w.layer2Appids.erase(id);
        w.targetAppids.erase(id);
        asked_.erase(id);
    }
    erasedTotal_ += dead.size();
    anomaly::note("gc-erase", std::to_string(dead.size()) + " ids");
    std::sort(dead.begin(), dead.end(), std::greater<uint32_t>());
    for (size_t i = 0; i < dead.size(); i += kAppFreedPerFrame) {
        ResyncFrame f;
        f.type = C2S::AppearancesFreed;
        for (size_t j = i; j < std::min(dead.size(), i + kAppFreedPerFrame); j++) putLe32(f.body, dead[j]);
        out.push_back(std::move(f));
    }
}

std::vector<ResyncFrame> AppearanceGc::step(Session& s) {
    std::vector<ResyncFrame> out;
    if (!on_) return out;
    World& w = s.worldMut();
    const uint64_t tick = w.resync.tick;
    const bool collects =
        tick - lastGcTick_ >= kAppMinGcGap && (tick - lastGcTick_ >= 1024 || w.resync.appearances - gcApps_ > 500);
    const bool scans = tick - lastScanTick_ >= kAppScanTicks;
    if (!collects && !scans) return out;
    std::unordered_set<uint32_t> roots;
    roots.reserve(held_.size() + held_.size() / 8);
    std::vector<uint32_t> absent;
    collectAppearanceRoots(s, roots, &absent);
    if (collects) collect(s, roots, out);
    if (!scans) return out;
    // Only those no longer held need the tick they were last seen held at; for the others it is this scan.
    for (uint32_t id : held_)
        if (!roots.count(id))
            if (auto it = w.appearances.find(id); it != w.appearances.end()) it->second.heldTick = lastScanTick_;
    lastScanTick_ = tick;
    held_ = std::move(roots);
    if (erasedTotal_ == 0) return out;
    // A held reference whose appearance is absent, on two scans running, is built blank in stock and polled. (One scan
    // would also poll a bind that arrives a frame ahead of its Appearance.)
    std::set<uint32_t> missing;
    for (auto it = goneIds_.begin(); it != goneIds_.end();)
        it = w.appearances.count(*it) ? goneIds_.erase(it) : std::next(it);
    for (uint32_t id : absent)
        if (!goneIds_.count(id) && suspect_.count(id)) missing.insert(id);
    suspect_.clear();
    suspect_.insert(absent.begin(), absent.end());
    for (auto it = asked_.begin(); it != asked_.end();)
        it = held_.count(it->first) && !w.appearances.count(it->first) ? std::next(it) : asked_.erase(it);
    ResyncFrame f;
    f.type = C2S::AppearancePoll;
    for (uint32_t id : missing) {
        auto& [at, n] = asked_[id];
        if (n > 0 && tick - at < kAppReaskTicks) continue;
        if (n >= kAppGiveUp) {
            goneIds_.insert(id);
            asked_.erase(id);
            continue;
        }
        at = tick;
        n++;
        putLe32(f.body, id);
        asksTotal_++;
        anomaly::note("gc-poll", "#" + std::to_string(id) + " attempt " + std::to_string(n));
    }
    if (!f.body.empty()) out.push_back(std::move(f));
    return out;
}

}  // namespace fugue::model
