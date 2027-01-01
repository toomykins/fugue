// The simpler game messages the server sends and receives, as typed values. canon() renders a struct's fields in
// declaration order.
//
// The world-carrying types (0x26 0x24 0x38 0x07 0x08 0xf0 0x76 0xd8 0x6a 0x61/0x14/0x12 0xca/0xcb and the
// boot frames) live in world_msgs.h and ride in `Msg` as WorldMsg. Without a typed form: 0x0a, 0x6c, 0x16,
// 0x39, 0xf1 and the webgfx family.
#pragma once
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include "wire.h"
#include "world_msgs.h"

namespace within::proto {

enum class Dir { ClientToServer = 0, ServerToClient = 1 };

constexpr uint8_t kMouseRefNull = 0, kMouseRefObj = 1, kMouseRefMob = 2, kMouseRefTurf = 3;
constexpr uint8_t kMouseSubClick = 0x03, kMouseSubDblClick = 0x04, kMouseSubUp = 0x05, kMouseSubDown = 0x06,
                  kMouseSubExt = 0x07, kMouseSubHover = 0x08;
constexpr uint8_t kVerbSrcMob = 0x02, kVerbSrcClient = 0x08;

struct MouseRef {
    uint8_t kind = 0;
    uint32_t ref = 0;
    uint16_t x = 0, y = 0;
    bool operator==(const MouseRef&) const = default;
};

// ---- client -> server ----
struct Move {
    uint8_t dir = 0;
};
struct VerbArg {
    uint8_t tag = 0;
    std::string str;
    float num = 0;
    uint8_t kind = 0;
    uint32_t ref = 0;
};
struct VerbInvoke {
    uint16_t verbId = 0;
    uint8_t srcKind = 0;
    uint32_t srcRef = 0;
    std::vector<VerbArg> args;
};
struct Click {
    uint8_t sub = 0;
    MouseRef over, loc;
    uint16_t tileX = 0, tileY = 0;
    std::string control, params;
    std::optional<std::string> tab;  // instead of loc: the info panel's tab, when a row there was clicked
};
struct MouseValue {
    uint8_t tag = 0;
    MouseRef atom;
    float num = 0;
    std::string str;
};
struct MouseExt {
    uint16_t event = 0;
    std::vector<MouseValue> values;
};
// The hover report (sub 0x08): the atom under the pointer, then location, control and params as tagged values.
struct MouseHover {
    MouseRef over;
    std::vector<MouseValue> values;
};
struct ResourceRequest {
    uint32_t resId = 0, nextPacket = 0;
};
struct AtomResync {
    uint16_t type = 0;
    std::vector<uint32_t> ids;
};
struct SessionAck {
    uint16_t type = 0;
    uint32_t counter = 0;
};
struct MeasureTextReply {
    uint16_t width = 0, height = 0;
    uint32_t id = 0;
};
struct WingetReply {
    std::string value;
    uint32_t reqId = 0;
};
struct AlertReply {
    uint32_t id = 0;
    std::string answer;
};
struct InputReply {
    uint8_t kind = 0;  // 0 ref, 1 num, 4 text
    std::string text;
    float num = 0;
    uint8_t refKind = 0;  // kind 0: the ref's type byte (0 with ref 0xffff0000 is null)
    uint32_t ref = 0, id = 0;
};
struct StatTabSelect {
    uint16_t index = 0;
    uint8_t token = 0;
    std::string name;
};

// ---- server -> client ----
struct Session {
    uint16_t reason = 0;
    uint32_t requiredVersion = 0;
};
struct Pong {
    uint16_t msg = 0;
    uint32_t value = 0;
};
struct ResourceEntry {
    uint32_t id = 0;
    uint8_t type = 0;
};
using ResourceList = std::vector<ResourceEntry>;
struct TextOutput {
    std::string text;
};
struct Output {
    std::string value, control;
};
struct Sound {
    uint32_t resId = 0;
    uint8_t repeat = 0, wait = 0, channel = 0;
    uint16_t volume = 0;
    bool hasMarker = false;
    uint8_t marker = 0;
    uint16_t pan = 0;
    float frequency = 0;
    uint8_t priority = 0, status = 0;
    int8_t environment = 0;
    float x = 0, y = 0, z = 0, falloff = 0;
    uint16_t channelWide = 0;
    Bytes unresolved;
    bool hasUnresolved = false;  // encode writes the block even when it is empty
};
constexpr uint8_t kSoundPanBlock = 0x01, kSound3D = 0x02, kSoundChannelOverride = 0x10;
struct VerbArgSpec {
    uint32_t typeMask = 0;
    uint8_t filter = 0, filterKind = 0;
};
struct VerbEntry {
    uint16_t id = 0;
    std::string name, desc, category;
    uint8_t head = 0, src = 0, flags = 0;
    uint32_t flagsExt = 0;
    uint8_t extByte = 0;
    std::vector<VerbArgSpec> args;
};
struct RefBind {
    uint32_t ref = 0, appid = 0;
};
struct Link {
    std::string url;
};
struct Browse {
    std::string html, params;
    bool close = false;
};
struct Winset {
    std::string control, props;
};
struct Winget {
    std::string control, prop;
    uint32_t reqId = 0;
    uint8_t flag = 0;
    bool hasFlag = false;
};
struct BrowseRsc {
    uint32_t resId = 0;
    std::string name;
};
struct BrowseRscBatch {
    std::vector<BrowseRsc> records;
};
struct SkinText {
    std::string dmf, hub;
    bool hasHub = false;
    uint16_t flags = 0;
    bool hasFlags = false;
};
struct SkinRes {
    uint32_t resId = 0;
    std::string hub;
    uint16_t flags = 0;
};
struct DMValue {
    uint8_t type = 0;
    uint32_t value = 0;
};
struct ImageOp {
    uint16_t op = 0;  // 0x33 create, 0x34 delete, 0x35 modify
    uint32_t imageId = 0, appid = 0;
    uint8_t locKind = 0;
    uint32_t cell = 0, locRef = 0;
    std::vector<DMValue> visContents;
    std::vector<uint32_t> moreIds;
};
struct Bounds {
    uint16_t maxX = 0, maxY = 0, winW = 0, winH = 0, view = 0, viewW = 0, viewH = 0;
    Bytes rest;
};
struct AtomLoc {
    uint8_t kind = 0;
    uint32_t ref = 0;
    uint16_t aux = 0;
};
struct Flick {
    AtomLoc loc;
    uint32_t appid = 0;
    bool hasAppid = false;
};
struct MeasureTextRequest {
    std::string text, style;
    uint16_t width = 0;
    uint32_t id = 0;
};
struct AlertRequest {
    uint32_t id = 0;
    std::string message, title;
    std::vector<std::string> buttons;
};
struct InputRequest {
    std::string title, def, message;
    uint32_t typeMask = 0;
    uint8_t filter = 0, filterKind = 0;
    uint32_t id = 0;
};
struct Signal71 {
    uint32_t value = 0;
};
struct VerbExpansionReply {
    std::vector<std::string> choices;
};
struct VerbExpansionRequest {
    uint8_t ordinal = 0;
    std::vector<std::string> priorArgs;
};

using Msg = std::variant<Move, VerbInvoke, Click, MouseExt, MouseHover, ResourceRequest, AtomResync, SessionAck,
                         MeasureTextReply, WingetReply, AlertReply, InputReply, StatTabSelect, Session, Pong,
                         ResourceList, TextOutput, Output, Sound, VerbEntry, RefBind, Link, Browse, Winset, Winget,
                         BrowseRscBatch, SkinText, SkinRes, ImageOp, Bounds, Flick, MeasureTextRequest, AlertRequest,
                         InputRequest, Signal71, VerbExpansionReply, VerbExpansionRequest, WorldMsg>;

// Direction-aware dispatch over the types above. False with err set for a malformed body or an
// type with no typed form.
bool decode(Dir dir, uint16_t type, const Bytes& body, Msg& out, std::string& err);
// The two verb-expansion bodies are not routed by decode(); they have their own entry points.
bool decodeVerbExpansionReply(const Bytes& b, VerbExpansionReply& out);
bool decodeVerbExpansionRequest(const Bytes& b, VerbExpansionRequest& out);

// The bytes the matching encoder produces for the value; nullopt when there is none (a ref verb argument of
// unknown kind included).
std::optional<Bytes> reencode(const Msg& m);

// ---- encoders (server -> client unless noted) ----
Bytes encodeMove(const Move&);                        // client -> server
Bytes encodeClick(const Click&);                      // client -> server
std::optional<Bytes> encodeVerb(const VerbInvoke&);   // client -> server; nullopt on an unknown ref kind
Bytes encodeMouseExt(const MouseExt&);                // client -> server
Bytes encodeMouseHover(const MouseHover&);            // client -> server
Bytes encodeResourceRequest(const ResourceRequest&);  // client -> server
Bytes encodeSession(const Session&);
Bytes encodePong(const Pong&);
Bytes encodeResourceList(const ResourceList&);
Bytes encodeText(const TextOutput&);
Bytes encodeOutput(const Output&);
Bytes encodeSound(const Sound&);
Bytes encodeVerbEntry(const VerbEntry&);
Bytes encodeRefBind(const RefBind&);
Bytes encodeAck09(uint32_t counter, const Bytes& tail);
Bytes encodeLink(const Link&);
Bytes encodeBrowse(const Browse&);
Bytes encodeWinset(const Winset&);
Bytes encodeWinget(const Winget&);
Bytes encodeBrowseRscBatch(const BrowseRscBatch&);
Bytes encodeSkinText(const SkinText&);
Bytes encodeSkinRes(const SkinRes&);
Bytes encodeImageOp(const ImageOp&);
Bytes encodeBounds(const Bounds&);
Bytes encodeFlick(const Flick&);
Bytes encodeMeasureTextRequest(const MeasureTextRequest&);
Bytes encodeMeasureTextReply(const MeasureTextReply&);
Bytes encodeWingetReply(const WingetReply&);
Bytes encodeAlertRequest(const AlertRequest&);
Bytes encodeAlertReply(const AlertReply&);
Bytes encodeInputRequest(const InputRequest&);
Bytes encodeInputReply(const InputReply&);
Bytes encodeSignal71(const Signal71&);
Bytes encodeVerbExpansionReply(const VerbExpansionReply&);
Bytes encodeVerbExpansionRequest(const VerbExpansionRequest&);

// Canonical text rendering, for comparisons and logs.
std::string canon(const Msg& m);

// Wire type numbers.
namespace type {
constexpr uint16_t Session = 0x0000, Command = 0x0002, RefBind = 0x0009, ResourceList = 0x000e, VerbEntry = 0x0011,
                   Text = 0x0027, ImageCreate = 0x0033, ImageDelete = 0x0034, ImageModify = 0x0035, Bounds = 0x003e,
                   VerbExpansion = 0x003f, InputPrompt = 0x0062, Sound = 0x006d, Signal71 = 0x0071, Link = 0x0079,
                   Browse = 0x0084, Pong = 0x0090, AlertPrompt = 0x0092, ResourceData = 0x009f, Output = 0x00a7,
                   Winset = 0x00a8, Winget = 0x00a9, SkinText = 0x00af, Flick = 0x00c7, SkinRes = 0x00ef,
                   MeasureText = 0x00fc, BrowseRsc = 0x00fe;
}

}  // namespace within::proto
