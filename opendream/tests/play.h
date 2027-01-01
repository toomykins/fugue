// A player of Fugue without a window, for the tests that play through the bridge: the session, the model and the input
// that the game window has, driven by calls instead of a mouse and a keyboard. Everything happens on the caller's thread.
#pragma once
#include <array>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "app/choicefetches.h"
#include "model/appgc.h"
#include "model/resync.h"
#include "model/verbmenu.h"
#include "model/world.h"
#include "net/input.h"
#include "net/session.h"
#include "net/upload.h"

namespace play {
namespace enc = fugue::proto::enc;
using fugue::Bytes;
using fugue::ByteSpan;

constexpr uint32_t kMob = fugue::model::kRegistryA;  // set in the key of a mob, clear in that of an obj
constexpr uint32_t kNone = 0xffffffff;               // no icon, or no atom

struct Filter {
    int type = 0;  // BYOND's number
    uint32_t icon = kNone, flags = 0, rgba = 0;
    float size = 0, x = 0, y = 0, offset = 0, repeat = 0, falloff = 0;
    std::array<float, 20> matrix{};
    std::string source;
};
struct Look {
    std::string name = "?", state, screenLoc;
    uint32_t icon = kNone;  // a resource
    std::vector<uint32_t> overlays;
    int pixelX = 0, pixelY = 0, visFlags = 0;
    bool instead = false;        // as an image, it is drawn instead of what it is on
    int ownDir = 0;              // as an overlay, the dir it keeps whatever its owner faces; 0 = its owner's
    uint32_t rgba = 0xffffffff;  // r in the low byte
    float layer = 0;
    std::array<float, 6> transform{1, 0, 0, 0, 1, 0};
    std::vector<Filter> filters;
};
// On the map; x is 0 for one that is not. Its offsets and dir are those the server sent beside its look.
struct Atom {
    uint32_t key = kNone;
    int x = 0, y = 0, dir = 0, pixelX = 0, pixelY = 0;
    Look look;
    int z = 0;
};
struct Image {
    uint32_t key = kNone;  // the atom it is on
    int x = 0, y = 0;      // or the turf
    Look look;
};
struct Spot {
    enum Over { Nothing, Turf, Atom } over = Nothing;
    uint32_t key = 0;
    int x = 0, y = 0;  // the turf, or where the atom is; 0 for one on the screen
};
struct Mouse {
    int iconX = 0, iconY = 0, screenX = 0, screenY = 0, screenPX = 0, screenPY = 0;  // all from 1
    bool ctrl = false, shift = false, middle = false;
};
// Something that happens once.
struct Effect {
    enum Kind { Sound, SoundStop, Flick, Animate, AnimateImage } kind = Sound;
    uint32_t key = 0;  // the atom, or an image's id
    int x = 0, y = 0;  // or the turf
    std::string state;
    struct Step {
        uint32_t from = 0, to = 0;
        double ms = 0, delayMs = 0;
        int loop = 0, easing = 0;
    };
    std::vector<Step> steps;  // of an animation; none when it is over
    bool replaces = false;    // the steps do not follow on those still running
    int channel = 0, repeat = 0;
    double volume = 0;
    uint32_t ordinal = 0;  // a sound's place in the list of resources
};
// What the world asks of the player's interface.
struct Event {
    enum Kind { Alert, Input, SaveFile, PageFile, Page, Output, Link, Winset, Winget, Winexists } kind = Alert;
    uint32_t id = 0, types = 0;  // types: BYOND's input mask
    std::string title, text, value, name;
    std::vector<std::string> choices;
    bool list = false;
    int w = 0;  // of a page, 0 when it does not say
    Bytes data;
};
struct Tab {
    struct Row {
        std::string name, value;
        std::optional<enc::AtomRef> atom;
    };
    std::vector<std::string> names;
    int selected = 0;
    std::vector<Row> rows;
};

class Fugue {
public:
    using Measure = fugue::net::Session::TextMeasure;
    // Null when it does not get in, with the reason in error. dir is this player's own folder.
    static std::unique_ptr<Fugue> join(uint16_t port, const std::string& dir, std::string& error, Measure measure = {});
    ~Fugue();

    void run(int ms);  // or a little longer, while there is more to read

    const fugue::model::World& world() const { return model_.world(); }
    int eyeX() const { return world().haveEye ? world().eyeX : 0; }
    int eyeY() const { return world().haveEye ? world().eyeY : 0; }
    uint32_t self() const { return world().haveSelf ? world().selfRef | kMob : kNone; }
    Look look(uint32_t appid) const;
    Look tile(int x, int y, int z = 1) const;
    std::vector<Atom> atoms() const;           // all that are on the map, the player too
    Atom atom(const std::string& name) const;  // one of them, not the player
    Atom me() const;
    std::map<uint32_t, Image> images() const;
    std::vector<uint32_t> held(const Spot& by) const;              // the atoms in its vis_contents
    std::vector<std::array<int, 3>> turfsHeld(uint32_t by) const;  // and the turfs, x, y and z of each
    std::map<uint32_t, Look> screen() const;  // the HUD, by the atom, those put there last at the end
    // Whether an atom of that name is in the player's body, and on the screen too or not
    bool carries(const std::string& name, bool onScreen) const;

    bool move(int dir);
    // As many of these as the world has asked for
    enum { Press = 1, Release = 2, Click = 4, All = 7 };
    void click(const Spot& on, const Mouse& m, int what = All);
    void doubleClick(const Spot& on, const Mouse& m);
    void drag(const Spot& from, const Spot& over, const Mouse& m) { drag(from, over, m, false); }
    void drop(const Spot& from, const Spot& on, const Mouse& m) { drag(from, on, m, true); }
    void hover(const Spot& on, const Mouse& m);
    void wheel(const Spot& on, const Mouse& m, int notches);
    void topic(const std::string& href);

    bool command(const std::string& line);  // whether it was sent
    void menu(const std::string& verb);     // the same verb from a menu: what it needs is asked for in Input events
    std::vector<fugue::model::VerbDef> verbs() const;

    std::optional<std::string> chat();  // the next line, with its markup
    std::optional<Event> event();
    std::optional<Effect> effect();
    void answer(const Event& e, const std::optional<std::string>& value);
    void answerFile(const Event& e, const std::string& name, Bytes data);

    Tab tab() const;
    bool selectTab(int n);
    void clickRow(const enc::AtomRef& atom, const Mouse& m);

private:
    Fugue(uint16_t port, const std::string& dir, Measure measure);
    void frame(uint16_t type, ByteSpan body);
    void noteUi(uint16_t type, ByteSpan body);
    void noteEffect(uint16_t type, ByteSpan body);
    void noteAnimation(const fugue::proto::Animate& m);
    void winget(ByteSpan body);
    void pump();
    bool arrived(uint32_t ordinal);
    void drag(const Spot& from, const Spot& over, const Mouse& m, bool drop);
    enc::ClickCmd mouse(const Spot& on, const Mouse& m) const;
    void sendMouse(Bytes b);

    using Candidates = std::vector<fugue::net::SrcCandidate>;
    Candidates candidates(const std::vector<fugue::model::VerbSrcCandidate>& in) const;
    fugue::net::InputModel::ArgResolver arguments() const;
    fugue::net::CommandResult parse(const std::string& line, bool dialogs) const;
    bool finish(const fugue::net::CommandResult& r, bool ask);
    void ask(const fugue::net::MissingArg& m);
    void show(uint32_t id, const std::vector<std::string>& choices);
    void finishResolved();

    fugue::net::Session net_;
    fugue::net::InputModel input_;
    fugue::model::Session model_;
    fugue::model::ResyncPoller resync_;
    fugue::model::AppearanceGc gc_;
    fugue::PromptFlow prompts_;
    fugue::net::Uploads uploads_;
    uint64_t frames_ = 0, chat_ = 0;
    std::set<uint32_t> files_;  // the resources that are here
    std::deque<Event> events_;
    std::deque<Effect> effects_;
    // What a verb still needs, by the id of the question. The server counts its own questions from 0.
    std::map<uint32_t, fugue::net::MissingArg> asked_;
    uint32_t nextAsked_ = 0x80000000;
    // Picks from a list that the server was asked to name, oldest first: an argument's, or an input()'s by its id
    std::deque<std::variant<fugue::net::ListResolve, uint32_t>> resolving_;
    Spot hovered_;
    uint32_t hoveredFlags_ = 0;
};

}  // namespace play
