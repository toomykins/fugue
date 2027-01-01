// Plays in world/od.dm, on an OpenDream server, through the bridge. Usage: odtest <port> <dir> [again]
// again: only looks whether the player is in, with the map and a verb.
#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <vector>

#include "check.h"
#include "play.h"

using play::Atom, play::Effect, play::Event, play::Mouse, play::Spot;

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    auto join = [&] { return play::Fugue::join(uint16_t(std::atoi(argv[1])), argv[2], error); };
    auto c = join();
    if (!c) return std::printf("FAIL no login: %s\n", error.c_str()), 1;
    std::vector<std::string> chat;
    auto tile = [&](int x, int y) { return c->tile(x, y).name; };
    auto find = [&](const char* name) { return c->atom(name); };  // x is 0 when there is none
    auto at = [&](const char* name, int x, int y) {
        const Atom a = find(name);
        return a.x == x && a.y == y;
    };
    auto times = [&](const char* what) {
        return std::ranges::count_if(chat, [&](auto& l) { return l.find(what) != l.npos; });
    };
    auto said = [&](const char* what) { return times(what) > 0; };
    auto me = [&] { return c->me(); };
    auto meAt = [&](int x, int y) { return me().x == x && me().y == y; };
    auto eyeAt = [&](int x, int y) { return c->eyeX() == x && c->eyeY() == y; };
    auto turn = [&] {
        c->run(5);
        while (auto line = c->chat()) chat.push_back(*line);
    };
    auto until = [&](const char* what, const std::function<bool()>& ok) {
        for (int i = 0; i < 3000 && !ok(); i++) turn();
        check(ok(), what);
    };
    auto run = [&](const char* line) { return c->command(line); };
    until("own mob at 8,6", [&] { return meAt(8, 6) && me().look.name.ends_with("player"); });
    if (std::string(argv[argc - 1]) == "again") {
        until("the map of the server that took its place",
              [&] { return at("crate", 10, 6) && tile(7, 7) == "wall" && tile(6, 6) == "floor"; });
        until("its verbs", [&] { return run("whoami"); });
        until("and one that runs", [&] { return said("CLIENT 1"); });
        for (auto& l : chat) std::printf("chat %s\n", l.c_str());
        return std::puts(failed ? "FAILED" : "PASS"), failed != 0;
    }
    const auto& bounds = c->world().bounds;
    until("map and view", [&] { return bounds.maxX == 15 && bounds.maxY == 11 && bounds.viewW == 7; });
    std::printf("world %dx%d, view %d\n", int(bounds.maxX), int(bounds.maxY), int(bounds.viewW));
    until("floor and wall", [&] { return tile(6, 6) == "floor" && tile(7, 7) == "wall"; });
    until("crate: place, offset and dir", [&] {
        const Atom a = find("crate");
        return a.x == 10 && a.y == 6 && a.pixelX == 5 && a.pixelY == -3 && a.dir == 4;
    });
    until("crate: icon, colour, layer, overlay", [&] {
        const play::Look l = find("crate").look;
        if (l.icon == play::kNone || l.overlays.size() != 1) return false;
        const play::Look hat = c->look(l.overlays[0]);
        return l.rgba == 0x800080ff && l.layer == 3.5f && hat.icon == l.icon && hat.state == "hat" && hat.layer < 0;
    });
    check(!find("hidden").x, "an invisible obj is not sent");
    until("filters", [&] {
        const auto f = find("filtered").look.filters;
        return f.size() >= 5 && f[0].type == 2 && f[0].size == 2 && f[0].rgba == 0x800000ff && f[1].type == 7 &&
               f[1].x == 3 && f[1].flags == 1 && f[1].source == "*mask" && f[1].icon == play::kNone && f[2].type == 6 &&
               f[2].x == 1 && f[2].y == -2 && f[2].size == 3 && f[2].repeat == 4 && f[2].offset == 5 &&
               f[2].falloff == .5f && f[3].type == 14 && f[3].rgba == 0xc8302010 && f[3].offset == 1 &&
               f[4].type == 2 && f[4].rgba == 0xff00ff00;
    });
    if (argc < 4)
        until("filters with an icon and with a matrix", [&] {
            const play::Look l = find("filtered").look;
            const auto& f = l.filters;
            return f.size() == 7 && f[5].type == 7 && f[5].icon == l.icon && f[6].type == 9 && f[6].matrix[1] == 1 &&
                   f[6].matrix[4] == 1 && f[6].matrix[0] == 0 && f[6].matrix[15] == 1;
        });
    until("text", [&] { return said("hello <b>bridge</b>"); });
    auto hud = [&](const char* place) {
        const auto screen = c->screen();
        if (!*place) return screen.empty();
        if (screen.size() != 1) return false;
        const play::Look& l = screen.begin()->second;
        return l.icon != play::kNone && l.name == "hud" && l.screenLoc == place;
    };
    until("a HUD object", [&] { return hud("2:4,CENTER+1"); });
    if (const auto screen = c->screen(); !screen.empty())
        c->click({Spot::Atom, screen.begin()->first}, {7, 7, 2, 5, 7, 7});
    until("a click on it", [&] { return said("HUD 7"); });
    until("it moves", [&] { return hud("3,1 to 4,1"); });

    auto listed = [&](const char* name, const char* category, bool hidden) {
        for (const auto& v : c->verbs())
            if (v.name == name)
                return v.category == category && ((v.flagWord() & fugue::model::kVerbFlagHidden) != 0) == hidden;
        return false;
    };
    until("the mob's verbs", [&] { return listed("shout", "IC", false) && listed("secret", "", true); });
    until("the client's verb", [&] { return listed("whoami", "OOC", false); });
    check(run("whoami") && run("shout \"h\xc3\xa9llo there\"") && run("add 2 3") && run("poke crate"), "command lines");
    until("the client's verb runs", [&] { return said("CLIENT 1"); });
    until("a verb with text", [&] { return said("SHOUT h\xc3\xa9llo there"); });
    until("a verb with numbers", [&] { return said("SUM 5"); });
    until("a verb on an obj", [&] { return said("POKE /obj/crate"); });
    run("secret");
    until("the HUD object goes", [&] { return hud(""); });
    run("take");
    until("what the player carries", [&] { return c->carries("wallet", false); });
    run("fold");
    until("a verb of it", [&] { return said("FOLD 1"); });
    run("take");
    until("the same in the HUD", [&] { return c->carries("wallet", true); });
    run("fold");
    until("and its verb", [&] { return std::ranges::count(chat, "FOLD 1") == 2; });
    run("take");
    until("dropped", [&] { return !c->carries("wallet", false) && !c->carries("wallet", true); });
    auto front = [&](const char* name) {
        const auto screen = c->screen();
        return screen.size() == 2 && screen.rbegin()->second.name == name;
    };
    run("stack");
    until("two of them", [&] { return front("second"); });
    run("stack");
    until("what is put back comes in front", [&] { return front("first"); });
    run("stack");
    until("both go", [&] { return hud(""); });

    Event e;
    std::string link;  // a server may deliver one before what it sent earlier
    auto next = [&](Event::Kind kind) {
        for (int i = 0; i < 3000; i++) {
            while (auto got = c->event()) {
                e = std::move(*got);
                if (e.kind == Event::Link) link = e.value;
                if (e.kind == kind) return true;
            }
            turn();
        }
        return false;
    };
    run("ask");
    check(next(Event::Alert) && e.title == "Question" && e.text == "Which one?" && e.choices.size() == 2, "alert");
    c->answer(e, "Blue");
    until("its answer", [&] { return said("ALERT Blue"); });
    check(next(Event::Input) && e.title == "Name" && e.value == "nobody" && e.types & 4 && !e.list, "input as text");
    c->answer(e, "some \"one\"");
    until("its answer", [&] { return said("TEXT some \"one\""); });
    check(next(Event::Input) && e.types & 8 && e.value == "5", "input as num");
    c->answer(e, "41");
    until("its answer", [&] { return said("NUM 42"); });
    check(next(Event::Input) && e.list && e.choices.size() == 3 && e.choices[1] == "two words", "input from a list");
    c->answer(e, "two words");
    until("its answer", [&] { return said("PICK two words"); });
    check(next(Event::Input) && e.types & 0x80, "input that may be cancelled");
    c->answer(e, {});
    until("its answer", [&] { return said("NONE 1"); });
    // Only some servers take one; the others get null at once
    const std::string gift(1200000, 'g');
    bool asked = false;
    until("a file from the player", [&] {
        while (auto got = c->event())
            if (got->kind == Event::Input && got->types & 0x10)
                c->answerFile(*got, "gift.txt", {gift.begin(), gift.end()}), asked = true;
        return said(asked ? "FILE gift.txt 1200000" : "FILE none");
    });
    std::printf("     %s\n", asked ? "the server took it" : "this server takes none");
    if (argc < 4) {
        auto has = [&](const char* name) { return std::ranges::count(e.choices, name) > 0; };
        c->menu("speak");
        check(next(Event::Input), "a verb with a list");
        const bool lists = e.list;  // only some servers say what is in one
        if (lists) check(e.choices.size() == 2 && has("one tongue") && has("it's another"), "and what is in it");
        c->answer(e, "it's another");
        check(next(Event::Input) && e.list && has("a Stranger"), "the mobs in view");
        c->answer(e, "a Stranger");
        until("the verb with what was picked", [&] { return said("SPEAK it's another /mob/stranger"); });
        if (lists) {
            run("speak something-else a-stranger");
            until("what is not in the list is refused",
                  [&] { return said("Sorry, the following is not valid: something-else"); });
        }
        c->menu("speak");
        if (next(Event::Input)) c->answer(e, "one tongue");
        if (next(Event::Input)) c->answer(e, "player");
        until("and with the player", [&] { return said("SPEAK one tongue /mob/player"); });
    }

    {
        run("keep");
        std::map<std::string, std::string> kept;
        until("files to keep", [&] {
            while (auto got = c->event())
                if (got->kind == Event::SaveFile) kept[got->name] = std::string(got->data.begin(), got->data.end());
            return kept.size() == 2;
        });
        check(kept["kept pic.png"].find("PNG") == 1 && kept["notes.txt"] == "keep these\n", "and what is in them");
    }

    run("page");
    check(next(Event::PageFile) && e.name == "pic.png" && e.data.size() > 8 && e.data[1] == 'P', "a page's file");
    check(next(Event::Page) && e.name == "page" && e.w == 320 && e.text.find("<h2>Page") == 0, "the page");
    const std::string html = e.kind == Event::Page ? e.text : "";
    const size_t href = html.find("byond://");
    check(next(Event::Output) && e.name == "page.browser:fill", "output to it");
    check(next(Event::Winset) && e.name == "page" && e.value == "title=Hello", "winset");
    check((!link.empty() || next(Event::Link)) && link == "https://example.com/", "link");
    run("repage");
    check(next(Event::Page) && e.text == "again" && e.w == 0, "another page in it, which keeps its size");
    if (href != html.npos) c->topic(html.substr(href, html.find('\'', href) - href));
    until("a link", [&] { return said("TOPIC 1 a b"); });
    run("query");
    check(next(Event::Winget) && e.name == "page" && e.value == "size", "winget");
    c->answer(e, "320x240");
    until("its answer", [&] { return said("GET 320x240"); });
    check(next(Event::Winexists) && e.name == "page", "winexists");
    c->answer(e, "MAIN");
    until("its answer", [&] { return said("EXISTS MAIN"); });

    std::string last;
    auto info = [&](const char* want) {
        const play::Tab t = c->tab();
        std::string s;
        for (size_t i = 0; i < t.names.size(); i++) s += (int(i) == t.selected ? "*" : "") + t.names[i] + " ";
        for (const auto& row : t.rows) s += "|" + row.name + "=" + row.value;
        for (size_t at; (at = s.find("=the ")) != s.npos;)
            s.erase(at + 1, 4);  // vgstation's fork leaves the article out
        if (last != s) std::printf("panel %s\n", s.c_str());
        last = s;
        return s == want;
    };
    until("the info panel", [&] { return info("*Status Things |Count=0|Place=8,6"); });
    run("count");
    until("rows come between", [&] { return info("*Status Things |Count=1|=between|=between|Place=8,6"); });
    run("count");
    until("and go", [&] { return info("*Status Things |Count=2|Place=8,6"); });
    check(c->selectTab(1), "another tab");
    until("its rows, which are atoms", [&] { return info("Status *Things |Thing=crate|Thing=hidden|last=row"); });
    if (const auto rows = c->tab().rows; rows.size() == 3 && rows[1].atom)
        c->clickRow(*rows[1].atom, {.ctrl = true, .middle = true});
    until("a click on one", [&] { return said("STAT hidden ctrl 1"); });
    c->selectTab(0);
    until("back again", [&] { return info("*Status Things |Count=2|Place=8,6"); });
    run("things");
    until("the world picks a tab", [&] { return info("Status *Things |Thing=crate|Thing=hidden|last=row"); });
    c->selectTab(2);
    until("a tab of verbs has no rows", [&] { return info("Status Things "); });

    run("noise");
    std::string heard;
    until("sounds", [&] {
        while (auto f = c->effect()) {
            char line[80];
            std::snprintf(line, sizeof line, "%s:%d:%d:%.1f ", f->kind == Effect::Sound ? "play" : "stop", f->channel,
                          f->repeat, f->volume);
            if (f->kind == Effect::Sound || f->kind == Effect::SoundStop) heard += line;
        }
        return heard == "play:5:1:0.2 play:700:0:0.5 stop:5:0:0.0 ";
    });
    until("the world asks what plays", [&] { return said("PLAYING 1"); });

    auto held = [&](const Spot& by) {
        const auto v = c->held(by);
        return v.size() == 1 ? v[0] : play::kNone;
    };
    auto prop = [&] { return Spot{Spot::Atom, find("prop").key}; };
    until("vis_contents of an obj and a turf, and what that holds", [&] {
        const uint32_t badge = held(prop());
        return badge != play::kNone && badge == held({Spot::Turf, 0, 6, 5}) && held({Spot::Atom, badge}) != play::kNone;
    });
    run("show");
    std::vector<std::string> ran;
    auto shows = [&](const std::string& want) {
        while (auto f = c->effect()) {
            std::string line = std::string(f->kind == Effect::Flick ? "flick " : "animate ") +
                               (f->key == c->self() ? "me " : "") + f->state + std::to_string(f->x);
            for (const auto& each : f->steps) {
                const play::Look from = c->look(each.from), to = c->look(each.to);
                char step[120];
                std::snprintf(step, sizeof step, " %d,%d,%d,%g>%d,%d,%d,%g:%g:%d:%d", from.pixelX, from.pixelY,
                              int(from.rgba >> 24), double(from.transform[0]), to.pixelX, to.pixelY, int(to.rgba >> 24),
                              double(to.transform[0]), each.ms, each.loop, each.easing);
                line += step;
            }
            ran.push_back(line);
        }
        return std::ranges::find(ran, want) != ran.end();
    };
    until("an animation of two steps, without end",
          [&] { return shows("animate 0 0,0,255,1>16,0,100,1:300:-1:1 16,0,100,1>16,0,100,2:400:1:0"); });
    until("one of the player", [&] { return shows("animate me 0 0,0,255,1>0,8,255,1:200:1:0"); });
    until("flicks", [&] { return shows("flick hat0") && shows("flick me player0") && shows("flick wall5"); });
    until("images on an obj, a turf and the player", [&] {
        std::set<std::string> on;
        for (const auto& [id, i] : c->images()) {
            std::string where = std::to_string(i.x);
            for (const Atom& a : c->atoms())
                if (a.key == i.key) where = a.look.name;
            on.insert(i.look.state + (i.look.instead ? "!" : "") + (i.look.icon == play::kNone ? "?" : "") + " " +
                      where);
        }
        return on == std::set<std::string>{"wall! prop", "cross player", "cross 6"};
    });
    until("what it leaves is the look, of the obj", [&] {
        const Atom a = find("prop");
        return a.pixelX == 16 && a.look.transform[0] == 2;
    });
    until("and of the turf", [&] { return c->tile(5, 5).rgba == 0xff00ff00; });
    run("hide");
    until("images and vis_contents go", [&] { return c->images().empty() && held(prop()) == play::kNone; });
    until("and the animation stops", [&] { return shows("animate 0"); });
    for (auto& l : ran) std::printf("ran %s\n", l.c_str());

    c->move(2);
    until("a step", [&] { return meAt(8, 5) && said("MOVE 8,5"); });
    Mouse m{9, 9, 6, 5, 9, 9};
    c->click({Spot::Atom, find("crate").key, 10, 6}, m);
    until("a click on an obj", [&] { return said("CLICK /obj/crate icon 9"); });
    until("the obj moves", [&] { return find("crate").x == 9; });
    until("a turf changes", [&] { return tile(6, 6) == "lava"; });
    m.shift = true;
    c->click({Spot::Turf, 0, 6, 5}, m);
    until("a shift-click on a turf", [&] { return said("TURF 6,5 shift 1"); });
    if (argc < 4) {
        const Spot handle{Spot::Atom, find("handle").key, 10, 4}, floor{Spot::Turf, 0, 10, 5};
        m.shift = false;
        // Only some servers know presses, and with them drags and the wheel
        c->doubleClick(handle, m);
        until("a double click", [&] { return said("DOUBLE  9") && said("CLICK 2  9"); });
        const bool presses = said("DOWN mapwindow.map 9");
        std::printf("     %s\n", presses ? "the server knows presses" : "this server knows no presses");
        if (presses) until("a release", [&] { return said("UP mapwindow.map 9"); });
        c->click(handle, m, play::Fugue::Press);
        m.iconX = 11;
        c->drag(handle, floor, m);
        m.iconX = 12;
        c->drag(handle, floor, m);
        c->drop(handle, floor, m);
        until("a drop on a turf", [&] { return said("DROP the floor 12") || said("DROP floor 12"); });
        if (presses)
            check(said("floor 11") && !said("DRAG the floor 12") && !said("DRAG floor 12"), "and a drag before it");
        c->drop(handle, {}, m);
        until("a drop on nothing", [&] { return said("DROP  "); });
        c->hover(handle, m);
        until("the pointer comes", [&] { return said("ENTER  12"); });
        m.iconX = 13;
        c->hover(handle, m);
        until("and moves", [&] { return said("MOVED  13"); });
        check(!said("EXIT"), "and is still there");
        c->hover(floor, m);
        until("and leaves", [&] { return said("EXIT"); });
        c->wheel(floor, m, -1);
        if (presses) until("the wheel", [&] { return said("WHEEL the floor -120") || said("WHEEL floor -120"); });

        // The eye is not on the player's mob. The servers that know presses also say which mob that is.
        auto runs = [&](const char* line, const char* says) {
            const auto before = times(says);
            until(says, [&] { return run(line) || times(says) > before; });
            until("which runs", [&] { return times(says) > before; });
        };
        run("take");
        until("something to carry", [&] { return c->carries("wallet", false); });
        run("enter 1");
        until("in a closet, which is drawn", [&] { return at("closet", 12, 9) && !me().x && c->eyeX() == 12; });
        runs("shout inside", "SHOUT inside");
        run("home");
        until("out of it", [&] { return meAt(8, 5) && c->eyeX() == 8; });
        run("enter 0");
        until("the closet is the eye", [&] { return eyeAt(12, 9); });
        if (presses) {
            until("and is drawn, without the player", [&] { return at("closet", 12, 9) && !me().x; });
            runs("shout unseen", "SHOUT unseen");
            check(c->carries("wallet", false) && !c->carries("player", false), "what the player carries there");
            runs("fold", "FOLD 1");
        } else {
            std::puts("     this server does not say which mob is the player's: the eye passes for it");
            until("and passes for the player", [&] { return me().look.name == "closet" && !run("shout unseen"); });
        }
        // Who is drawn there: the closet, or the player that the server takes it for
        auto inside = [&](const char* name, int x, int y) {
            return eyeAt(x, y) && (presses ? at(name, x, y) && !me().x : meAt(x, y) && me().look.name == name);
        };
        runs("hatch", "HATCH closet");
        run("fate moves");
        until("the closet moves, with the player in it", [&] { return inside("closet", 11, 9); });
        runs("hatch", "HATCH closet");
        run("fate other");
        until("straight into another one", [&] { return inside("wardrobe", 3, 9); });
        runs("hatch", "HATCH wardrobe");
        run("home");
        until("out again", [&] { return meAt(8, 5) && me().look.name.ends_with("player"); });
        run("watch 1");
        until("the eye on another mob", [&] { return eyeAt(4, 4); });
        if (presses) {
            until("which is drawn, and the player too", [&] { return at("lens", 4, 4) && meAt(8, 5); });
            until("the sight of the player's mob",
                  [&] { return int(c->world().sight) == 16 && c->world().seeInvisible == 60 && find("hidden").x; });
            runs("shout from afar", "SHOUT from afar");
            run("watch 2");
            until("on another level", [&] { return c->tile(5, 4, 2).name == "lava" && at("lens", 4, 4) && !me().x; });
            check(!find("crate").x && int(c->world().sight) == 16, "with nothing of the first");
            runs("shout from above", "SHOUT from above");
        } else {
            until("and passes for the player",
                  [&] { return me().look.name == "lens" && c->world().seeInvisible == 5; });
        }
        run("home");
        until("back home", [&] {
            return meAt(8, 5) && me().look.name.ends_with("player") && c->eyeX() == 8 && find("crate").x &&
                   !int(c->world().sight) && !c->world().seeInvisible && !find("hidden").x;
        });
        runs("shout here", "SHOUT here");
        // Without an eye the server shows nothing, and the picture stays where it was
        auto blind = [&](const char* what, const char* line, const char* says) {
            until(what, [&] { return !find("crate").x && !find("handle").x; });
            if (presses)
                runs(line, says);
            else
                until("and nobody passes for the player", [&] { return !me().x && !run(line); });
        };
        auto back = [&] {
            run("home");
            until("and back",
                  [&] { return meAt(8, 5) && eyeAt(8, 5) && me().look.name.ends_with("player") && find("crate").x; });
        };
        run("fate null");
        until("no eye", [&] { return said("FATE null no eye"); });
        blind("nothing to see", "shout no eye", "SHOUT no eye");
        check(eyeAt(8, 5), "the picture stays");
        back();
        run("fate away");
        until("the eye on an obj", [&] { return eyeAt(7, 4); });
        run("fate deleted");
        until("which is deleted", [&] { return said("FATE deleted no eye"); });
        blind("nothing to see once more", "shout eye gone", "SHOUT eye gone");
        back();
        runs("shout with an eye", "SHOUT with an eye");
        run("take"), run("take");
    }
    if (argc < 4) {
        // The turfs x0..x0+2, y0..y0+2 are the camera's picture; x0 0: it has none
        auto sees = [&](int x0, int y0, int z) {
            const auto screen = c->screen();
            if (screen.size() != 1 || screen.begin()->second.screenLoc != "CAMERA_CONSOLE_[0X1]_MAP:1,1") return false;
            const auto turfs = c->turfsHeld(screen.begin()->first);
            return !x0 ? turfs.empty() : turfs.size() == 9 && std::ranges::all_of(turfs, [&](const auto& t) {
                                             return t[0] >= x0 && t[0] < x0 + 3 && t[1] >= y0 && t[1] < y0 + 3 &&
                                                    t[2] == z && c->tile(t[0], t[1], t[2]).name != "?";
                                         });
        };
        auto walks = [&](int x, int y) { return at("walker", x, y) && find("walker").z == 2; };
        run("camera look");
        if (!std::getenv("VIS_TURFS")) {
            until("a camera, of whose turfs the server says nothing", [&] { return sees(0, 0, 0); });
        } else {
            until("a camera on another level",
                  [&] { return sees(4, 4, 2) && walks(5, 5) && c->tile(5, 4, 2).name == "lava"; });
            run("camera change");
            until("things move and change there", [&] {
                const auto& lists = c->world().vis.lists;
                const auto it = lists.find(fugue::model::VisContents::turf(5, 5, 1));
                return walks(6, 5) && c->tile(4, 4, 2).name == "wall" && it != lists.end() &&
                       it->second.members.size() == 1 && it->second.members[0].childIdentity;
            });
            run("camera leave");
            until("something leaves the picture", [&] { return !find("walker").x; });
            run("camera back");
            until("and comes back", [&] { return walks(4, 6); });
            run("camera near");
            until("a camera close by", [&] { return sees(6, 4, 1) && !find("walker").x; });
            run("camera fail");
            until("one that fails", [&] { return sees(0, 0, 0); });
            run("camera far");
            until("it works again", [&] { return sees(4, 4, 2) && walks(4, 6); });
        }
        run("camera close");
        until("the console closes", [&] { return hud("") && !find("walker").x; });
        run("camera leave"), run("camera far"), run("camera look");
        until("and opens again",
              [&] { return std::getenv("VIS_TURFS") ? sees(4, 4, 2) && !find("walker").x : sees(0, 0, 0); });
        run("camera close");
        until("and closes", [&] { return hud(""); });
    }
    c->click({Spot::Atom, find("crate").key, 9, 6}, m);
    until("the obj is deleted", [&] { return !find("crate").x; });
    c.reset();
    for (auto& l : chat) std::printf("chat %s\n", l.c_str());
    chat.clear();
    c = join();
    check(c != nullptr, "joins again");
    if (!c) return 1;
    until("the info panel starts over", [&] { return info("*Status Things |Count=2|Place=8,6"); });
    until("has its body back", [&] { return meAt(8, 6) && tile(6, 6) == "lava"; });
    const int64_t tick = c->world().tickNanos;
    check(tick != 33'000'000 && run("hurry"), "the world changes its tick rate");
    until("and the player is told", [&] { return c->world().tickNanos == 33'000'000; });
    for (auto& l : chat) std::printf("chat %s\n", l.c_str());
    std::puts(failed ? "FAILED" : "PASS");
    return failed != 0;
}
