// robust_probe <folder with the server's libraries> <port> <types hash> [loss]: joins world/od.dm as a guest and
// checks what it reads of it.
#include "looks.h"
#include "session.h"
#include <chrono>
#include <cstdio>
#include <set>

using namespace robust;

namespace {
int failed = 0;
void check(bool ok, const std::string& what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) failed++;
}
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Entity {
    int look = -1;
    double x = 0, y = 0;
    int64_t parent = 0;
};
}  // namespace

int main(int argc, char** argv) try {
    if (argc < 4) return 2;
    double t0 = now();
    Universe u;
    for (const char* lib : {"Robust.Shared", "Robust.Shared.Maths", "SpaceWizards.NetSerializer", "OpenDreamShared"})
        u.load(std::string(argv[1]) + "/" + lib + ".dll");
    Schema schema(u);
    printf("     %zu types read in %.0f ms\n", schema.size(), (now() - t0) * 1000);
    check(schema.hash() == argv[3], "the type table is the server's own: " + schema.hash().substr(0, 16));

    LookReader reader(u, schema);
    std::map<uint32_t, Look> looks;
    std::map<int64_t, Entity> entities;
    std::map<std::pair<int, int>, int> tiles;
    std::map<std::string, int> seen;
    std::set<std::string> unread;
    std::vector<std::string> output;
    int states = 0, deltas = 0, first = 0;
    int64_t mine = 0;
    uint32_t last = 0;

    Session s(schema, "127.0.0.1", atoi(argv[2]), "probe");
    if (argc > 4) s.net().loss = atof(argv[4]);
    s.onUnread = [&](const std::string& name, const std::string& why) { unread.insert(name + ": " + why); };
    s.onMessage = [&](const std::string& name, BitReader& r) {
        seen[name]++;
        if (name == "MsgConVars") {
            s.send("MsgPlayerListReq", {}, Delivery::ReliableUnordered);
        } else if (name == "MsgLoadInterface") {
            s.send("MsgAckLoadInterface", {}, Delivery::ReliableUnordered);
        } else if (name == "MsgAllAppearances") {
            for (Look& l : reader.read(r.bytes(r.left() / 8))) looks[l.id] = std::move(l);
            first = int(looks.size());
        } else if (name == "MsgOutput") {
            output.push_back(r.string());
        }
    };
    std::map<std::string, int64_t> verbs;
    s.onEvent = [&](const Value& e, uint32_t) {
        seen[e.type->name]++;
        for (size_t i = 0; i < e["Verbs"].items.size(); i++) verbs[e["Verbs"].items[i]["Name"].s] = int64_t(i);
        if (e.type->name == "OpenDreamShared.Rendering.SharedAppearanceSystem+NewAppearancesEvent")
            for (Look& l : reader.read(e["Data"].s)) looks[l.id] = std::move(l);
    };
    s.onState = [&](const Value& v, uint32_t from, uint32_t to, bool) {
        states++, deltas += from != 0;
        if (from > last) return;
        last = to;
        s.acknowledge(to);
        for (const Value& p : v["PlayerStates"].items)
            if (p["Name"].s == s.user()) mine = p["ControlledEntity"]["Id"].i;
        for (const Value& gone : v["EntityDeletions"].items) entities.erase(gone["Id"].i);
        for (const Value& e : v["EntityStates"].items) {
            Entity& x = entities[e["NetEntity"]["Id"].i];
            for (const Value& c : e["ComponentChanges"].items) {
                const Value& st = c["State"];
                if (st.is("OpenDreamShared.Rendering.SharedDMISpriteComponent+DMISpriteComponentState")) {
                    x.look = st["AppearanceId"] ? int(st["AppearanceId"].i) : -1;
                } else if (st.is("Robust.Shared.GameObjects.TransformComponentState") ||
                           st.is("Robust.Shared.GameObjects.TransformComponentDeltaState")) {
                    // A delta state has only what changed; the rest is null.
                    if (const Value& at = st["LocalPosition"]) x.x = at.items.at(0).f, x.y = at.items.at(1).f;
                    if (const Value& parent = st["ParentID"]) x.parent = parent["Id"].i;
                } else if (st.type && st.type->name.find("MapGridComponent") != std::string::npos) {
                    int size = int(st["ChunkSize"].i);
                    for (const char* field : {"FullGridData", "ChunkData"}) {
                        for (const Value& kv : st[field].items) {
                            const Value& data = kv["value"]["TileData"];
                            for (int n = 0; n < int(data.tiles()); n++)
                                tiles[{int(kv["key"]["X"].i) * size + n / size,
                                       int(kv["key"]["Y"].i) * size + n % size}] = data.tile(size_t(n));
                        }
                    }
                }
            }
        }
    };
    auto until = [&](double seconds, auto done) {
        for (double end = now() + seconds; now() < end && s.net().state() != Connection::State::Closed;) {
            s.poll(20);
            if (done()) return true;
        }
        return false;
    };
    auto lookOf = [&](int64_t entity) -> const Look* {
        auto e = entities.find(entity);
        if (e == entities.end()) return nullptr;
        auto l = looks.find(uint32_t(e->second.look));
        return l == looks.end() ? nullptr : &l->second;
    };
    auto named = [&](const std::string& name) {
        for (auto& [id, e] : entities)
            if (const Look* l = lookOf(id); l && l->name == name) return id;
        return int64_t(0);
    };

    check(until(15, [&] { return s.loggedIn(); }), "let in as " + s.user());
    bool playing = until(30, [&] { return mine && lookOf(mine); });
    check(playing && first > 0, "in the game, " + std::to_string(first) + " looks on arrival");
    until(1, [] { return false; });
    const Look* me = lookOf(mine);
    check(me && me->name == "player" && me->iconState == "player", "my own mob is the world's player");
    const Entity body = entities[mine];
    int64_t crate = named("crate");
    const Look* c = lookOf(crate);
    check(c && c->pixelX == 5 && c->pixelY == -3 && c->alpha == 128 && c->color[0] == 255 && c->color[1] == 128 &&
              c->color[2] == 0 && c->dir == 4 && c->layer == 3.5f,
          "the crate has its offset, colour, alpha, layer and direction");
    std::map<std::string, int> turfs;
    for (auto& [at, id] : tiles)
        if (auto l = looks.find(uint32_t(id)); id && l != looks.end()) turfs[l->second.name]++;
    std::string line;
    for (auto& [n, k] : turfs) line += " " + n + " " + std::to_string(k);
    check(turfs["floor"] > 100, "the map's tiles have looks:" + line);
    check(!output.empty() && output[0].find("hello <b>bridge</b>") != std::string::npos,
          "the world's greeting arrives");

    size_t said = output.size();
    // Src is left zero, which means the client itself, or names the mob.
    auto run = [&](const char* verb, bool onMob, std::vector<Value> arguments) {
        Value v = schema.make("OpenDreamShared.Dream.VerbSystem+ExecuteVerbEvent");
        v.at("VerbId").i = verbs.count(verb) ? verbs[verb] : -1;
        v.at("Arguments") = schema.make("System.Object[]");
        v.at("Arguments").items = std::move(arguments);
        Value& src = v.at("Src");
        src.at("Type").i = onMob ? 2 : 0;
        if (onMob) src.at("Entity").at("Id").i = mine;
        s.event(v);
    };
    run(".north", false, {});
    check(until(5, [&] { return entities[mine].y == body.y + 1 && entities[mine].x == body.x; }),
          "a step north moves my mob");
    check(until(5, [&] { return output.size() > said && output[said].starts_with("MOVE"); }), "and the world says so");
    said = output.size();
    run("shout", true, {schema.text("gr\u00fc\u00dfe \U0001F600")});
    run("add", true, {schema.number("System.Single", 2), schema.number("System.Single", 40)});
    check(until(5, [&] { return output.size() >= said + 2; }) && output[said] == "SHOUT gr\u00fc\u00dfe \U0001F600" &&
              output[said + 1] == "SUM 42",
          "verbs with text and numbers run");
    run("shout", true, {schema.text(std::string(20000, 'x'))});
    check(until(5, [&] { return !output.empty() && output.back().size() == 20006; }),
          "a text of many packets goes there and back");
    check(s.net().state() == Connection::State::Connected, "still connected " + s.net().reason());
    check(unread.empty(), "every message could be read");
    for (const std::string& e : unread) printf("     unread %s\n", e.c_str());
    printf("     %d states, %d of them deltas, %zu entities, %zu looks, round trip %.0f ms\n    ", states, deltas,
           entities.size(), looks.size(), s.net().roundTrip() * 1000);
    for (auto& [n, k] : seen) printf(" %s:%d", n.substr(n.rfind('.') + 1).c_str(), k);
    printf("\n");
    if (FILE* f = fopen("/proc/self/status", "r")) {
        char b[200];
        while (fgets(b, sizeof b, f))
            if (!strncmp(b, "VmRSS", 5) || !strncmp(b, "RssAnon", 7)) printf("     %s", b);
        fclose(f);
    }
    s.close("Disconnect");
    printf("%s\n", failed ? "FAILED" : "PASS");
    return failed != 0;
} catch (const std::exception& e) {
    printf("FAIL %s\n", e.what());
    return 1;
}
