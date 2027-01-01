#include "wire.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "proto/world_msgs.h"
#include "vm/hash.h"

namespace within::game {

namespace {

uint32_t f32bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

int clampNonNeg(int v) { return v < 0 ? 0 : v; }

void putStr(Bytes& b, const std::string& s) {
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

const uint8_t kMouseDefaults[3] = {0, 0, 1};

constexpr uint32_t kFormatFlagClick = 0x0004, kFormatFlagDblClick = 0x0008, kFormatFlagNoResources = 0x0040,
                   kMovementDescriptorFlag = 0x80000000u;

void setLe32(Bytes& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) b[at + size_t(i)] = uint8_t(v >> (8 * i));
}
void setLe16(Bytes& b, size_t at, uint16_t v) {
    b[at] = uint8_t(v);
    b[at + 1] = uint8_t(v >> 8);
}

}  // namespace

void put16(Bytes& b, uint16_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
void put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i)));
}

bool parseHexColor(std::string_view s, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    auto hexb = [](char c, uint8_t& o) {
        if (c >= '0' && c <= '9') {
            o = uint8_t(c - '0');
            return true;
        }
        if (c >= 'a' && c <= 'f') {
            o = uint8_t(c - 'a' + 10);
            return true;
        }
        if (c >= 'A' && c <= 'F') {
            o = uint8_t(c - 'A' + 10);
            return true;
        }
        return false;
    };
    uint8_t h[6];
    if (s.size() == 6) {
        for (int i = 0; i < 6; i++)
            if (!hexb(s[size_t(i)], h[i])) return false;
        r = uint8_t(h[0] << 4 | h[1]), g = uint8_t(h[2] << 4 | h[3]), b = uint8_t(h[4] << 4 | h[5]);
        return true;
    }
    if (s.size() == 3) {
        for (int i = 0; i < 3; i++)
            if (!hexb(s[size_t(i)], h[i])) return false;
        r = uint8_t(h[0] << 4 | h[0]), g = uint8_t(h[1] << 4 | h[1]), b = uint8_t(h[2] << 4 | h[2]);
        return true;
    }
    return false;
}

Bytes encodeAttrs(const ApprAttrs& a) {
    Bytes b(a.screenLoc.begin(), a.screenLoc.end());
    b.push_back(0);
    uint8_t mask = 0;
    uint32_t ext = 0;
    if (a.infraLuminosity) mask |= 0x01;
    if (a.luminosity) mask |= 0x02;
    if (a.invisibility) mask |= 0x04;
    if (a.pixelX || a.pixelY || a.pixelW || a.pixelZ) mask |= 0x08;
    if (a.glideSize != 0.0f && std::isfinite(a.glideSize)) mask |= 0x10;
    uint8_t cr = 0, cg = 0, cb = 0;
    bool hasColor = parseHexColor(a.color, cr, cg, cb);
    if (a.hasTransform) mask |= 0x20;
    if (cr == 0xff && cg == 0xff && cb == 0xff) hasColor = false;  // white tints nothing
    if (a.hasColorMatrix)
        hasColor = false;
    else if (hasColor || (a.alpha != 0 && a.alpha != 0xff) || (a.alphaSet && a.alpha != 0xff))
        mask |= 0x40;
    if (a.blendMode) ext |= 0x01;
    if (a.plane) ext |= 0x02;
    if (a.hasColorMatrix) ext |= 0x04;
    if (!a.filters.empty()) ext |= 0x08;
    if (a.renderSet || !a.renderSource.empty() || !a.renderTarget.empty()) ext |= 0x10;
    if (a.visFlags) ext |= 0x20;
    if (a.appearanceFlags & kTileMover) ext |= 0x40;
    if (a.iconW || a.iconZ) ext |= 0x80;
    if (ext) mask |= 0x80;
    b.push_back(mask);
    if (mask & 0x80) {
        b.push_back(uint8_t(ext));
        b.push_back(uint8_t(ext >> 8));
        b.push_back(uint8_t(ext >> 16));
    }
    if (mask & 0x01) b.push_back(a.infraLuminosity);
    if (mask & 0x02) b.push_back(a.luminosity);
    if (mask & 0x04) b.push_back(a.invisibility);
    if (mask & 0x08) {
        put16(b, uint16_t(a.pixelX));
        put16(b, uint16_t(a.pixelY));
        put16(b, uint16_t(a.pixelW));
        put16(b, uint16_t(a.pixelZ));
    }
    if (mask & 0x10) put32(b, f32bits(a.glideSize));
    if (mask & 0x20)
        for (float v : a.transform) put32(b, f32bits(v));
    if (mask & 0x40) {
        uint8_t alpha = a.alpha;
        if (alpha == 0 && !a.alphaSet) alpha = 0xff;
        if (!hasColor) cr = cg = cb = 0xff;
        b.push_back(cr), b.push_back(cg), b.push_back(cb), b.push_back(alpha);
    }
    if (ext & 0x01) b.push_back(a.blendMode);
    if (ext & 0x02) put16(b, uint16_t(a.plane));
    if (ext & 0x04)
        for (float v : a.colorMatrix) put32(b, f32bits(v));
    if (ext & 0x08) {
        b.push_back(uint8_t(a.filters.size()));
        for (const ApprFilter& f : a.filters) {
            b.push_back(f.type), b.push_back(f.flags);
            put32(b, f.id);
            if (f.mask < 0x80)
                b.push_back(uint8_t(f.mask));
            else
                put32(b, f.mask | 0x80);
            b.insert(b.end(), f.params.begin(), f.params.end());
        }
    }
    if (ext & 0x10) {
        b.insert(b.end(), a.renderSource.begin(), a.renderSource.end());
        b.push_back(0);
        b.insert(b.end(), a.renderTarget.begin(), a.renderTarget.end());
        b.push_back(0);
    }
    if (ext & 0x20) put16(b, a.visFlags);
    if (ext & 0x40) put32(b, 1);  // TILE_MOVER does not fit the 11 bits of the flags word
    if (ext & 0x80) put16(b, uint16_t(a.iconW)), put16(b, uint16_t(a.iconZ));
    return b;
}

constinit thread_local ApprArgs* apprTap = nullptr;
constinit thread_local ApprArgs* apprKeep = nullptr;

Bytes atomAppearance(const ApprArgs& a) {
    if (apprTap) *apprTap = a;
    if (apprKeep) *apprKeep = a;
    Bytes b;
    put32(b, a.appid);
    putStr(b, a.name);
    putStr(b, a.suffix);
    put32(b, a.iconResId);
    putStr(b, a.iconState);
    uint8_t marker = a.marker;
    if (a.markerOverride)
        marker = a.markerOverride;
    else if (!a.name.empty())
        marker = uint8_t(a.name[0]);
    if (a.textSet) {
        putStr(b, a.text);
        putStr(b, a.maptext);
    } else {
        b.push_back(marker), b.push_back(0), b.push_back(0);
    }
    put16(b, a.w);
    put16(b, a.h);
    put16(b, uint16_t(a.maptextX));
    put16(b, uint16_t(a.maptextY));
    uint8_t flags = a.flags;
    if (int8_t(a.attrs.invisibility) > 0) flags &= uint8_t(~kFlagVisible);
    // The flags byte's bits 3-5 are the atom's luminosity, 0 to 7, as it is now.
    if (a.attrs.lumLive) flags = uint8_t((flags & ~0x38) | a.attrs.lumBits() << 3);
    uint8_t typeDir = a.attrs.typeDir ? a.attrs.typeDir : 0x02, dir = a.dir;
    uint32_t dirValid = (a.dirLive ? dir && (a.dirSet || a.dirFixed) : dir != typeDir || !a.attrs.screenLoc.empty())
                            ? kApprDirValid
                            : 0;
    if (a.dirFixed)
        dirValid |= kApprDirFixed;  // with dir = 0: fixed, but none given
    else if (a.worn && dirValid)
        dir = 0, dirValid = 0;  // faces as its wearer does
    else if (a.onScreen)
        dirValid = kApprDirValid;
    uint32_t afw = uint32_t(flags) | dirValid | (a.attrs.appearanceFlags << kApprFlagsShift) |
                   (a.attrs.mouseOpacityBits << kMouseOpacityShift) | a.attrs.mouseProcBits | a.extraFlags |
                   ((uint32_t(a.attrs.animMove - 1u) & 3u) << kAnimMoveShift) |
                   (a.attrs.animMove == 0 ? kApprNoSteps : 0);
    b.push_back(dir);
    put32(b, afw);
    for (int i = 0; i < 3; i++) {
        const MousePtr& p = a.attrs.mousePointers[i];
        b.push_back(p.set && p.val < 8 ? p.val : kMouseDefaults[i]);
        if (b.back() == kPointerLook) put32(b, p.appid);
    }
    uint32_t iconRef = a.iconRef > 0xffff ? 0xffff : a.iconRef;
    put16(b, uint16_t(iconRef));
    if (!a.verbSection.empty()) {
        b.push_back(0), b.push_back(0);
        b.insert(b.end(), a.verbSection.begin(), a.verbSection.end());
    } else {
        b.push_back(0), b.push_back(0), b.push_back(0), b.push_back(0);
    }
    put16(b, uint16_t(a.overlays.size()));
    for (uint32_t id : a.overlays) put32(b, id);
    put16(b, uint16_t(a.underlays.size()));
    for (uint32_t id : a.underlays) put32(b, id);
    float layer = std::isnan(a.layer) ? 0.0f : a.layer < 0 ? -1.0f : a.layer;
    put32(b, f32bits(layer));
    Bytes at = encodeAttrs(a.attrs);
    b.insert(b.end(), at.begin(), at.end());
    return b;
}

// The verb section of what atomAppearance built, by walking the fields ahead of it.
std::vector<uint16_t> verbIdsIn(const Bytes& b) {
    size_t at = 4;
    auto text = [&] {
        while (at < b.size() && b[at]) at++;
        at++;
    };
    text(), text();          // name, suffix
    at += 4;                 // icon
    text(), text(), text();  // icon_state, text, maptext
    at += 8 + 1 + 4;         // the maptext box, dir, flags
    for (int i = 0; i < 3 && at < b.size(); i++) at += b[at] == kPointerLook ? 5 : 1;
    at += 2 + 2;
    std::vector<uint16_t> ids;
    if (at + 2 > b.size()) return ids;
    const size_t n = size_t(b[at] | b[at + 1] << 8);
    at += 2;
    if (at + 2 * n > b.size()) return ids;
    for (size_t i = 0; i < n; i++, at += 2) ids.push_back(uint16_t(b[at] | b[at + 1] << 8));
    return ids;
}

Bytes verbSectionIds(const std::vector<uint16_t>& ids, bool cow) {
    Bytes s;
    if (ids.empty()) return s;
    if (cow) put16(s, uint16_t(ids.size()));
    for (uint16_t id : ids) put16(s, id);
    return s;
}

Bytes boundsBody(uint16_t maxx, uint16_t maxy, int viewW, int viewH, bool second, bool whole) {
    const int base = second ? 2 : 0, margin = whole ? 0 : 10;
    auto outer = [&](int span) { return span + base + margin + (span % 2 == 0 ? 1 : 0); };
    const int edge = second ? 2 : 1;
    const int fields[12] = {maxx, maxy, outer(viewW), outer(viewH), viewW + base + 2, viewH + base + 2, viewW, viewH,
                            edge, edge, edge,         edge};
    Bytes b(24, 0);
    for (int i = 0; i < 12; i++) setLe16(b, size_t(2 * i), uint16_t(fields[i]));
    return b;
}

Bytes clientCommandsBody(uint32_t major, uint16_t build, int resourceCount, uint32_t formatFlags,
                         uint32_t movementDescriptor) {
    proto::ClientCommands c;
    c.click = (formatFlags & kFormatFlagClick) ? 1 : 0;
    c.dblClick = (formatFlags & kFormatFlagDblClick) ? 1 : 0;
    c.flag2 = 1;
    c.hasResources = (formatFlags & kFormatFlagNoResources) ? 0 : 1;
    c.b5 = 1;
    c.resourceCount = uint32_t(std::max(resourceCount, 0));
    c.formatFlags = formatFlags;
    c.hasMovement = (formatFlags & kMovementDescriptorFlag) != 0;
    c.movement = movementDescriptor;
    c.major = c.major2 = uint16_t(major);
    c.compat = 490;
    c.label = "Commands";
    c.marker = 0xff;
    c.build = build;
    return proto::encodeWorld(c);
}

Bytes worldInfoBody(const std::string& name, uint32_t major, const std::string& hub, uint32_t nonce) {
    proto::WorldInfo w;
    w.name = name.substr(0, name.find('\0'));
    w.status = "SR";
    w.zeros.assign(10, 0);
    w.nonce = nonce;
    w.marker = 1;
    w.hub = hub;
    w.skin = "default";
    w.version = w.version2 = major;
    w.countA = w.countB = 2;
    w.md5 = vm::md5Hex("");
    return proto::encodeWorld(w);
}

static Bytes rleCellStream(const std::vector<uint32_t>& cells) {
    Bytes out;
    size_t i = 0;
    while (i < cells.size()) {
        uint32_t v = cells[i];
        size_t j = i;
        while (j < cells.size() && cells[j] == v) j++;
        for (size_t rem = j - i; rem > 0;) {
            size_t c = std::min<size_t>(rem, 256);
            put32(out, v);
            if (c >= 3) {
                out.push_back(0xff), out.push_back(0xff), out.push_back(0xff), out.push_back(0xff);
                out.push_back(uint8_t(c - 2));
            } else if (c == 2 && j == cells.size() && rem == c) {
                out.push_back(0xff), out.push_back(0xff), out.push_back(0xff), out.push_back(0xff);
                out.push_back(0x00);
            } else if (c == 2) {
                put32(out, v);
            }
            rem -= c;
        }
        i = j;
    }
    return out;
}

void putAreaBinds(Bytes& b, const AreaBinds& binds) {
    put16(b, uint16_t(binds.size()));
    for (const auto& [index, appid] : binds) put32(b, index), put32(b, appid);
}

Bytes areaGridBody20(const std::vector<uint32_t>& areas, const AreaBinds& binds) {
    Bytes b = rleCellStream(areas);
    putAreaBinds(b, binds);
    return b;
}

Bytes mapGridBody61(const std::vector<uint32_t>& cells, int x0, int y0, int z0) {
    Bytes b;
    put16(b, uint16_t(x0));
    put16(b, uint16_t(y0));
    put16(b, uint16_t(z0));
    Bytes r = rleCellStream(cells);
    b.insert(b.end(), r.begin(), r.end());
    return b;
}

Bytes mobBindingBody(int maxx, int maxy, uint32_t mobAppid, int selfRef, uint16_t selfNetid, int mobX, int mobY,
                     int mobZ, uint32_t turfAppid) {
    Bytes b(26, 0);
    b[0] = 0x09, b[1] = turfAppid == 0 ? 0x01 : 0x00, b[2] = 0x03;
    setLe32(b, 3, uint32_t(clampNonNeg(selfRef)));
    setLe16(b, 7, selfNetid);
    setLe32(b, 9, mobAppid);
    b[13] = 0x01;
    mobX = std::max(mobX, 1), mobY = std::max(mobY, 1), mobZ = std::max(mobZ, 1);
    setLe32(b, 14, uint32_t(clampNonNeg((mobZ - 1) * maxx * maxy + (mobY - 1) * maxx + (mobX - 1))));
    setLe32(b, 18, turfAppid);
    return b;
}

Bytes unplacedBind6A(uint32_t appid, int selfRef, uint16_t selfNetid) {
    Bytes b(18, 0);
    b[0] = 0x09, b[1] = 0x01, b[2] = 0x03;
    setLe32(b, 3, uint32_t(clampNonNeg(selfRef)));
    setLe16(b, 7, selfNetid);
    setLe32(b, 9, appid);
    return b;
}

Bytes moveAck6A(int mobX, int mobY, int maxx) {
    Bytes b(15, 0);
    b[0] = 0x08, b[1] = 0x01, b[2] = 0x01;
    if (maxx > 0) setLe32(b, 3, uint32_t(clampNonNeg((mobX - 1) + (mobY - 1) * maxx)));
    return b;
}

Bytes containerMobBind6A(uint32_t appid, int selfRef, uint16_t selfNetid, uint32_t id, uint16_t key,
                         uint32_t objAppid) {
    Bytes b = unplacedBind6A(appid, selfRef, selfNetid);
    b.resize(28, 0);
    b[13] = 0x02;
    setLe32(b, 14, id);
    setLe16(b, 18, key);
    setLe32(b, 20, objAppid);
    return b;
}

Bytes containerBind6A(uint32_t id, uint16_t key, uint32_t appid) {
    Bytes b(17, 0);
    b[0] = 0x08, b[1] = 0x01, b[2] = 0x02;
    setLe32(b, 3, id);
    setLe16(b, 7, key);
    setLe32(b, 9, appid);
    return b;
}

Bytes offMapBind6A() {
    Bytes b(7, 0);
    b[0] = 0x08, b[1] = 0x01;
    return b;
}

Bytes inView08Off(uint32_t id, uint16_t key) {
    Bytes b;
    b.push_back(0x01);
    b.push_back(0);  // A1
    b.push_back(1);  // A2: the place 0xffff,0xffff,0xffff
    put32(b, id);
    put16(b, key);
    for (int i = 0; i < 3; i++) put16(b, 0xffff);
    b.push_back(1);  // A3: bound to nothing
    put32(b, id);
    put16(b, key);
    put32(b, 0xffff);
    b.insert(b.end(), 8, 0);  // A4..A10 and the trailing u8
    return b;
}

Bytes inView08Clear(const std::vector<std::pair<uint32_t, uint16_t>>& objs) {
    Bytes b;
    b.push_back(0x00);
    b.push_back(uint8_t(objs.size()));
    for (const auto& o : objs) {
        put32(b, o.first);
        put16(b, o.second);
    }
    b.insert(b.end(), 10, 0);
    return b;
}

bool appearanceDirOffset(const Bytes& b, size_t& off) {
    if (b.size() < 4) return false;
    auto z0 = std::find(b.begin() + 4, b.end(), uint8_t(0));
    if (z0 == b.end()) return false;
    size_t iconStart = size_t(z0 - b.begin()) + 1 + 1 + 4;
    if (iconStart > b.size()) return false;
    auto z1 = std::find(b.begin() + long(iconStart), b.end(), uint8_t(0));
    if (z1 == b.end()) return false;
    off = size_t(z1 - b.begin()) + 12;
    return true;
}

Bytes moveCow26(const Bytes& mob26, uint8_t stepDir, uint32_t cow, bool dirSet) {
    Bytes b = mob26;
    size_t d;
    if (!appearanceDirOffset(b, d) || d + 2 >= b.size()) return b;
    setLe32(b, 0, cow);
    b[d] = stepDir;
    b[d + 2] = uint8_t((b[d + 2] & ~2) | (dirSet ? 2 : 0));
    return b;
}

Bytes ownStepBody(const OwnStep& m) {
    const bool vertical = m.dir & 0x03;
    auto tile = [](int v) { return uint16_t(clampNonNeg(v - 1)); };
    proto::WorldState07 w;
    w.flags = vertical ? 0x05 : 0x03;
    (vertical ? w.hasY : w.hasX) = true;
    w.mapX = tile(m.x), w.eyeX = tile(m.eyeX);
    w.mapY = tile(m.y), w.eyeY = tile(m.eyeY);
    proto::WorldStateEye eye;
    eye.kind = 1;
    eye.viewMode = 0x30;
    // A repeated step up or down carries no facing.
    eye.flags32 = 0x006 | (m.appid || !vertical ? kApprDirValid : 0);
    eye.glideSize = m.glideSize;
    eye.stepSize = 32;
    eye.viewX = tile(m.x), eye.viewY = tile(m.y);
    w.eye = eye;
    const proto::InViewRec self{m.ref, m.netid};
    w.objects.pos = {{self, tile(m.x), tile(m.y), 0}};
    w.objects.bind = {{self, 0xffff}};
    if (m.appid) {
        w.objects.dir = {{self, m.dir}};
        w.objects.appearance = {{self, *m.appid}};
    }
    w.objects.hasTail = true;
    return proto::encodeWorld(w);
}

static void putRecHead(Bytes& b, uint32_t id, uint16_t key) {
    put32(b, id);
    put16(b, key);
}
static void putTile(Bytes& b, int tile1) { put16(b, uint16_t(clampNonNeg(tile1 - 1))); }

static void appendEmptyExtras(Bytes& b) {
    b.push_back(0);  // A7 bounds
    b.push_back(0);  // A8 step
    b.push_back(0);  // A9 vis_contents
    b.push_back(0);
    b.push_back(0);  // the trailing u8
}

// Sight is the u8 at flags 0x20, or Sub 0x04 of the vision block when it is wider than a byte.
Bytes sightBody(const ActEnv& env) {
    Bytes b;
    if (env.sight > 0xff) {
        b = {0x81, 0x04};
        put32(b, env.sight);
    } else {
        b = {0x21, uint8_t(env.sight)};
    }
    b.insert(b.end(), 11, 0);  // the ten object arrays, empty, and the trailing byte
    return b;
}

Bytes visionBody(const ActEnv& env) {
    Bytes b = {0x81, 0x03, env.seeInDark, env.seeInvisible};
    b.insert(b.end(), 11, 0);
    return b;
}

Bytes activationBody(const ActEnv& env, int eyeX, int eyeY, const std::vector<ActAtom>& atomsIn) {
    std::vector<ActAtom> atoms = atomsIn;
    if (atoms.empty()) return {};
    if (atoms.size() > 255) atoms.resize(255);
    size_t n = atoms.size();
    const ActAtom& self = atoms[n - 1];
    bool wideSight = env.sight > 0xff;
    uint8_t flags = 0xe7;
    if (wideSight) flags &= uint8_t(~0x20);
    Bytes pro;
    pro.push_back(flags);
    putTile(pro, self.x);
    putTile(pro, eyeX);
    putTile(pro, self.y);
    putTile(pro, eyeY);
    pro.push_back(0x01);
    uint8_t mode = 0;
    mode |= env.scrollX ? 0x01 : 0x10;
    mode |= env.scrollY ? 0x02 : 0x20;
    pro.push_back(mode);
    put32(pro, env.apprFlags << kApprFlagsShift | 0x006);
    put32(pro, env.apprFlags & kTileMover ? 1 : 0);
    put32(pro, f32bits(env.glideSize));
    put32(pro, f32bits(float(env.iconSize <= 0 ? 32 : env.iconSize)));
    putTile(pro, self.x);
    putTile(pro, self.y);
    if (!wideSight) pro.push_back(uint8_t(env.sight));
    const uint8_t dmv[9] = {0x04, 0, 0, 0, 0, 0x01, 0, 0, 0};
    pro.insert(pro.end(), dmv, dmv + 9);
    uint8_t sub = 0x73;
    if (wideSight) sub |= 0x04;
    pro.push_back(sub);
    pro.push_back(env.seeInDark), pro.push_back(env.seeInvisible);
    if (wideSight) put32(pro, env.sight);
    pro.insert(pro.end(), 12, 0);
    put16(pro, 0);
    put16(pro, 0);
    auto axisBoundMap = [](bool scrolls, int mx) -> uint16_t {
        if (!scrolls || mx < 1) return 0xffff;
        if (mx > 0x10000) mx = 0x10000;
        return uint16_t(mx - 1);
    };
    put16(pro, axisBoundMap(env.scrollX, env.maxX));
    put16(pro, axisBoundMap(env.scrollY, env.maxY));

    Bytes b = pro;
    b.push_back(0);  // A1 New: empty
    b.push_back(uint8_t(n));
    auto idOf = [](const ActAtom& a) { return a.id; };
    for (const auto& a : atoms) {
        putRecHead(b, idOf(a), a.netid);
        putTile(b, a.x);
        putTile(b, a.y);
        put16(b, uint16_t(clampNonNeg(a.z - 1)));
    }
    b.push_back(uint8_t(n));
    for (const auto& a : atoms) {
        putRecHead(b, idOf(a), a.netid);
        put32(b, 0xffff);
    }
    b.push_back(uint8_t(n));
    for (const auto& a : atoms) {
        putRecHead(b, idOf(a), a.netid);
        b.push_back(uint8_t(a.dir));
    }
    b.push_back(uint8_t(n));
    for (const auto& a : atoms) {
        putRecHead(b, idOf(a), a.netid);
        put32(b, a.appid);
    }
    b.push_back(uint8_t(n));
    for (const auto& a : atoms) {
        putRecHead(b, idOf(a), a.netid);
        put16(b, uint16_t(a.pixelX));
        put16(b, uint16_t(a.pixelY));
        put16(b, uint16_t(a.pixelW));
        put16(b, uint16_t(a.pixelZ));
    }
    appendEmptyExtras(b);
    return b;
}

std::vector<Bytes> inView08Chunks(const std::vector<InViewObj>& objs) {
    auto one = [](const InViewObj* o, size_t n) {
        Bytes b;
        b.push_back(0x01), b.push_back(0x00);
        b.push_back(uint8_t(n));
        for (size_t i = 0; i < n; i++) {
            putRecHead(b, o[i].slot, o[i].ref);
            if (o[i].offView) {
                put16(b, 0xffff), put16(b, 0xffff), put16(b, 0xffff);
                continue;
            }
            putTile(b, o[i].x);
            putTile(b, o[i].y);
            put16(b, uint16_t(clampNonNeg(o[i].z - 1)));
        }
        b.push_back(uint8_t(n));
        for (size_t i = 0; i < n; i++) {
            putRecHead(b, o[i].slot, o[i].ref);
            b.push_back(0xff), b.push_back(0xff), b.push_back(0), b.push_back(0);
        }
        b.push_back(uint8_t(n));
        for (size_t i = 0; i < n; i++) {
            putRecHead(b, o[i].slot, o[i].ref);
            b.push_back(o[i].dir ? o[i].dir : 0x02);
        }
        b.push_back(uint8_t(n));
        for (size_t i = 0; i < n; i++) {
            putRecHead(b, o[i].slot, o[i].ref);
            put32(b, o[i].appid);
        }
        b.push_back(uint8_t(n));
        for (size_t i = 0; i < n; i++) {
            putRecHead(b, o[i].slot, o[i].ref);
            put16(b, uint16_t(o[i].pixelX));
            put16(b, uint16_t(o[i].pixelY));
            put16(b, uint16_t(o[i].pixelW));
            put16(b, uint16_t(o[i].pixelZ));
        }
        appendEmptyExtras(b);
        return b;
    };
    std::vector<Bytes> out;
    if (objs.empty()) {
        out.push_back(one(nullptr, 0));
        return out;
    }
    for (size_t i = 0; i < objs.size(); i += 250) out.push_back(one(&objs[i], std::min<size_t>(250, objs.size() - i)));
    return out;
}

Bytes inView08Update(uint32_t slot, uint16_t ref, bool pos, int x, int y, int z, bool dirChanged, uint8_t dir,
                     bool apprChanged, uint32_t appid, const int16_t* pixel) {
    Bytes b;
    b.push_back(0x01);
    b.push_back(0x00);  // A1 New: none
    if (pos) {
        b.push_back(1);
        putRecHead(b, slot, ref);
        putTile(b, x);
        putTile(b, y);
        put16(b, uint16_t(clampNonNeg(z - 1)));
        b.push_back(1);
        putRecHead(b, slot, ref);
        put32(b, 0xffff);
    } else {
        b.push_back(0);
        b.push_back(0);
    }
    if (dirChanged) {
        b.push_back(1);
        putRecHead(b, slot, ref);
        b.push_back(dir ? dir : 0x02);
    } else {
        b.push_back(0);
    }
    if (apprChanged) {
        b.push_back(1);
        putRecHead(b, slot, ref);
        put32(b, appid);
    } else {
        b.push_back(0);
    }
    if (pixel) {
        b.push_back(1);
        putRecHead(b, slot, ref);
        for (int i = 0; i < 4; i++) put16(b, uint16_t(pixel[i]));
    } else {
        b.push_back(0);  // pixel offsets
    }
    appendEmptyExtras(b);
    return b;
}

std::vector<Bytes> mobTickBodies(MobTick tick) {
    constexpr size_t kMost = 255;
    auto& [gone, recs] = tick;
    std::sort(gone.begin(), gone.end());
    std::stable_sort(recs.begin(), recs.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    std::vector<Bytes> out;
    size_t g = 0, r = 0;
    do {  // the dropped ones go first: an id may already be another mob's
        const size_t ng = std::min(gone.size() - g, kMost);
        const size_t nr = g + ng < gone.size() ? 0 : std::min(recs.size() - r, kMost);
        Bytes b = {0x01, uint8_t(ng)};
        for (size_t i = g; i < g + ng; i++) putRecHead(b, gone[i].first, gone[i].second);
        auto array = [&](bool MobTick::Rec::* has, auto&& body) {
            const size_t at = b.size();
            b.push_back(0);
            for (size_t i = r; i < r + nr; i++)
                if (recs[i].*has) {
                    b[at]++;
                    putRecHead(b, recs[i].id, recs[i].netid);
                    body(recs[i]);
                }
        };
        array(&MobTick::Rec::moved, [&](const MobTick::Rec& m) {
            putTile(b, m.x);
            putTile(b, m.y);
            put16(b, uint16_t(clampNonNeg(m.z - 1)));
        });
        array(&MobTick::Rec::moved, [&](const MobTick::Rec&) { put32(b, 0xffff); });
        array(&MobTick::Rec::turned, [&](const MobTick::Rec& m) { b.push_back(m.dir ? m.dir : 0x02); });
        array(&MobTick::Rec::dressed, [&](const MobTick::Rec& m) { put32(b, m.appid); });
        array(&MobTick::Rec::shifted, [&](const MobTick::Rec& m) {
            for (int16_t v : m.px) put16(b, uint16_t(v));
        });
        appendEmptyExtras(b);
        out.push_back(std::move(b));
        g += ng, r += nr;
    } while (g < gone.size() || r < recs.size());
    return out;
}

Bytes inView08Delta(uint32_t id, uint16_t key) {
    Bytes b(18, 0);
    b[0] = 0x01, b[1] = 0x01;
    for (int i = 0; i < 4; i++) b[size_t(2 + i)] = uint8_t(id >> (8 * i));
    b[6] = uint8_t(key), b[7] = uint8_t(key >> 8);
    return b;
}

Bytes moveDeltaBody(const ActEnv& env, bool dx, bool dy, int mapX, int eyeX, int mapY, int eyeY, uint32_t id,
                    uint16_t netid, int x, int y, uint16_t z, int dir, uint32_t appid, bool dirChanged,
                    const int16_t* pixel, bool records) {
    if (!dx && !dy) return {};
    Bytes b;
    b.push_back(uint8_t(0x01 | (dx ? 0x02 : 0) | (dy ? 0x04 : 0)));
    if (dx) putTile(b, mapX), putTile(b, eyeX);
    if (dy) putTile(b, mapY), putTile(b, eyeY);
    uint8_t mode = 0;
    mode |= env.scrollX ? 0x01 : 0x10;
    mode |= env.scrollY ? 0x02 : 0x20;
    b.push_back(0x01);
    b.push_back(mode);
    put32(b, env.apprFlags << kApprFlagsShift | 0x006u);
    put32(b, env.apprFlags & kTileMover ? 1 : 0);
    put32(b, f32bits(env.glideSize));
    put32(b, f32bits(float(env.iconSize <= 0 ? 32 : env.iconSize)));
    putTile(b, x);
    putTile(b, y);
    b.push_back(0);  // A1 New
    if (!records) {
        for (int i = 0; i < 10; i++) b.push_back(0);  // A2..A10 and the trailing u8
        return b;
    }
    b.push_back(1);  // A2 Pos
    putRecHead(b, id, netid);
    putTile(b, x);
    putTile(b, y);
    put16(b, z);
    b.push_back(1);  // A3 Bind
    putRecHead(b, id, netid);
    put32(b, 0xffff);
    if (dirChanged) {
        b.push_back(1);  // A4 Dir
        putRecHead(b, id, netid);
        b.push_back(uint8_t(dir));
        b.push_back(1);  // A5 Appearance
        putRecHead(b, id, netid);
        put32(b, appid);
    } else {
        b.push_back(0);
        b.push_back(0);
    }
    if (pixel) {
        b.push_back(1);
        putRecHead(b, id, netid);
        put16(b, uint16_t(pixel[0]));
        put16(b, uint16_t(pixel[1]));
        put16(b, 0);
        put16(b, 0);
    } else {
        b.push_back(0);
    }
    for (int i = 0; i < 4; i++) b.push_back(0);  // A7..A10
    b.push_back(0);                              // the trailing u8
    return b;
}

Bytes eyeBundleBody(const ActEnv& env, bool reset, bool dx, bool dy, int mapX, int eyeX, int mapY, int eyeY, int viewX,
                    int viewY, std::vector<std::pair<uint32_t, uint16_t>> gone, std::vector<EyeMobRec> recs,
                    bool withSight, const EyeSel& sel) {
    std::sort(gone.begin(), gone.end());
    std::sort(recs.begin(), recs.end(), [](const EyeMobRec& a, const EyeMobRec& b) { return a.id < b.id; });
    Bytes b;
    b.push_back(uint8_t(0x01 | (dx ? 0x02 : 0) | (dy ? 0x04 : 0) | (reset ? 0x60 : withSight ? 0x20 : 0)));
    if (dx) putTile(b, mapX), putTile(b, eyeX);
    if (dy) putTile(b, mapY), putTile(b, eyeY);
    if (dx || dy) {
        uint8_t mode = 0;
        mode |= env.scrollX ? 0x01 : 0x10;
        mode |= env.scrollY ? 0x02 : 0x20;
        if (sel.named) {
            b.push_back(0x00);
            b.push_back(sel.type);
            put32(b, sel.value);
            if (sel.turf) mode = 0x04;
        } else {
            b.push_back(0x01);
        }
        b.push_back(mode);
        put32(b, env.apprFlags << kApprFlagsShift | (sel.named ? sel.flagLow : 0x006u));
        put32(b, 0);
        put32(b, f32bits(env.glideSize));
        put32(b, f32bits(float(env.iconSize <= 0 ? 32 : env.iconSize)));
        putTile(b, viewX);
        putTile(b, viewY);
    }
    if (withSight && !reset) b.push_back(uint8_t(env.sight));
    if (reset) {
        b.push_back(uint8_t(env.sight));
        const uint8_t dmv[9] = {0x04, 0, 0, 0, 0, 0x01, 0, 0, 0};
        b.insert(b.end(), dmv, dmv + 9);
    }
    b.push_back(uint8_t(gone.size()));
    for (const auto& g : gone) putRecHead(b, g.first, g.second);
    auto array = [&](auto&& pick, auto&& body) {
        size_t n = 0;
        for (const auto& r : recs)
            if (pick(r)) n++;
        b.push_back(uint8_t(n));
        for (const auto& r : recs)
            if (pick(r)) {
                putRecHead(b, r.id, r.netid);
                body(r);
            }
    };
    auto all = [](const EyeMobRec&) { return true; };
    array(all, [&](const EyeMobRec& r) {
        putTile(b, r.x);
        putTile(b, r.y);
        put16(b, uint16_t(clampNonNeg(r.z - 1)));
    });
    array(all, [&](const EyeMobRec&) { put32(b, 0xffff); });
    array([](const EyeMobRec& r) { return r.dirAppr; }, [&](const EyeMobRec& r) { b.push_back(r.dir ? r.dir : 0x02); });
    array([](const EyeMobRec& r) { return r.dirAppr; }, [&](const EyeMobRec& r) { put32(b, r.appid); });
    array([](const EyeMobRec& r) { return r.pixel; },
          [&](const EyeMobRec& r) {
              for (int16_t v : r.px) put16(b, uint16_t(v));
          });
    for (int i = 0; i < 4; i++) b.push_back(0);  // A7..A10
    b.push_back(0);                              // the trailing u8
    return b;
}

}  // namespace within::game
