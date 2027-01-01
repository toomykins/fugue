// opendream_selftest: a player of Fugue (play.h) joins byond_server over a socket, and what each is told of the other is
// checked. The robust/ half only has to take in a large message here.
#include <bit>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "net/textmacro.h"
#include "opendream/robust/lidgren.h"
#include "opendream/server/byond_server.h"
#include "play.h"
#include "render/dsmaptext.h"

using play::Atom, play::Effect, play::Mouse, play::Spot;

namespace {

// A server that sends one message of this size, in fragments, and then ends the connection.
size_t largeMessage(uint32_t size, std::string& reason) {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET, at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof at;
    if (bind(fd, reinterpret_cast<sockaddr*>(&at), len) || getsockname(fd, reinterpret_cast<sockaddr*>(&at), &len))
        return close(fd), 0;
    robust::Connection c("127.0.0.1", ntohs(at.sin_port));
    size_t got = 0;
    c.onMessage = [&](robust::BitReader r, bool) { got = r.left() / 8; };
    c.poll(1);
    char in[2000];
    len = sizeof at;
    if (recvfrom(fd, in, sizeof in, 0, reinterpret_cast<sockaddr*>(&at), &len) < 0) return close(fd), 0;
    auto packet = [&](int type, bool fragment, const robust::BitWriter& w) {
        robust::Bytes p{uint8_t(type), uint8_t(fragment), 0, uint8_t(w.bits), uint8_t(w.bits >> 8)};
        p.insert(p.end(), w.data.begin(), w.data.end());
        (void)!sendto(fd, p.data(), p.size(), 0, reinterpret_cast<sockaddr*>(&at), len);
    };
    packet(132, false, robust::BitWriter().string("RobustToolbox"));
    c.poll(100);
    constexpr uint32_t kChunk = 8000;
    const std::string part(kChunk, 'x');
    for (uint32_t n = 0; n * kChunk < size; n++) {
        robust::BitWriter w;
        w.varU32(1).varU32(size * 8).varU32(kChunk).varU32(n);
        packet(1, true, w.bytes(part.substr(0, std::min(kChunk, size - n * kChunk))));
        if (n % 32 == 0) c.poll(0);
    }
    for (int i = 0; i < 50 && !got; i++) c.poll(10);
    packet(135, false, robust::BitWriter().string(R"({"reason":"Server shutting down: \"od\"","redial":true})"));
    c.poll(100);
    reason = c.reason();
    close(fd);
    return got;
}

struct Folder {
    std::string path = (std::filesystem::temp_directory_path() / "opendream-XXXXXX").string();
    Folder() {
        if (!mkdtemp(path.data())) path.clear();
    }
    ~Folder() {
        std::error_code ignored;
        if (!path.empty()) std::filesystem::remove_all(path, ignored);
    }
};

std::pair<uint16_t, uint16_t> measure(const std::string& text, const std::string& style, uint16_t width) {
    const auto a = fugue::render::dsMeasureTextAnswer(fugue::net::plainText(text), "", style, width);
    return {a.width, a.height};
}
}  // namespace

int FUGUE_TEST_ENTRY(int, char**) {
    const Folder folder;
    const std::string& dir = folder.path;
    if (dir.empty()) return std::puts("FAIL no temporary folder"), 1;
    std::string reason;
    check(largeMessage(21000287, reason) == 21000287, "a message as large as a lobby's picture");
    check(reason == "Server shutting down: \"od\"", "why the server ended the connection");
    char err[200] = "";
    bs_server* s = bs_open(0, (dir + "/files").c_str(), err, sizeof err);
    if (!s) return std::printf("FAIL bs_open: %s\n", err), 1;
    std::unique_ptr<play::Fugue> c;
    std::string error;
    std::atomic<bool> up{false};
    std::thread join([&] {
        c = play::Fugue::join(bs_port(s), dir + "/fugue", error, measure);
        up = true;
    });
    const uint8_t png[] = {0x89, 'P', 'N', 'G', 1, 2, 3};
    const uint32_t icon = bs_resource(s, "floor.dmi", png, sizeof png);
    auto define = [&](uint32_t id, const char* name, uint32_t file, float layer, std::vector<uint32_t> over = {},
                      int px = 0, std::vector<uint32_t> vis = {}, bool instead = false) {
        bs_look l{};
        l.icon = file, l.name = name, l.icon_state = name, l.dir = 2, l.layer = layer, l.rgba = 0xffffffff;
        l.inherits_dir = 1, l.mouse_opacity = 1, l.pixel_x = px;
        l.transform[0] = l.transform[4] = 1;
        l.overlays = over.data(), l.overlay_count = int32_t(over.size());
        l.vis = vis.data(), l.vis_count = int32_t(vis.size()), l.vis_flags = 0x10, l.override = instead;
        bs_set_look(s, id, &l);
    };
    bs_event e;
    std::vector<bs_event> got;
    std::vector<std::string> params;
    auto turn = [&](int n, std::vector<bs_arg>* args = nullptr) {
        for (int i = 0; i < n; i++) {
            while (bs_poll(s, &e)) {
                got.push_back(e), params.push_back(e.text);
                if (args) args->insert(args->end(), e.args, e.args + e.arg_count);
            }
            if (up && c)
                c->run(5);
            else
                usleep(5000);
        }
    };
    for (int i = 0; i < 2000 && got.empty(); i++) turn(1);
    check(!got.empty() && got[0].kind == BS_JOINED, "the player joins");
    bs_world w{60, 60, 15, 15, 32, 50, "test", ""};
    bs_set_world(s, &w);
    define(1, "floor", icon, 2);
    define(2, "wall", icon, 2);
    define(3, "crate", icon, 3, {4}, 5);
    define(4, "lid", BS_NO_ICON, -1, {}, 7);
    define(5, "me", icon, 4);
    bs_look stripe{};
    stripe.icon = icon, stripe.name = "stripe", stripe.dir = 8, stripe.layer = 2, stripe.rgba = 0xffffffff;
    stripe.mouse_opacity = 1, stripe.transform[0] = stripe.transform[4] = 1;
    bs_set_look(s, 8, &stripe);
    stripe.inherits_dir = 1;
    bs_set_look(s, 9, &stripe);
    define(10, "marked", icon, 2, {8, 9});
    define(11, "door", icon, 2, {0, 8});  // OpenDream's look 0, which draws nothing and is never given
    for (int y = 1; y <= 60; y++)
        for (int x = 1; x <= 60; x++) bs_set_turf(s, x, y, 1, x == 1 || y == 1 ? 2 : 1);
    bs_set_turf(s, 6, 6, 1, 10);
    bs_set_turf(s, 7, 6, 1, 11);
    bs_set_atom(s, 700, 12, 10, 1, 3);
    bs_set_atom(s, 701, 50, 50, 1, 3);
    bs_set_self(s, 9, 10, 10, 1, 5, 0, 0);
    bs_text(s, "hello");
    bs_flush(s);
    while (!up) turn(1);
    join.join();
    if (!c) return std::printf("FAIL no login: %s\n", error.c_str()), 1;
    turn(40);
    auto tile = [&](int x, int y) { return c->tile(x, y).name; };
    auto crate = [&]() -> std::optional<play::Atom> {
        for (auto& a : c->atoms())
            if (!(a.key & play::kMob)) return a;
        return {};
    };
    auto me = [&] { return c->me(); };
    auto eyeAt = [&](int x, int y) { return c->eyeX() == x && c->eyeY() == y; };
    check(c->world().bounds.maxX == 60 && c->world().bounds.viewW == 15 && eyeAt(10, 10), "map, view and eye");
    check(tile(5, 5) == "floor" && tile(1, 5) == "wall", "turfs");
    const auto marks = c->tile(6, 6).overlays;
    check(marks.size() == 2 && c->look(marks[0]).ownDir == 8 && c->look(marks[1]).ownDir == 0,
          "an overlay with a dir of its own keeps it");
    const auto parts = c->tile(7, 6).overlays;
    check(parts.size() == 1 && c->look(parts[0]).name == "stripe", "an overlay that is never given is left out");
    check(crate() && crate()->x == 12 && crate()->y == 10 && crate()->pixelX == 5, "an obj and its pixel offset");
    check(c->atoms().size() == 2, "an atom far away is not sent");
    check(me().x == 10 && me().y == 10 && me().look.name == "me", "the player");
    if (crate()) {
        const play::Look a = crate()->look;
        check(a.icon == icon && a.overlays.size() == 1 && a.pixelX == 0, "its look");
        const play::Look lid = a.overlays.empty() ? play::Look{} : c->look(a.overlays[0]);
        check(lid.icon == icon && lid.pixelX == 7, "an overlay without an icon has its owner's");
    }
    bs_look late{};
    late.icon = BS_NO_ICON, late.icon_missing = 1, late.name = "late", late.layer = 3, late.rgba = 0xffffffff;
    late.transform[0] = late.transform[4] = 1;
    bs_set_look(s, 6, &late);
    bs_set_look(s, 7, &late);
    bs_set_atom(s, 702, 11, 11, 1, 6);
    bs_flush(s);
    uint32_t want[4];
    check(bs_wanted(s, want, 4) == 1 && want[0] == 6, "asks for the icon of what is seen, and only that");
    late.icon = icon, late.icon_missing = 0;
    bs_set_look(s, 6, &late);
    bs_flush(s);
    turn(10);
    bool dressed = false;
    for (auto& a : c->atoms()) dressed = dressed || (a.look.name == "late" && a.look.icon == icon);
    check(dressed, "and puts it on when it comes");
    bs_drop_atom(s, 702);
    got.clear(), params.clear();
    c->move(4);
    const Mouse m{9, 9, 10, 8, 9, 9};
    const Spot floor{Spot::Turf, 0, 11, 9}, box{Spot::Atom, crate() ? crate()->key : 0, 12, 10}, none;
    c->click(box, m), c->click(floor, m);
    turn(10);
    std::erase_if(params, [&](auto& p) { return got[size_t(&p - params.data())].kind == BS_PRESS; });
    std::erase_if(got, [](auto& g) { return g.kind == BS_PRESS; });
    check(got.size() == 3 && got[0].kind == BS_MOVE && got[0].dir == 4, "a step");
    check(got.size() == 3 && got[1].kind == BS_CLICK && got[1].over == BS_OVER_ATOM && got[1].atom == 700,
          "a click on an obj");
    check(got.size() == 3 && got[2].over == BS_OVER_TURF && got[2].x == 11 && got[2].y == 9 &&
              params[2].find("icon-x=9") != std::string::npos,
          "a click on a turf");
    got.clear(), params.clear();
    c->doubleClick(floor, m);
    turn(10);
    std::string kinds;
    for (auto& g : got) kinds += std::to_string(g.kind) + " ";
    check(kinds == "10 4 10 4 ", "presses, and both clicks of a double click");
    got.clear(), params.clear();
    std::vector<bs_arg> onto;
    c->drag(box, floor, m), c->drop(box, none, m);
    turn(10, &onto);
    check(got.size() == 2 && got[0].kind == BS_DRAG && got[0].atom == 700 && onto[0].kind == BS_ARG_REF &&
              onto[0].over == BS_OVER_TURF && onto[0].x == 11 && onto[0].y == 9 &&
              params[0].find("icon-x=9") != params[0].npos,
          "a drag");
    check(got.size() == 2 && got[1].kind == BS_DROP && got[1].atom == 700 && onto[1].kind == BS_ARG_NULL,
          "a drop on nothing");
    got.clear(), params.clear(), onto.clear();
    c->wheel(floor, m, -1);
    turn(10, &onto);
    check(got.size() == 1 && got[0].kind == BS_WHEEL && got[0].x == 11 && got[0].arg_count == 2 && onto[1].num == -120,
          "the wheel");
    got.clear();
    c->hover(box, m), c->hover(floor, m);
    turn(10);
    check(got.empty(), "no hovering where nothing asks for it");
    bs_set_hover(s, 3, 1, 1);
    define(3, "crate", icon, 3, {4}, 5);
    bs_flush(s);
    turn(10);
    c->hover(floor, m), c->hover(box, m), c->hover(box, m), c->hover(none, m), c->hover(floor, m);
    turn(10);
    check(got.size() == 3 && got[0].kind == BS_HOVER && got[0].atom == 700 && got[1].atom == 700 &&
              got[2].over == BS_OVER_NOTHING,
          "the pointer comes, moves and leaves");
    bs_set_hover(s, 3, 0, 0);
    define(3, "crate", icon, 3, {4}, 5);
    bs_look brisk{};
    brisk.icon = icon, brisk.name = "me", brisk.dir = 2, brisk.layer = 4, brisk.rgba = 0xffffffff;
    brisk.inherits_dir = 1, brisk.mouse_opacity = 1, brisk.transform[0] = brisk.transform[4] = 1;
    brisk.glide_size = 6.5f, brisk.flags = 1;
    bs_set_look(s, 5, &brisk);
    for (int x = 11; x <= 40; x++) {
        bs_set_self(s, 9, x, 10, 1, 5, 0, 0);
        bs_flush(s);
        turn(1);
    }
    turn(10);
    check(me().x == 40 && eyeAt(40, 10) && tile(47, 17) == "floor", "a long walk");
    check(std::bit_cast<float>(c->world().eyeGlideSizeBits) == 6.5f && c->world().eyeLongGlide,
          "the view glides as the player does");
    check(c->atoms().size() == 1, "what was left behind is gone");
    bs_set_self(s, 9, 48, 48, 1, 5, 0, 0);
    bs_set_turf(s, 49, 49, 1, 2);
    bs_flush(s);
    turn(10);
    check(crate() && crate()->x == 50 && tile(49, 49) == "wall", "a jump, and a turf that changed");
    bs_set_atom(s, 701, 49, 50, 1, 3);
    define(3, "box", icon, 3);
    define(5, "you", icon, 4, {}, 3);
    bs_flush(s);
    turn(10);
    check(crate() && crate()->x == 49 && crate()->look.name == "box" && crate()->pixelX == 0,
          "an obj moves and changes");
    check(me().look.name == "you" && me().pixelX == 3, "the player changes");
    bs_set_carried(s, 720, 3);
    bs_flush(s);
    turn(10);
    check(c->carries("box", false), "what the player carries");
    bs_set_screen(s, 720, 3, "1,1");
    bs_flush(s);
    turn(10);
    check(c->carries("box", true), "the same in the HUD");
    bs_drop_screen(s, 720), bs_drop_carried(s, 720);
    bs_flush(s);
    turn(10);
    check(!c->carries("box", false) && !c->carries("box", true), "and no more");
    const auto before = c->world().tiles;
    bs_set_self(s, 9, 0, 0, 0, 5, 0, 0);
    bs_set_turf(s, 47, 47, 1, 2);
    bs_flush(s);
    turn(10);
    check(before == c->world().tiles && eyeAt(48, 48) && me().look.name != "you", "nowhere, the picture stays");
    bs_set_self(s, 9, 48, 48, 1, 5, 0, 0);
    bs_flush(s);
    turn(10);
    check(tile(47, 47) == "wall" && me().look.name == "you", "and moves on when the player is back");
    bs_drop_atom(s, 701);
    bs_flush(s);
    turn(10);
    check(!crate(), "an obj is deleted");

    // ---- what things hold, images, animations ----
    std::vector<Effect> shows;
    auto settle = [&](int n = 10) {
        bs_flush(s);
        turn(n);
        while (auto f = c->effect()) shows.push_back(std::move(*f));
    };
    const Spot pitted{Spot::Turf, 0, 46, 48};
    auto held = [&](uint32_t key) { return c->held({Spot::Atom, key}); };
    auto pixel = [&](uint32_t appid) { return c->look(appid).pixelX; };
    define(20, "holder", icon, 3, {}, 0, {800, 9});
    define(21, "part", icon, 3, {}, 0, {801});
    define(22, "inner", icon, 3);
    define(23, "pit", icon, 2, {}, 0, {801});
    define(24, "mark", icon, 5, {}, 4, {}, true);
    bs_set_atom(s, 700, 47, 48, 1, 20);
    bs_set_atom(s, 800, 0, 0, 0, 21);
    bs_set_atom(s, 801, 1, 1, 1, 22);  // on the map, but out of sight
    bs_set_turf(s, 46, 48, 1, 23);
    bs_set_image(s, 900, BS_OVER_ATOM, 700, 0, 0, 0, 24);
    bs_set_image(s, 901, BS_OVER_TURF, 0, 46, 47, 1, 24);
    bs_set_image(s, 902, BS_OVER_SELF, 0, 0, 0, 0, 24);
    bs_set_image(s, 903, BS_OVER_ATOM, 801, 0, 0, 0, 24);
    settle();
    const uint32_t holder = c->atom("holder").key;
    const auto holds = held(holder);
    check(holds.size() == 2 && holds[1] == c->self(), "vis_contents, with the player in it");
    const auto inner = holds.empty() ? holds : held(holds[0]), pit = c->held(pitted);
    check(inner.size() == 1 && pit == inner, "what they hold in turn, and a turf's");
    check(c->atom("holder").look.visFlags == 0x10, "vis_flags");
    auto images = c->images();
    check(holder != play::kNone && images[900].key == holder && images[901].x == 46 && images[901].y == 47 &&
              images[902].key == c->self() && images[900].look.instead && images[900].look.pixelX == 4,
          "images on an obj, a turf and the player");
    check(!inner.empty() && images[903].key == inner[0], "and on what is held");
    define(20, "holder", icon, 3, {}, 0, {800});
    bs_drop_image(s, 901);
    bs_set_turf(s, 46, 48, 1, 1);
    settle();
    check(held(holder).size() == 1 && c->held(pitted).empty() && !c->images().count(901), "they change and go");

    define(30, "holder", icon, 3, {}, 10);
    define(31, "holder", icon, 3, {}, 20);
    shows.clear();
    auto step = [&](int over, uint32_t id, uint32_t from, uint32_t to, float ms, float delay, int loop, int flags,
                    int chain, int x = 0, int y = 0) {
        const bs_step a{over, x, y, 1, id, from, to, ms, delay, loop, 1, flags, chain};
        bs_animate(s, &a);
    };
    const auto began = std::chrono::steady_clock::now();
    step(BS_OVER_ATOM, 700, 20, 30, 300, 200, -1, 0, 0);
    step(BS_OVER_ATOM, 700, 30, 31, 400, 0, 0, 0, 1);
    step(BS_OVER_SELF, 0, 5, 3, 100, 0, 1, 0, 0);
    step(BS_OVER_IMAGE, 900, 24, 30, 100, 0, 1, 0, 0);
    step(BS_OVER_TURF, 0, 1, 2, 100, 0, 1, 0, 0, 46, 48);
    settle(5);
    const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - began;
    auto ran = [&](Effect::Kind kind, uint32_t key) -> Effect* {
        for (Effect& e : shows)
            if (e.kind == kind && e.key == key) return &e;
        return nullptr;
    };
    auto* a = ran(Effect::Animate, holder);
    check(a && a->steps.size() == 2 && a->replaces && a->steps[0].loop == -1 && a->steps[0].easing == 1 &&
              a->steps[0].ms == 300 && a->steps[0].delayMs > 150 - took.count() && a->steps[0].delayMs <= 200 &&
              pixel(a->steps[0].from) == 0 && pixel(a->steps[0].to) == 10 && a->steps[1].from == a->steps[0].to &&
              pixel(a->steps[1].to) == 20 && a->steps[1].ms == 400,
          "an animation of two steps, with a delay");
    check(ran(Effect::Animate, c->self()) && ran(Effect::AnimateImage, 900), "of the player and an image");
    shows.clear();
    for (int i = 0; i < 12; i++) settle(10);
    a = ran(Effect::Animate, c->self());
    check(a && a->steps.empty() && !ran(Effect::Animate, holder),
          "one that is over is closed, and one without end is not");
    bs_set_self(s, 9, 10, 10, 1, 5, 0, 0);
    settle();
    check(!c->images().count(900) && c->atom("holder").key == play::kNone, "out of sight, with its image");
    shows.clear();
    bs_set_self(s, 9, 48, 48, 1, 5, 0, 0);
    settle();
    a = ran(Effect::Animate, holder);
    check(c->images().count(900) && held(holder).size() == 1 && a && a->steps.size() == 2,
          "back again, with all it had");
    shows.clear();
    step(BS_OVER_ATOM, 700, 31, 20, 0, 0, 0, 1, 0);
    bs_flick(s, BS_OVER_ATOM, 700, 0, 0, 0, icon, "wave");
    bs_flick(s, BS_OVER_SELF, 0, 0, 0, 0, icon, "jump");
    bs_flick(s, BS_OVER_TURF, 0, 46, 48, 1, icon, "open");
    settle();
    a = ran(Effect::Animate, holder);
    check(a && a->steps.size() == 1, "END_NOW");
    auto* f1 = ran(Effect::Flick, holder);
    auto* f2 = ran(Effect::Flick, c->self());
    const auto f3 = std::ranges::find_if(shows, [](const Effect& e) { return e.x == 46; });
    check(f1 && f1->state == "wave" && f2 && f2->state == "jump" && f3 != shows.end() && f3->state == "open", "flick");
    bs_drop_atom(s, 700), bs_drop_atom(s, 800), bs_drop_atom(s, 801);
    for (uint32_t i : {900, 902, 903}) bs_drop_image(s, i);
    settle();
    check(c->images().empty() && !crate(), "all gone");
    got.clear();
    bs_measure(s, 77, "some text", 96);
    settle();
    const auto [width, height] = measure("some text", "", 96);
    check(got.size() == 1 && got[0].kind == BS_MEASURED && got[0].id == 77 && got[0].x == width && width == 96 &&
              got[0].y == height && height > 0 && height < 96,
          "text is measured");

    // ---- a camera's picture: turfs of another level in the vis_contents of something on the screen ----
    using Places = std::vector<std::array<int, 3>>;
    auto camera = [&](uint32_t id, const Places& sees) {
        bs_look l{};
        l.icon = BS_NO_ICON, l.name = "camera", l.dir = 2, l.rgba = 0xffffffff, l.inherits_dir = 1;
        l.transform[0] = l.transform[4] = 1;
        l.vis_turfs = sees.empty() ? nullptr : sees[0].data(), l.vis_turf_count = int32_t(sees.size());
        bs_set_look(s, id, &l);
    };
    auto block = [](int x0, int y0, int z) {
        Places out;
        for (int y = y0; y < y0 + 3; y++)
            for (int x = x0; x < x0 + 3; x++) out.push_back({x, y, z});
        return out;
    };
    auto seen = [&] {
        const auto screen = c->screen();
        return screen.size() == 1 ? c->turfsHeld(screen.begin()->first) : Places{{0, 0, 0}};
    };
    auto there = [&](const char* name, int x, int y) {
        const Atom a = c->atom(name);
        return a.x == x && a.y == y && a.z == 2;
    };
    for (int y = 1; y <= 60; y++)
        for (int x = 1; x <= 60; x++) bs_set_turf(s, x, y, 2, 1);
    bs_set_turf(s, 12, 22, 2, 2), bs_set_turf(s, 11, 21, 2, 23);
    define(62, "watched", icon, 3), define(63, "far", icon, 3), define(64, "lamp", icon, 3, {}, 0, {801});
    bs_set_atom(s, 740, 11, 20, 2, 62), bs_set_atom(s, 741, 30, 30, 2, 63), bs_set_atom(s, 801, 0, 0, 0, 22);
    settle();
    check(!c->atom("watched").x && c->tile(12, 22, 2).name == "?", "another level is not sent");
    camera(60, block(10, 20, 2));
    bs_set_screen(s, 760, 60, "CAMERA_MAP:1,1");
    settle();
    auto gas = [&] {
        const auto& lists = c->world().vis.lists;
        const auto it = lists.find(fugue::model::VisContents::turf(10, 20, 1));
        return it != lists.end() && it->second.members.size() == 1 && it->second.members[0].childIdentity;
    };
    check(seen() == block(10, 20, 2) && c->tile(12, 22, 2).name == "wall" && c->tile(10, 20, 2).name == "floor",
          "the turfs a camera sees");
    check(there("watched", 11, 20) && !c->atom("far").x && gas(), "with what stands on them, and what they hold");
    bs_set_atom(s, 740, 12, 20, 2, 62), bs_set_turf(s, 10, 20, 2, 2), bs_set_turf(s, 11, 21, 2, 1);
    bs_set_atom(s, 741, 10, 22, 2, 64);
    settle();
    check(there("watched", 12, 20) && c->tile(10, 20, 2).name == "wall" && !gas() && there("lamp", 10, 22) &&
              held(c->atom("lamp").key).size() == 1,
          "things move and change there");
    define(62, "changed", icon, 3), define(2, "door", icon, 2);
    settle();
    check(there("changed", 12, 20) && c->tile(12, 22, 2).name == "door", "looks change");
    define(2, "wall", icon, 2);
    bs_set_self(s, 9, 20, 20, 1, 5, 0, 0);
    bs_set_atom(s, 740, 30, 30, 2, 62);
    settle();
    check(seen() == block(10, 20, 2) && !c->atom("changed").x && there("lamp", 10, 22),
          "the player walks, and something leaves the picture");
    bs_set_self(s, 9, 11, 21, 2, 5, 0, 0), bs_set_turf(s, 11, 20, 2, 2);
    settle();
    check(c->tile(11, 20, 2).name == "wall" && !c->atom("changed").z && me().z == 2, "into the picture");
    bs_set_self(s, 9, 48, 48, 1, 5, 0, 0), bs_set_turf(s, 11, 20, 2, 1);
    settle();
    check(c->tile(11, 20, 2).name == "floor" && there("lamp", 10, 22), "and out of it");
    camera(60, block(29, 29, 2));
    settle();
    check(seen() == block(29, 29, 2) && there("changed", 30, 30) && !c->atom("lamp").x, "another camera");
    camera(60, {});
    settle();
    check(seen().empty() && !c->atom("changed").x, "one that fails");
    camera(60, block(29, 29, 2));
    settle();
    check(there("changed", 30, 30), "it works again");
    bs_drop_screen(s, 760);
    settle();
    check(c->screen().empty() && !c->atom("changed").x && c->world().vis.lists.empty(), "the console closes");
    bs_set_turf(s, 30, 29, 2, 2), bs_set_atom(s, 740, 31, 31, 2, 62);
    settle();
    check(c->tile(30, 29, 2).name == "floor", "and nothing is sent for it");
    bs_set_screen(s, 760, 60, "CAMERA_MAP:1,1");
    settle();
    check(c->tile(30, 29, 2).name == "wall" && there("changed", 31, 31), "opened again, as it is now");
    bs_drop_screen(s, 760), bs_drop_atom(s, 740), bs_drop_atom(s, 741), bs_drop_atom(s, 801);
    settle();

    // ---- the player looks from somewhere else than their body ----
    bs_verb call{};
    call.name = "call", call.category = "IC";
    bs_set_verb(s, 40, &call);
    const uint32_t calls[] = {40};
    bs_look body{};
    body.icon = icon, body.name = body.icon_state = "body", body.dir = 2, body.layer = 4, body.rgba = 0xffffffff;
    body.transform[0] = body.transform[4] = 1, body.verbs = calls, body.verb_count = 1;
    bs_set_look(s, 50, &body);
    define(51, "closet", icon, 3);
    const auto called = [&] {
        got.clear();
        const bool sent = c->command("call");
        turn(10);
        return sent && got.size() == 1 && got[0].kind == BS_VERB && got[0].id == 40 && got[0].over == BS_OVER_SELF;
    };
    const auto closetAt = [&](int x) { return crate() && crate()->look.name == "closet" && crate()->x == x; };
    bs_set_atom(s, 730, 49, 48, 1, 51);
    bs_set_carried(s, 720, 3);
    bs_set_self(s, 9, 0, 0, 0, 50, 0, 0), bs_set_eye(s, BS_OVER_ATOM, 730, 49, 48, 1);
    settle();
    check(eyeAt(49, 48) && closetAt(49) && !me().x, "in a closet, which is drawn");
    check(called() && c->carries("box", false), "with the verbs of the body, and what it carries");
    bs_set_atom(s, 730, 50, 48, 1, 51), bs_set_eye(s, BS_OVER_ATOM, 730, 50, 48, 1);
    settle();
    check(eyeAt(50, 48) && closetAt(50) && !me().x, "the closet moves");
    bs_set_self(s, 9, 48, 48, 1, 50, 0, 0), bs_set_eye(s, BS_OVER_ATOM, 730, 50, 48, 1);
    settle();
    check(eyeAt(50, 48) && me().x == 48 && me().look.name == "body", "the body beside it, not at the eye");
    bs_set_self(s, 9, 47, 48, 1, 50, 0, 0);
    settle();
    check(eyeAt(50, 48) && me().x == 47, "it walks, and the picture stays");
    bs_set_turf(s, 14, 44, 1, 2);
    bs_set_atom(s, 731, 15, 45, 1, 51), bs_set_eye(s, BS_OVER_ATOM, 731, 15, 45, 1);
    settle();
    check(eyeAt(15, 45) && tile(14, 44) == "wall" && tile(8, 38) == "floor" && closetAt(15) && !me().x && called(),
          "the eye far from the body");
    up = false, c.reset();
    turn(20);
    join = std::thread([&] {
        c = play::Fugue::join(bs_port(s), dir + "/fugue", error, measure);
        up = true;
    });
    while (!up) turn(1);
    join.join();
    if (!c) return std::printf("FAIL no login: %s\n", error.c_str()), 1;
    turn(10);
    settle(80);
    check(eyeAt(15, 45) && closetAt(15) && !me().x && called(), "and so after joining again");
    bs_drop_atom(s, 730), bs_drop_atom(s, 731), bs_drop_carried(s, 720);
    bs_set_self(s, 9, 48, 48, 1, 50, 0, 0), bs_set_eye(s, BS_OVER_SELF, 0, 48, 48, 1);
    settle();
    check(eyeAt(48, 48) && me().x == 48 && !crate() && called(), "back in the body");

    // A crowd: what leaves the map is remembered for a while, but not all of it for ever.
    constexpr uint32_t kCrowd = 3000;
    auto records = [&] { return c->world().atoms.size(); };
    auto placed = [&] {
        return std::ranges::count_if(c->world().atoms, [](const auto& a) { return a.second.hasPos; });
    };
    const size_t known = records();
    const auto alone = placed();
    for (uint32_t i = 0; i < kCrowd; i++) bs_set_atom(s, 5000 + i, int(44 + i % 9), int(44 + i / 9 % 9), 1, 3);
    settle(60);
    check(placed() == alone + kCrowd && records() == known + kCrowd, "a crowd in view");
    bs_set_self(s, 9, 12, 12, 1, 5, 0, 0), bs_set_eye(s, BS_OVER_SELF, 0, 12, 12, 1);
    settle(60);
    check(placed() < kCrowd / 2 && records() <= known + 2000, "the crowd out of view, a part of it forgotten");
    bs_set_self(s, 9, 48, 48, 1, 5, 0, 0), bs_set_eye(s, BS_OVER_SELF, 0, 48, 48, 1);
    settle(60);
    check(placed() == alone + kCrowd && records() == known + kCrowd, "and all of it back");
    for (uint32_t i = 0; i < kCrowd; i++) bs_drop_atom(s, 5000 + i);
    settle(60);
    check(placed() == alone && records() == known, "the crowd gone");

    int wrong = 0;
    for (const auto& [vw, vh, id] : {std::tuple{21, 15, 2u}, {15, 15, 1u}, {31, 31, 2u}}) {
        w.view_w = vw, w.view_h = vh;
        bs_set_world(s, &w);
        for (int y = 2; y <= 60; y++)
            for (int x = 2; x <= 60; x++) bs_set_turf(s, x, y, 1, id);
        bs_set_self(s, 9, 30, 30, 1, 5, 0, 0), bs_set_eye(s, BS_OVER_SELF, 0, 30, 30, 1);
        settle();
        for (int y = 30 - vh / 2; y <= 30 + vh / 2; y++)
            for (int x = 30 - vw / 2; x <= 30 + vw / 2; x++) wrong += tile(x, y) != (id == 1 ? "floor" : "wall");
        wrong += c->world().bounds.viewW != vw || c->world().bounds.viewH != vh;
    }
    check(!wrong, "views of other sizes, with every turf in them");
    const int64_t tickBefore = c->world().tickNanos;
    w.tick_ms = 1000.f / 30;
    bs_set_world(s, &w);
    settle();
    check(tickBefore != 33'000'000 && c->world().tickNanos == 33'000'000 && c->world().frameNanos == 33'000'000,
          "a tick rate set after the player is in");
    c.reset();
    got.clear();
    turn(20);
    check(got.size() == 1 && got[0].kind == BS_LEFT, "the player leaves");
    bs_close(s);
    std::puts(failed ? "FAIL" : "PASS");
    return failed != 0;
}
