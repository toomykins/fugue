// What an OpenDream server has said of its world, kept as it says it.
#pragma once
#include "looks.h"
#include <deque>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace robust {

struct Spot {
    int x = 0, y = 0, z = 0;
    auto operator<=>(const Spot&) const = default;
};

struct Entity {
    int64_t look = -1;                  // -1: it has none
    bool sprite = false, away = false;  // away: out of the player's sight; what is known of it may be old
    std::string screen;                 // screen_loc as DM text; "" when it has none
    int64_t parent = 0;
    bool mob = false;
    double x = 0, y = 0;
    int map = 0;  // of a map itself: its number
    int sight = 0, seeInvisible = 0;
    uint32_t seen = 0, lastAnimation = 0;
};

// A step of an animation. from is 0 when the server does not say. A turf is known by its place, or else by its new look.
struct Animation {
    int64_t entity = 0;
    std::optional<Spot> turf;
    uint32_t from = 0, to = 0;
    double ms = 0, delayMs = 0;
    int easing = 0, loop = 1, flags = 0;
    bool chained = false;
};

struct Flick {
    bool onTurf = false;
    int64_t entity = 0;
    Spot turf;
    int icon = 0;
    std::string state;
};

struct Verb {
    std::string name, category, access;  // access: the name in VerbAccessibility
    bool hidden = false, popup = true;
    int range = 0;
    std::vector<int> types;    // DreamValueType, per argument
    std::vector<bool> listed;  // the server has a list to pick it from
};

class World {
public:
    World(Universe& u, Schema& s);

    // True when the state was taken, and so is to be acknowledged. user: the player's name on the server.
    // One that builds on a state yet to come is kept when it is reliable, as the server will not repeat it.
    bool state(const Value& v, uint32_t from, uint32_t to, const std::string& user, bool reliable);
    void event(const Value& v, uint32_t tick);
    void leave(BitReader& r);            // MsgStateLeavePvs
    void appearances(std::string data);  // MsgAllAppearances

    uint32_t tick() const { return last_; }
    const Look* find(int64_t look) const;
    Entity* entity(int64_t id);
    struct Place : Spot {
        int64_t on = 0;       // what stands there: the thing itself, or the outermost one it is in
        bool inside = false;  // it is in something
    };
    std::optional<Place> place(int64_t id) const;
    uint32_t turf(const Spot& at) const;  // its look, 0 = none that we know
    // Every tile of a level, with its look
    std::vector<std::pair<Spot, uint32_t>> level(int z) const;

    std::unordered_map<int64_t, Entity> entities;
    int64_t eye = 0;  // client.eye: the middle of what the player sees
    // client.mob, whose verbs, contents and sight the player has. Of a server that does not name it, the eye.
    int64_t mob() const { return entities.count(mob_) ? mob_ : eye; }
    std::vector<int64_t> screen;  // client.screen, in order
    struct ImageOn {
        int64_t entity = 0;  // 0: on the turf
        Spot turf;
    };
    std::map<int64_t, ImageOn> images;
    std::map<int, Verb> verbs;
    std::vector<int> mine;  // the client's own verbs

    // What is new since the reader last emptied these
    std::set<uint32_t> changedLooks;
    std::set<int> freshVerbs;
    bool mineChanged = false;
    std::vector<std::pair<Spot, uint32_t>> changedTurfs;
    std::unordered_set<int64_t> changedEntities;
    bool allChanged = true;  // what all the others stand on moved, or every look is new
    std::vector<Animation> animations;
    std::vector<Flick> flicks;
    std::vector<Value> replies;  // about the verbs the player runs

private:
    struct Grid {
        int size = 16;
        std::map<std::pair<int, int>, std::vector<uint32_t>> chunks;
    };
    void apply(const Value& v, uint32_t from, uint32_t to, const std::string& user);
    void happen(const Value& v);
    void component(int64_t id, Entity& e, const Value& state);
    void chunk(int64_t grid, Grid& g, int cx, int cy, const Value& tiles);
    void addVerb(int id, const Value& v);
    void animate(int64_t entity, std::optional<Spot> turf, const Value& call);
    void remove(int64_t id);
    void hide(int64_t id, uint32_t tick);
    Spot origin(int64_t grid) const;
    std::string place(const Value& screenLocation) const;

    LookReader reader_;
    std::unordered_map<uint32_t, Look> looks_;
    bool complete_ = false;  // MsgAllAppearances has come; until then an overlay may be unknown
    std::unordered_map<int64_t, Grid> grids_;
    uint32_t last_ = 0;
    int64_t mob_ = 0;  // as the server says; what it names may come later
    struct Early {
        uint32_t from, to;
        Value state;
    };
    std::vector<Early> early_;
    std::map<uint32_t, std::vector<int64_t>> leaving_;
    std::deque<std::pair<uint32_t, Value>> events_;  // of states that have yet to come
    std::map<int64_t, std::string> horizontal_, vertical_, access_;
};

}  // namespace robust
