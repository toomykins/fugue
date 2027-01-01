// An OpenDream player whose screen, keyboard and mouse are a BYOND client's: joins the server when that client joins
// us, tells it what the server says, and passes on what it does.
#pragma once
#include "../server/byond_server.h"
#include "../server/turfmap.h"
#include "session.h"
#include "world.h"
#include <map>
#include <unordered_set>
#include <utility>

namespace robust {

struct Options {
    std::string engine, library;  // an engine version of engines.h with the server's OpenDreamShared.dll, or:
    std::string libraries;  // a folder with the server's Robust.Shared.dll, OpenDreamShared.dll and the two others
    std::string address;    // of askServer, which then keeps what it gets in `libraries`; empty: it is not asked
    std::string host = "127.0.0.1", store, user = "fugue";  // user: a guest's
    Account account;                                        // empty: a guest
    int port = 25566;                                       // the server's
    double loss = 0;                                        // see Connection::loss
    uint16_t listen = 0;                                    // for the BYOND client; 0 = any that is free
};

class Player {
public:
    explicit Player(const Options& o);  // throws std::runtime_error
    ~Player();
    uint16_t port() const;
    bool needsAccount() const { return needsAccount_; }  // the server let nobody in without one
    void step(int waitMs);

private:
    // player.cpp: the world and the player's hands
    void learn();
    bool askAgain();
    void handle(const bs_event& e);
    void join();
    void connect();
    void leave(std::string_view why);
    void refuse(std::string why, bool wasIn = true);
    void comeBack();
    bool waitForServer();
    bool needsAccount_ = false;
    void forget();
    void message(const std::string& name, BitReader& r);
    bool describe();
    void look(uint32_t id);
    // What a thing wears: while its new look is still on its way, the one it had.
    const Look* worn(int64_t now, uint32_t before) const {
        const Look* l = world_->find(now);
        return l || now < 0 ? l : world_->find(before);
    }
    void turfs();
    bool turf(const Spot& at, uint32_t id);
    void worldInfo();
    void verbs();
    void hud(int sees);
    void fetch();
    void request(int file);
    void resource(BitReader& r);
    Value mouseParams(std::string_view params);
    void mouse(const bs_event& e);
    void hover(const bs_event& e, const Value& what, const Value& how);
    bool run(std::string_view command);
    // Of an argument the player picks from a list: what there is, from the server or, where it has no lists, who is seen
    void choices(const bs_event& e, const Value& src, std::vector<Value> before);
    std::vector<std::pair<std::string, int64_t>> mobs();
    void replies();
    void invalid(std::string_view what);
    void runVerb(const Value& src, int id, std::vector<Value> arguments);
    Value reference(int32_t over, int x, int y, uint32_t atom);
    Value value(const bs_arg& a);
    uint32_t mask(int types) const;

    // shows.cpp: animate(), flick(), client.images and vis_contents
    struct Atom {
        int x = 0, y = 0, z = 0;
        uint32_t look = 0;
        bool held = false;  // it stands nowhere, but something shown has it in its vis_contents
        bool operator==(const Atom&) const = default;
    };
    void animate();
    void shows();
    void images(int sees);
    void atoms(int sees, bool all);
    void held(int sees);
    void tell(uint32_t key, const Atom& a);

    // windows.cpp: text, windows, pages, questions, sounds and the info panel
    bool window(const std::string& name, BitReader& r);
    void page(std::function<void()> show);
    void answer(uint32_t id, const bs_arg& a);
    int give(const bs_arg& file);
    struct Sound {
        uint16_t channel = 0, volume = 0;
        float offset = 0, length = 0;
        uint8_t repeat = 0;
        std::string file;
    };
    void sound(BitReader& r);
    void soundCame(int file, const std::string& data);
    void play(int file, Sound s);
    void stillPlaying();
    void soundQuery(int id);
    void statPanels(BitReader& r);
    void pickStat(const std::string& tab);
    void clickStat(uint32_t id, const std::string& how);
    void stat();

    void send(const char* name, const BitWriter& w, Delivery d = Delivery::ReliableOrdered) {
        if (session_) session_->send(name, w, d);
    }
    void log(const std::string& line) const;

    Options options_;
    std::unique_ptr<Universe> universe_;
    std::unique_ptr<Schema> schema_;
    std::map<std::string, int64_t> types_;  // DreamValueType
    bool takesFiles_ = false;               // it asks for what a player picked (MsgRequestUpload)
    std::map<int, uint32_t> gifts_;         // files we told it of -> their BYOND ids
    int gift_ = 0;
    bool verbLists_ = false;      // it says what an argument may be picked from
    std::set<uint32_t> tooMany_;  // questions it gave only the first names for
    bool statLooks_ = false;      // each atom in the info panel comes with its look
    bs_server* byond_ = nullptr;
    std::unique_ptr<Session> session_;
    std::unique_ptr<World> world_;

    bool joined_ = false, told_ = false, worldChanged_ = true;
    uint32_t tick_ = 0;
    double toldAt_ = 0, patience_ = 0, leftAt_ = -1, trimAt_ = 0, kickAt_ = 0;
    bool restarting_ = false, wasIn_ = false;
    double returnBy_ = 0, nextTry_ = 0;  // while the server restarts
    std::string dmf_, name_;
    int iconSize_ = 32, maxX_ = 1, maxY_ = 1, viewW_ = 15, viewH_ = 15, tickRate_ = 30;

    std::unordered_set<uint32_t> looks_;            // described
    std::unordered_set<uint32_t> stale_;            // to describe again
    std::unordered_set<uint32_t> dressing_;         // being described, against one that holds itself
    std::map<int, uint32_t> files_;                 // the server's resource id -> BYOND's
    std::map<int, std::vector<uint32_t>> waiting_;  // resource -> looks that lack it
    std::set<int> asked_;
    std::multimap<int, std::string> toSave_;  // resources asked for so that the player can keep them -> their names
    std::unordered_map<uint32_t, Atom> atoms_;
    std::unordered_set<uint32_t> holders_;  // those of them that stand somewhere and hold something
    std::unordered_set<uint32_t> held_;
    std::unordered_set<uint32_t> gone_;      // stands nowhere any more; may still be held
    std::unordered_set<int64_t> lookless_;   // whose look has not come yet
    std::unordered_set<uint32_t> newLooks_;  // of those described before, what is new or gone
    std::unordered_set<uint32_t> members_;   // all that something shown may hold
    bool heldStale_ = true;                  // what is held is to be worked out again
    int64_t heldMe_ = 0;                     // for a player with this look
    int64_t me_ = 0;
    int sees_ = 0;
    TurfMap turfs_;                                     // what each was told to look like
    int turfsOf_ = 0;                                   // the level whose turfs have been read
    std::vector<std::pair<Spot, uint32_t>> bareTurfs_;  // whose look has not come yet
    std::map<uint32_t, std::pair<uint32_t, std::string>> screen_;
    std::vector<uint32_t> screenOrder_;
    std::map<uint32_t, uint32_t> carried_;  // what is right in the player's body -> its look

    std::vector<std::pair<bs_step, double>> steps_;
    std::vector<std::pair<Animation, double>> turfSteps_;
    std::map<Spot, uint32_t> changedTurfs_;  // in this tick, and what they were; 0 = new
    std::vector<std::pair<Flick, double>> flicks_;
    struct Image {
        int32_t over = 0;
        uint32_t on = 0;
        Spot at;
        uint32_t look = 0;
        bool operator==(const Image&) const = default;
    };
    std::map<uint32_t, Image> images_;
    uint32_t body_ = 0;            // the look of the player's own body, as told
    std::set<uint32_t> visTurfs_;  // looks of turfs that hold something
    std::set<Spot> watched_;       // the turfs in the vis_contents of something shown, on any level

    struct Spotted {
        int32_t over = BS_OVER_NOTHING, x = 0, y = 0;
        uint32_t atom = 0;
        bool operator==(const Spotted&) const = default;
    };
    Spotted hovered_;                 // what the mouse is on
    std::optional<Spotted> dragged_;  // what a drag was over when we last told of it

    std::set<std::string> browsed_;                 // the windows with a page
    std::map<std::string, std::string> pageFiles_;  // name -> the hash of what the player has
    std::set<std::string> pageFilesAsked_;
    std::vector<std::function<void()>> pages_;  // what is to be shown once those files are here
    std::set<uint32_t> colors_;                 // questions whose answer is a color

    std::vector<std::pair<int, Sound>> soundsToCome_;
    std::vector<std::pair<Sound, double>> playing_;  // for the server's sound queries
    std::map<int, float> soundLengths_;              // seconds

    struct Row {
        std::string name, value, atom;
    };
    std::vector<std::pair<std::string, std::vector<Row>>> stat_;
    std::optional<std::string> statTab_;  // nothing until there is one to look at, "" for a tab of verbs
    bool statChanged_ = false;
    std::map<std::string, uint32_t> statRefs_;
    uint32_t lastStatRef_ = 0;
};

double seconds();  // of a clock that only goes forward

}  // namespace robust
