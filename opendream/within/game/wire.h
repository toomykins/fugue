// Byte builders for the server frames the game layer composes from world state: appearance records,
// bounds, the boot constants and the move templates. Each one is a
// pure function of its arguments, so the world-init and move code above them reads as a list of frames.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace within::game {

using Bytes = std::vector<uint8_t>;

// Wire type numbers the game layer sends.
namespace ft {
constexpr uint16_t Ack09 = 0x0009, ResourceList = 0x000e, WorldState = 0x0007, InView = 0x0008, Appearance = 0x0026,
                   Text = 0x0027, Metric = 0x0037, Bind38 = 0x0038, ClientCommands = 0x003b, Bounds = 0x003e,
                   Grid20 = 0x0020, Grid61 = 0x0061, StatBind = 0x006a, Signal71 = 0x0071, WorldInfo = 0x0072,
                   Blank8d = 0x008d, CommandText = 0x009c, SkinText = 0x00af, IconSize = 0x00c8, BlankCd = 0x00cd,
                   SkinRes = 0x00ef, IdGone = 0x006e, VerbEntry = 0x0011, InvDelta = 0x000a, SessionEnd = 0x0000,
                   HostMessage = 0x00b6, PromptGone = 0x009d;
}

// Appearance flags (the low bits of the 0x26 flags word) and the marker bytes a record starts with.
constexpr uint8_t kMarkerTurf = 0x66, kMarkerArea = 0x61, kMarkerMob = 0x74, kMarkerObj = 0x74;
constexpr uint8_t kFlagsTurf = 0x04, kFlagsArea = 0x0c, kFlagsMob = 0x06, kFlagsClient = 0x00, kFlagsObj = 0x04;
constexpr uint8_t kFlagGenderMask = 0xc0;  // bits 6-7 of the flags byte: neuter, male, female, plural
constexpr uint32_t kTileMover = 2048;      // appearance_flags TILE_MOVER
constexpr uint32_t kDropZoneBit = 0x100, kImageOverrideFlag = 0x40000;  // of the appearance flags word
constexpr uint8_t kFlagOpaque = 0x01, kFlagDense = 0x02, kFlagVisible = 0x04;
constexpr uint32_t kApprDirFixed = 1u << 17;
constexpr uint32_t kApprDirValid = 1u << 9, kApprFlagsShift = 21, kMouseOpacityShift = 12, kAnimMoveShift = 14,
                   kApprNoSteps = 1u << 10;

struct MousePtr {
    bool set = false;
    uint8_t val = 0;
    bool look = false;        // a pointer of the world's own: appid is the appearance it shows
    uint32_t appid = 0xffff;  // follows a val of kPointerLook
};
constexpr uint8_t kPointerLook = 2;

// One filter record of the 0x0800 appearance block: type, flags, id, the parameter mask and its payload.
struct ApprFilter {
    uint8_t type = 0, flags = 1;
    uint32_t id = 0, mask = 0;
    std::vector<uint8_t> params;
    bool operator==(const ApprFilter&) const = default;
};

// The trailing attribute block of a 0x26 body.
struct ApprAttrs {
    std::string screenLoc;
    std::string color;  // "#rrggbb"; empty = untinted
    uint8_t alpha = 0;
    bool alphaSet = false;  // alpha 0 is the default 255 unless set: an atom with alpha 0 is invisible
    uint8_t infraLuminosity = 0, luminosity = 0, invisibility = 0;
    uint8_t typeLum = 0;  // the compiled luminosity: while it stands, its low three bits are sent
    uint8_t lumBits() const {
        const int v = int8_t(luminosity);
        return uint8_t(v > 7 && luminosity == typeLum ? v & 7 : v < 0 ? 0 : v > 7 ? 7 : v);
    }
    bool lumLive = false;  // `luminosity` was read from the atom as it is now: its bits ride the flags byte
    int16_t pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
    int16_t iconW = 0, iconZ = 0;  // shift the icon alone, not what is drawn on it
    float glideSize = 0;           // the atom's own glide_size; 0 is DM's automatic glide and is not sent
    uint8_t animMove = 1;  // animate_movement: 0 NO_STEPS, 1 FORWARD_STEPS (the default), 2 SLIDE_STEPS, 3 SYNC_STEPS
    uint8_t blendMode = 0;
    int16_t plane = 0;
    uint32_t appearanceFlags = 0, mouseOpacityBits = 0;
    uint32_t mouseProcBits = 0;  // dmb::Appearance::mouseProcBits
    uint8_t typeDir = 0;
    MousePtr mousePointers[3];
    // The effect vars. A colour matrix replaces the scalar colour and alpha quad, never accompanies it.
    bool hasTransform = false;
    float transform[6] = {1, 0, 0, 0, 1, 0};
    bool hasColorMatrix = false;
    float colorMatrix[20] = {};
    std::vector<ApprFilter> filters;
    std::string renderSource, renderTarget;
    bool renderSet = false;  // either was given a text, an empty one included
    uint16_t visFlags = 0;
};

Bytes encodeAttrs(const ApprAttrs& a);

struct ApprArgs {
    uint32_t appid = 0;
    uint8_t marker = 0, flags = 0;
    std::string name, suffix, iconState;
    uint16_t w = 0, h = 0;
    uint32_t iconRef = 0xffff;
    uint8_t dir = 2;
    bool dirLive = false, dirSet = false, dirFixed = false;  // read from the thing itself: Datum::dirState
    bool onScreen = false;
    bool worn = false;  // an overlay or underlay
    float layer = 0;
    uint32_t iconResId = 0xffff;
    Bytes verbSection;
    uint8_t markerOverride = 0;
    ApprAttrs attrs;
    std::vector<uint32_t> overlays, underlays;
    bool textSet =
        false;  // the maptext marker slot carries `text` (an overlay child names nothing) rather than the marker
    std::string text;
    std::string maptext;  // with textSet: the maptext string and its offset
    int16_t maptextX = 0, maptextY = 0;
    uint32_t extraFlags = 0;  // bits OR-ed into the appearance flags word (an image's override)
};
Bytes atomAppearance(const ApprArgs& a);
// While set, atomAppearance also leaves a copy of its arguments here.
extern constinit thread_local ApprArgs* apprTap;
// The same for a look that is built as it always is: apprTap has what a thing wears numbered anew.
extern constinit thread_local ApprArgs* apprKeep;

Bytes verbSectionIds(const std::vector<uint16_t>& ids, bool cow);
std::vector<uint16_t> verbIdsIn(const Bytes& look);  // the verbs an appearance body names

// The 0x3e bounds record. `second` selects the post-login copy. A view is announced as it is, however small the map, with
// room around it to scroll; `whole`, the view of a world that declares none and shows its map whole, has no such room.
Bytes boundsBody(uint16_t maxx, uint16_t maxy, int viewW, int viewH, bool second, bool whole);

Bytes clientCommandsBody(uint32_t major, uint16_t build, int resourceCount, uint32_t formatFlags,
                         uint32_t movementDescriptor);
Bytes worldInfoBody(const std::string& name, uint32_t major, const std::string& hub, uint32_t nonce);
// The areas of a map window: the registry index of each cell's area, then the looks bound to indices.
using AreaBinds = std::vector<std::pair<uint32_t, uint32_t>>;
Bytes areaGridBody20(const std::vector<uint32_t>& areas, const AreaBinds& binds);
void putAreaBinds(Bytes& b, const AreaBinds& binds);
Bytes mapGridBody61(const std::vector<uint32_t>& cells, int x0, int y0, int z0);
Bytes mobBindingBody(int maxx, int maxy, uint32_t mobAppid, int selfRef, uint16_t selfNetid, int mobX, int mobY,
                     int mobZ, uint32_t turfAppid);
Bytes moveAck6A(int mobX, int mobY, int maxx);
// The 0x006a for a body that went into a container: the obj the eye is now, by its table id, key and appearance.
Bytes containerBind6A(uint32_t id, uint16_t key, uint32_t appid);
// The 0x006a for a transfer onto a body that is inside a container: the unplaced form with the container after it.
Bytes containerMobBind6A(uint32_t appid, int selfRef, uint16_t selfNetid, uint32_t id, uint16_t key, uint32_t objAppid);
// The 0x006a for the player's body put on no turf and in no container.
Bytes offMapBind6A();

// Rewrites a mob's 0x26 body for a step: a new appid and the facing in the record's dir slot.
Bytes moveCow26(const Bytes& mob26, uint8_t stepDir, uint32_t cow, bool dirSet);
bool appearanceDirOffset(const Bytes& b, size_t& off);

// The 0x07 for a step of the player's own mob, which the client draws as a glide. The appearance is given when the
// facing changed.
struct OwnStep {
    int x = 1, y = 1, eyeX = 1, eyeY = 1;  // 1-based tiles after the step
    uint8_t dir = 2;
    uint32_t ref = 0;
    uint16_t netid = 0;
    std::optional<uint32_t> appid;
    float glideSize = 0;
};
Bytes ownStepBody(const OwnStep& m);

// The 0x07 activation for a view with the given atoms. Atoms carry no bounds, step or vis_contents records.
struct ActAtom {
    uint32_t appid = 0;
    uint16_t netid = 0;
    int x = 0, y = 0, z = 0;  // 1-based tile, z 1-based
    int dir = 2;
    uint32_t id = 0;
    int16_t pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
};
struct ActEnv {
    bool scrollX = false, scrollY = false;
    int maxX = 0, maxY = 0, iconSize = 32;
    uint32_t apprFlags = 0, sight = 0;
    uint8_t seeInDark = 2, seeInvisible = 0;
    float glideSize = 0;
};
Bytes sightBody(const ActEnv& env);
Bytes visionBody(const ActEnv& env);
Bytes activationBody(const ActEnv& env, int eyeX, int eyeY, const std::vector<ActAtom>& atoms);

Bytes moveDeltaBody(const ActEnv& env, bool dx, bool dy, int mapX, int eyeX, int mapY, int eyeY, uint32_t id,
                    uint16_t netid, int x, int y, uint16_t z, int dir, uint32_t appid, bool dirChanged,
                    const int16_t* pixel = nullptr, bool records = true);

// A mob's records in an eye-carrying 0x07. `dirAppr` adds its Dir and Appearance records, `pixel` its Pixel one.
struct EyeMobRec {
    uint32_t id = 0;
    uint16_t netid = 0;
    int x = 0, y = 0, z = 1;  // DM tile
    uint8_t dir = 2;
    uint32_t appid = 0;
    int16_t px[4] = {0, 0, 0, 0};
    bool dirAppr = false, pixel = false;
};
// What the eye block names when the eye is not the player's own body on a turf: a container the body is in, or a
// client.eye atom. `type` is the DM value tag (1 turf, 2 obj, 3 mob) and `value` the atom's id in the client's table
// (a turf's flat cell index).
struct EyeSel {
    bool named = false;
    uint8_t type = 0;
    uint32_t value = 0;
    uint32_t flagLow =
        6;  // low bits of the eye's flag word: 6 for a body or a mob, 4 for an obj or turf set as client.eye
    bool turf = false;  // a turf eye carries view mode 4
};
Bytes eyeBundleBody(const ActEnv& env, bool reset, bool dx, bool dy, int mapX, int eyeX, int mapY, int eyeY, int viewX,
                    int viewY, std::vector<std::pair<uint32_t, uint16_t>> gone, std::vector<EyeMobRec> recs,
                    bool withSight = false, const EyeSel& sel = {});
// The 0x006a for a transfer onto a body with no turf.
Bytes unplacedBind6A(uint32_t appid, int selfRef, uint16_t selfNetid);

// The 0x08 in-view record list for placed movables, in chunks as the wire needs them.
struct InViewObj {
    uint32_t slot = 0;
    uint16_t ref = 0;
    int x = 0, y = 0, z = 0;
    uint32_t appid = 0;
    int16_t pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
    uint8_t dir = 2;
    bool offView = false;  // a HUD object: no tile
};
std::vector<Bytes> inView08Chunks(const std::vector<InViewObj>& recs);
// An in-view update for one already-registered atom: a new position and/or facing.
Bytes inView08Update(uint32_t slot, uint16_t ref, bool pos, int x, int y, int z, bool dirChanged, uint8_t dir,
                     bool apprChanged = false, uint32_t appid = 0, const int16_t* pixel = nullptr);

// What a tick changed in the mobs a client sees: the ones it drops, and of the others what is new.
struct MobTick {
    struct Rec {
        uint32_t id = 0;
        uint16_t netid = 0;
        bool moved = false, turned = false, dressed = false, shifted = false;
        int x = 0, y = 0, z = 1;  // DM tile
        uint8_t dir = 2;
        uint32_t appid = 0;
        int16_t px[4] = {0, 0, 0, 0};
    };
    std::vector<std::pair<uint32_t, uint16_t>> gone;
    std::vector<Rec> recs;
    bool empty() const { return gone.empty() && recs.empty(); }
};
std::vector<Bytes> mobTickBodies(MobTick tick);
// The 18-byte teardown that retracts an obj from a client's view.
Bytes inView08Delta(uint32_t id, uint16_t key);
// The 0x08 for an obj that went inside another atom: its place is nowhere.
Bytes inView08Off(uint32_t id, uint16_t key);
// The 0x08 that tears down every listed obj at once: the view is cleared (the body is on no turf).
Bytes inView08Clear(const std::vector<std::pair<uint32_t, uint16_t>>& objs);

void put16(Bytes& b, uint16_t v);
void put32(Bytes& b, uint32_t v);
bool parseHexColor(std::string_view s, uint8_t& r, uint8_t& g, uint8_t& b);

}  // namespace within::game
