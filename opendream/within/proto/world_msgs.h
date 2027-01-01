// The server -> client messages that carry the world itself: appearances, in-view objects, the
// per-tick world state, animate, the HUD, cell refresh, the stat panel, the map grids, and the small
// boot frames. Plain structs; the encoders live here and not in game state.
//
// Fields marked "wire-only" carry bytes with no known meaning, or a detail of the layout; they are kept so that a
// body round-trips, and canon() leaves them out.
#pragma once
#include <array>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include "wire.h"

namespace within::proto {

// ---- 0x26 appearance ----
struct AppearanceSlot {
    uint8_t tag = 0;
    uint32_t id = 0;
    bool has = false;
};
struct AppearanceVar {
    uint32_t bit = 0;
    Bytes data;
};
struct AppearanceFilter {
    uint8_t type = 0, flags = 0;
    uint32_t id = 0, paramMask = 0;
    Bytes params;
    std::string str;
};
struct AppearanceIDWidths {
    int verb = 2, id = 4;
};
struct Appearance {
    uint32_t appid = 0;
    std::string name, suffix;
    uint32_t iconResId = 0;
    std::string iconState, text, maptext;
    uint16_t maptextW = 0, maptextH = 0;
    int16_t maptextX = 0, maptextY = 0;
    uint8_t dir = 0;
    uint32_t appearanceFlags = 0;
    std::array<AppearanceSlot, 3> slots{};
    uint32_t iconRef32 = 0;
    std::vector<uint16_t> verbs;
    std::vector<uint32_t> overlays, underlays;
    float layer = 0;
    std::string screenLoc;
    uint32_t varsMask = 0;
    std::vector<AppearanceVar> vars;
    std::vector<AppearanceFilter> filters;
    std::string renderSource, renderTarget;
    AppearanceIDWidths widths;
    bool hasColor = false;
    uint8_t colorR = 0, colorG = 0, colorB = 0, colorA = 0;
    int16_t plane = 0;
    bool hasPlane = false;
    int16_t pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
    bool hasPixelOffsets = false;
    float glideSize = 0;
    bool hasGlideSize = false;
    std::array<float, 6> transform{};
    bool hasTransform = false;
    uint8_t flags = 0;
    uint16_t iconRef = 0;
    uint16_t overlayCount = 0, underlayCount = 0;
};

// ---- 0x24 / 0x38 ----
struct RefBind24 {
    uint32_t ref = 0, appid = 0;
};
struct ClientAppearanceBind {
    uint32_t appid = 0;
    std::array<uint16_t, 4> fields{};
    int nFields = 0;
};

// ---- 0x08 in-view, 0x07 world state ----
struct InViewRec {
    uint32_t id = 0;
    uint16_t key = 0;
};
struct InViewPos {
    InViewRec rec;
    uint16_t x = 0, y = 0, z = 0;
};
struct InViewBind {
    InViewRec rec;
    uint32_t other = 0;
};
struct InViewDir {
    InViewRec rec;
    uint8_t dir = 0;
};
struct InViewAppearance {
    InViewRec rec;
    uint32_t appearance = 0;
};
struct InViewPixel {
    InViewRec rec;
    int16_t pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
};
struct InViewBounds {
    InViewRec rec;
    int16_t boundX = 0, boundY = 0, boundW = 0, boundH = 0;
};
struct InViewStep {
    InViewRec rec;
    int16_t stepX = 0, stepY = 0;
    uint32_t extra = 0;
};
struct InViewDMValue {
    uint8_t type = 0;
    uint32_t value = 0;
};
struct InViewVisContents {
    InViewRec rec;
    std::vector<InViewDMValue> items;
};
struct ParticleGen {
    uint16_t key = 0;
    uint8_t type = 0;
    Bytes payload;
};
struct InViewParticles {
    InViewRec rec;
    uint32_t particleId = 0;
    Bytes fixed;
    std::vector<ParticleGen> gens;
    bool unterminated = false;  // wire-only: the body ended inside the generator list, with no key-0 terminator
};
struct InView08 {
    uint8_t flags = 0;
    uint16_t extra1 = 0, extra2 = 0;
    bool hasExtra1 = false, hasExtra2 = false;
    std::vector<InViewRec> neu;
    std::vector<InViewPos> pos;
    std::vector<InViewBind> bind;
    std::vector<InViewDir> dir;
    std::vector<InViewAppearance> appearance;
    std::vector<InViewPixel> pixel;
    std::vector<InViewBounds> bounds;
    std::vector<InViewStep> step;
    std::vector<InViewVisContents> visContents;
    std::vector<InViewParticles> particles;
    uint8_t tail = 0;
    bool hasTail = false;
    // wire-only: how many of the ten arrays the body carried (5..10). A body may stop after any array
    // from A6 on. 0 = derive on encode.
    uint8_t present = 0;
};
struct WorldStateEye {
    uint8_t kind = 0, eyeType = 0;
    uint32_t eyeValue = 0;
    uint8_t viewMode = 0;
    uint32_t flags32 = 0, flags32b = 0;
    float glideSize = 0, stepSize = 0;
    uint16_t viewX = 0, viewY = 0;
};
struct WorldStateVision {
    uint8_t sub = 0, seeInDark = 0, seeInvisible = 0;
    uint32_t sightWide = 0;
    std::array<uint16_t, 4> rect0x08{};
    std::array<uint16_t, 2> viewOrigin{};
    std::array<uint16_t, 4> screenOffset{}, mapBounds{};
};
struct WorldState07 {
    uint8_t flags = 0;
    bool hasX = false;
    uint16_t mapX = 0, eyeX = 0;
    bool hasY = false;
    uint16_t mapY = 0, eyeY = 0;
    std::optional<WorldStateEye> eye;
    uint8_t sight = 0;
    bool hasSight = false;
    Bytes dmValue;
    std::optional<WorldStateVision> vision;
    InView08 objects;
    std::array<uint8_t, 2> skip08{}, skip10{};  // wire-only: the two bytes the client skips for flags&0x08 / &0x10
};

// ---- 0xf0 animate ----
struct AnimateStep {
    uint32_t from = 0, to = 0;
    float time = 0;
    int32_t loop = 0;
    uint8_t easing = 0;
    uint32_t flags = 0;
    uint16_t tag = 0;
    bool hasDelay = false;
    float delay = 0;
    bool hasBase = false;
    float timeBase = 0;
    std::string str;
    bool hasExt = false;
    float ext = 0;
};
struct Animate {
    uint8_t kind = 0;
    uint32_t ref = 0;
    uint16_t ver = 0;
    float delay = 0;
    uint8_t chain = 0;
    std::vector<AnimateStep> steps;
};

// ---- 0x76 HUD, 0xd8 cell refresh ----
constexpr uint8_t kHudRemove = 0x01, kHudAdd = 0x02, kHudAdd3 = 0x03;
struct HudSlot {
    uint8_t op = 0, kind = 0;
    uint32_t index = 0;
    uint16_t ver = 0;
    uint32_t appid = 0;
    uint16_t flags = 0;
};
struct HudList {
    std::vector<HudSlot> slots;
};
struct CellRefreshRef {
    uint8_t type = 0;
    uint32_t value = 0;
};
struct CellRefreshRec {
    uint8_t tag = 0;
    uint16_t x = 0, y = 0, z = 0;
    uint32_t ref = 0, appid = 0;
    std::vector<CellRefreshRef> contents;
};
struct CellRefresh {
    std::vector<CellRefreshRec> records;
};

// ---- 0x6a stat panel ----
struct StatValue {
    uint8_t kind = 0;
    std::string text;
    double num = 0;
    uint32_t appid = 0;
    bool hasAppid = false;
    uint32_t head = 0;
    Bytes raw;  // wire-only: the value's bytes verbatim
};
struct StatRow {
    std::string name;
    StatValue value;
    uint16_t ordinal = 0;
};
struct StatPanel {
    uint8_t flags = 0, token = 0;
    bool hasTabs = false;
    std::vector<std::string> tabs;
    bool hasSelected = false;
    uint16_t selected = 0;
    std::vector<StatRow> rows;
    std::vector<uint16_t> clears;
    Bytes value1, value8;  // wire-only: the DMValues of flags&0x01 and flags&0x08
};

// ---- 0x12 / 0x14 / 0x61 appearance window, 0x20 turf grid ----
// An RLE token is a literal id, or (lit == false) a run whose count byte is `run`.
struct GridToken {
    bool lit = true;
    uint32_t id = 0;
    uint8_t run = 0;
};
struct MapGrid {             // the cells, plus the tokens they came from
    uint16_t type = 0x0061;  // 0x0061, 0x0014 or 0x0012: same bytes, different footprint rule
    uint16_t x0 = 0, y0 = 0, z = 0;
    std::vector<uint32_t> cells;  // the tokens, expanded
    std::vector<GridToken> tokens;
};
struct TurfBind {
    uint32_t index = 0, appid = 0;
};
struct TurfGrid {  // 0x20: needs the cell count the preceding refresh armed
    std::vector<GridToken> tokens;
    std::vector<TurfBind> binds;
};

// ---- 0xca / 0xcb ----
struct RegionVis {
    uint16_t type = 0x00ca;
    uint8_t flag = 0;
    uint16_t x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0;
    std::vector<uint32_t> appids;
    std::vector<GridToken> tokens;  // wire-only: the cell stream as spelled (literal / blank-run tokens)
};

// ---- boot frames ----
struct ClientCommands {  // 0x3b
    uint8_t click = 0, dblClick = 0, flag2 = 0, hasResources = 0;
    uint8_t b4 = 0, b5 = 0, b6 = 0, b7 = 0;
    uint32_t resourceCount = 0, formatFlags = 0;
    bool hasMovement = false;  // formatFlags bit 31
    uint32_t movement = 0;
    uint16_t major = 0, compat = 0;
    uint8_t pad[3] = {0, 0, 0};
    std::string label;
    uint8_t marker = 0;
    uint16_t build = 0, zero1 = 0, major2 = 0, zero2 = 0;
};
struct WorldInfo {  // 0x72
    std::string name;
    std::string status;  // "SR"
    Bytes zeros;         // 10 bytes
    uint32_t nonce = 0;
    uint8_t marker = 0;
    std::string hub;
    uint8_t pad = 0;
    std::string skin;
    uint32_t version = 0, countA = 0, countB = 0;
    std::string md5;
    uint32_t version2 = 0;
};
struct Metric37 {
    uint32_t a = 0, b = 0;
};
struct IconSize {
    uint16_t w = 0, h = 0, pad = 0;
};
struct CommandText {
    std::string text;
};
struct IdGone {
    uint16_t type = 0x006e;
    uint32_t id = 0;
};  // 0x6e mob gone, 0x6f obj gone
struct EmptyMapViewport {
    Bytes raw;
};  // 0x21: fixed 21 bytes, no boundaries settled
struct Bodyless {
    uint16_t type = 0;
};  // 0x18, 0x8d, 0xcd

using WorldMsg = std::variant<Appearance, RefBind24, ClientAppearanceBind, InView08, WorldState07, Animate, HudList,
                              CellRefresh, StatPanel, MapGrid, RegionVis, ClientCommands, WorldInfo, Metric37, IconSize,
                              CommandText, IdGone, EmptyMapViewport, Bodyless>;

// Server -> client decode for the types above except 0x20 (see decodeTurfGrid). False with err set for
// an unrecognised type or a malformed body.
bool decodeWorld(uint16_t type, const Bytes& body, WorldMsg& out, std::string& err);
Bytes encodeWorld(const WorldMsg& m);
std::string canonWorld(const WorldMsg& m);
// True for the types decodeWorld handles.
bool isWorldType(uint16_t type);

// 0x20 needs the number of cells the preceding 0x12/0x14/0x61 armed.
bool decodeTurfGrid(const Bytes& body, size_t ncells, TurfGrid& out, std::string& err);
Bytes encodeTurfGrid(const TurfGrid& g);

// Per-frame window state the map family is decoded against. Feed it 0x3e, then every 0x12/0x14/0x61/0x20
// in arrival order; cellsExpected() is what the next 0x20 must carry.
struct MapView {
    uint16_t maxX = 0, maxY = 0, w = 0, h = 0, originX = 0, originY = 0, z = 0;
    size_t pending = 0;
    bool dirty = false;
    bool setBounds(const Bytes& body0x3e);
    void observe(const MapGrid& g);
    size_t footprint(uint16_t originX, uint16_t originY, bool full) const;
};

Bytes gridPreambleBody20(size_t cells, const Bytes& trailer);
// Own-mob / hand-built bodies used by the boot burst.
Bytes encodePendingInputExpansionRequest();  // c2s 0x64: nine zero bytes

}  // namespace within::proto
