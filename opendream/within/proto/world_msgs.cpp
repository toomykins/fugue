#include "world_msgs.h"
#include <cstdio>

namespace within::proto {
namespace {

using std::string;

// Cursor with a latched error: a short read returns zero and poisons the parse.
struct Rd {
    const Bytes& b;
    size_t p = 0;
    bool err = false;
    explicit Rd(const Bytes& bb) : b(bb) {}
    bool need(size_t n) {
        if (err) return false;
        if (n > b.size() - p) {
            err = true;
            return false;
        }
        return true;
    }
    bool more() const { return !err && p < b.size(); }
    uint8_t u8() {
        if (!need(1)) return 0;
        return b[p++];
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        uint16_t v = le16(&b[p]);
        p += 2;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        uint32_t v = le32(&b[p]);
        p += 4;
        return v;
    }
    float f32() { return f32from(u32()); }
    Bytes take(size_t n) {
        if (!need(n)) return {};
        Bytes v(b.begin() + p, b.begin() + p + n);
        p += n;
        return v;
    }
    string str() {
        if (err) return {};
        for (size_t i = p; i < b.size(); i++)
            if (b[i] == 0) {
                string s(reinterpret_cast<const char*>(&b[p]), i - p);
                p = i + 1;
                return s;
            }
        err = true;
        return {};
    }
    // The vars_mask varint: one byte, or (when its high bit is set) a u32 re-read from the same offset.
    uint32_t varint() {
        if (!need(1)) return 0;
        if ((b[p] & 0x80) == 0) return u8();
        return u32();
    }
};

bool fail(string& err, const char* m) {
    err = m;
    return false;
}

// ====================================================================== 0x26 appearance

constexpr uint32_t kVarInfra = 0x0001, kVarLum = 0x0002, kVarInvis = 0x0004, kVarPixel = 0x0008, kVarGlide = 0x0010,
                   kVarTransform = 0x0020, kVarColor = 0x0040, kVarWide = 0x0080, kVarBlend = 0x0100,
                   kVarPlane = 0x0200, kVarMatrix = 0x0400, kVarFilters = 0x0800, kVarRender = 0x1000,
                   kVar2000 = 0x2000, kVarAFlags = 0x4000, kVar8000 = 0x8000;

int varPayloadWidth(uint32_t bit) {
    switch (bit) {
        case kVarInfra:
        case kVarLum:
        case kVarInvis:
        case kVarBlend: return 1;
        case kVarPixel: return 8;
        case kVarGlide:
        case kVarColor:
        case kVarAFlags: return 4;
        case kVarTransform: return 24;
        case kVarPlane:
        case kVar2000: return 2;
        case kVarMatrix: return 80;
        case kVar8000: return 4;
        case kVarWide: return 0;
        case kVarFilters:
        case kVarRender: return -1;
    }
    return -2;
}

int filterParamWidth(uint32_t bit) {  // -3 = no such bit, -1 = cstr
    switch (bit) {
        case 0x0001:
        case 0x0002:
        case 0x0004:
        case 0x0008:
        case 0x0010: return 4;
        case 0x0020: return 2;
        case 0x0040:
        case 0x0100: return 4;
        case 0x0200: return -1;
        case 0x0400: return 80;
        case 0x0800:
        case 0x1000: return 4;
        case 0x2000:
        case 0x4000: return 1;
    }
    return -3;
}

bool readFilters(Rd& r, std::vector<AppearanceFilter>& out) {
    int n = r.u8();
    for (int i = 0; i < n && !r.err; i++) {
        AppearanceFilter f;
        f.type = r.u8();
        if (f.type == 0) break;  // the handler returns on a zero type
        f.flags = r.u8();
        f.id = r.u32();
        f.paramMask = r.varint() & ~0x80u;
        size_t start = r.p;
        for (uint32_t bit = 1; bit <= 0x4000 && !r.err; bit <<= 1) {
            if (!(f.paramMask & bit)) continue;
            int w = filterParamWidth(bit);
            if (w == -3) return false;
            if (w < 0)
                f.str = r.str();
            else
                r.take(size_t(w));
        }
        if (f.paramMask & ~0x7fffu) return false;
        if (!r.err) f.params.assign(r.b.begin() + start, r.b.begin() + r.p);
        out.push_back(std::move(f));
    }
    return true;
}

bool decodeAppearance(const Bytes& b, Appearance& a, string& err) {
    Rd r(b);
    a.widths = {2, 4};
    a.appid = r.u32();
    a.name = r.str();
    a.suffix = r.str();
    a.iconResId = r.u32();
    a.iconState = r.str();
    a.text = r.str();
    a.maptext = r.str();
    a.maptextW = r.u16();
    a.maptextH = r.u16();
    a.maptextX = int16_t(r.u16());
    a.maptextY = int16_t(r.u16());
    a.dir = r.u8();
    a.appearanceFlags = r.u32();
    a.flags = uint8_t(a.appearanceFlags);
    for (auto& s : a.slots) {
        s.tag = r.u8();
        if (s.tag == 2) {
            s.id = r.u32();
            s.has = true;
        }
    }
    a.iconRef32 = r.u32();
    a.iconRef = uint16_t(a.iconRef32);
    {
        int n = r.u16();
        if (!r.err)
            for (int i = 0; i < n && !r.err; i++) a.verbs.push_back(r.u16());
    }
    for (auto* dst : {&a.overlays, &a.underlays}) {
        int n = r.u16();
        if (r.err) break;
        for (int i = 0; i < n && !r.err; i++) dst->push_back(r.u32());
    }
    a.overlayCount = uint16_t(a.overlays.size());
    a.underlayCount = uint16_t(a.underlays.size());
    a.layer = r.f32();
    a.screenLoc = r.str();
    a.varsMask = r.varint();
    if (r.err) return fail(err, "proto: appearance truncated");
    if (a.varsMask & ~0xffffu) return fail(err, "proto: appearance vars_mask has unmodelled high bits");
    for (uint32_t bit = 1; bit <= 0x8000; bit <<= 1) {
        if (!(a.varsMask & bit)) continue;
        int w = varPayloadWidth(bit);
        if (w == -2) return fail(err, "proto: appearance vars_mask bit unknown");
        if (bit == kVarFilters) {
            size_t start = r.p;
            if (!readFilters(r, a.filters)) return fail(err, "proto: appearance filter");
            a.vars.push_back({bit, Bytes(r.b.begin() + start, r.b.begin() + std::min(r.p, r.b.size()))});
        } else if (bit == kVarRender) {
            size_t start = r.p;
            a.renderSource = r.str();
            a.renderTarget = r.str();
            if (!r.err) a.vars.push_back({bit, Bytes(r.b.begin() + start, r.b.begin() + r.p)});
        } else if (w > 0) {
            Bytes d = r.take(size_t(w));
            if (r.err) return fail(err, "proto: appearance truncated");
            a.vars.push_back({bit, d});
            switch (bit) {
                case kVarColor:
                    a.hasColor = true;
                    a.colorR = d[0];
                    a.colorG = d[1];
                    a.colorB = d[2];
                    a.colorA = d[3];
                    break;
                case kVarPlane:
                    a.hasPlane = true;
                    a.plane = int16_t(le16(&d[0]));
                    break;
                case kVarGlide:
                    a.hasGlideSize = true;
                    a.glideSize = f32from(le32(&d[0]));
                    break;
                case kVarPixel:
                    a.hasPixelOffsets = true;
                    a.pixelX = int16_t(le16(&d[0]));
                    a.pixelY = int16_t(le16(&d[2]));
                    a.pixelW = int16_t(le16(&d[4]));
                    a.pixelZ = int16_t(le16(&d[6]));
                    break;
                case kVarTransform:
                    a.hasTransform = true;
                    for (int i = 0; i < 6; i++) a.transform[i] = f32from(le32(&d[i * 4]));
                    break;
            }
        }
        if (r.err) return fail(err, "proto: appearance truncated");
    }
    if (r.p != b.size()) return fail(err, "proto: appearance did not consume the body");
    return true;
}

Bytes encodeAppearance(const Appearance& a) {
    Bytes b;
    const int vw = a.widths.verb ? a.widths.verb : 2, iw = a.widths.verb ? a.widths.id : 4;
    auto putID = [&](uint32_t v, int n) {
        if (n == 2)
            put16(b, uint16_t(v));
        else
            put32(b, v);
    };
    put32(b, a.appid);
    putStr(b, a.name);
    putStr(b, a.suffix);
    put32(b, a.iconResId);
    putStr(b, a.iconState);
    putStr(b, a.text);
    putStr(b, a.maptext);
    put16(b, a.maptextW);
    put16(b, a.maptextH);
    put16(b, uint16_t(a.maptextX));
    put16(b, uint16_t(a.maptextY));
    b.push_back(a.dir);
    put32(b, a.appearanceFlags);
    for (const auto& s : a.slots) {
        b.push_back(s.tag);
        if (s.tag == 2) putID(s.id, iw);
    }
    putID(a.iconRef32, iw);
    put16(b, uint16_t(a.verbs.size()));
    for (uint16_t v : a.verbs) putID(v, vw);
    for (const auto* l : {&a.overlays, &a.underlays}) {
        put16(b, uint16_t(l->size()));
        for (uint32_t v : *l) putID(v, iw);
    }
    put32(b, f32bits(a.layer));
    putStr(b, a.screenLoc);
    if (a.varsMask & 0x80)
        put32(b, a.varsMask);
    else
        b.push_back(uint8_t(a.varsMask));
    for (const auto& v : a.vars) b.insert(b.end(), v.data.begin(), v.data.end());
    return b;
}

// ====================================================================== 0x24 / 0x38

bool decodeRefBind24(const Bytes& b, RefBind24& o, string& err) {
    if (b.size() != 8) return fail(err, "proto: 0x24 body is not 8 bytes");
    o.ref = le32(&b[0]);
    o.appid = le32(&b[4]);
    return true;
}
Bytes encodeRefBind24(const RefBind24& r) {
    Bytes b;
    put32(b, r.ref);
    put32(b, r.appid);
    return b;
}

bool decodeClientBind(const Bytes& b, ClientAppearanceBind& c, string& err) {
    if (b.size() < 6 || b.size() > 12 || b.size() % 2) return fail(err, "proto: 0x38 body length");
    c.appid = le32(&b[0]);
    c.nFields = int((b.size() - 4) / 2);
    for (int i = 0; i < c.nFields; i++) c.fields[i] = le16(&b[4 + 2 * i]);
    return true;
}
Bytes encodeClientBind(const ClientAppearanceBind& c) {
    int n = c.nFields ? c.nFields : 4;
    Bytes b;
    put32(b, c.appid);
    for (int i = 0; i < n; i++) put16(b, c.fields[i]);
    return b;
}

// ====================================================================== 0x08 / 0x07

InViewRec rdRec(Rd& r) {
    InViewRec x;
    x.id = r.u32();
    x.key = r.u16();
    return x;
}

void readObjectArrays(Rd& r, InView08& m) {
    for (int n = r.u8(); n > 0; n--) m.neu.push_back(rdRec(r));
    for (int n = r.u8(); n > 0; n--) {
        InViewPos e;
        e.rec = rdRec(r);
        e.x = r.u16();
        e.y = r.u16();
        e.z = r.u16();
        m.pos.push_back(e);
    }
    for (int n = r.u8(); n > 0; n--) {
        InViewBind e;
        e.rec = rdRec(r);
        e.other = r.u32();
        m.bind.push_back(e);
    }
    for (int n = r.u8(); n > 0; n--) {
        InViewDir e;
        e.rec = rdRec(r);
        e.dir = r.u8();
        m.dir.push_back(e);
    }
    for (int n = r.u8(); n > 0; n--) {
        InViewAppearance e;
        e.rec = rdRec(r);
        e.appearance = r.u32();
        m.appearance.push_back(e);
    }
    m.present = 5;
    if (r.more()) {
        m.present = 6;
        for (int n = r.u8(); n > 0; n--) {
            InViewPixel e;
            e.rec = rdRec(r);
            e.pixelX = int16_t(r.u16());
            e.pixelY = int16_t(r.u16());
            e.pixelW = int16_t(r.u16());
            e.pixelZ = int16_t(r.u16());
            m.pixel.push_back(e);
        }
    }
    if (r.more()) {
        m.present = 7;
        for (int n = r.u8(); n > 0; n--) {
            InViewBounds e;
            e.rec = rdRec(r);
            e.boundX = int16_t(r.u16());
            e.boundY = int16_t(r.u16());
            e.boundW = int16_t(r.u16());
            e.boundH = int16_t(r.u16());
            m.bounds.push_back(e);
        }
    }
    if (r.more()) {
        m.present = 8;
        for (int n = r.u8(); n > 0; n--) {
            InViewStep e;
            e.rec = rdRec(r);
            e.stepX = int16_t(r.u16());
            e.stepY = int16_t(r.u16());
            e.extra = r.u32();
            m.step.push_back(e);
        }
    }
    if (r.more()) {
        m.present = 9;
        for (int n = r.u8(); n > 0; n--) {
            InViewVisContents e;
            e.rec = rdRec(r);
            for (int k = r.u16(); k > 0; k--) {
                InViewDMValue v;
                v.type = r.u8();
                v.value = r.u32();
                e.items.push_back(v);
            }
            m.visContents.push_back(std::move(e));
        }
    }
    if (r.more()) {
        m.present = 10;
        for (int n = r.u8(); n > 0; n--) {
            InViewParticles e;
            e.rec = rdRec(r);
            e.particleId = r.u32();
            if (e.particleId != 0xffff) {
                e.fixed = r.take(r.u16());
                bool term = false;
                while (r.more()) {
                    uint16_t k = r.u16();
                    if (k == 0) {
                        term = true;
                        break;
                    }
                    ParticleGen g;
                    g.key = k;
                    g.type = r.u8();
                    if (g.type != 0xff) g.payload = r.take(r.u16());
                    e.gens.push_back(std::move(g));
                }
                e.unterminated = !term;
            }
            m.particles.push_back(std::move(e));
        }
    }
    if (r.more()) {
        m.tail = r.u8();
        m.hasTail = true;
    }
}

void putRec(Bytes& b, const InViewRec& r) {
    put32(b, r.id);
    put16(b, r.key);
}

void writeObjectArrays(Bytes& b, const InView08& m) {
    int present = m.present;
    if (!present) {
        present = 5;
        if (!m.pixel.empty()) present = 6;
        if (!m.bounds.empty()) present = 7;
        if (!m.step.empty()) present = 8;
        if (!m.visContents.empty()) present = 9;
        if (!m.particles.empty() || m.hasTail) present = 10;
    }
    b.push_back(uint8_t(m.neu.size()));
    for (auto& e : m.neu) putRec(b, e);
    b.push_back(uint8_t(m.pos.size()));
    for (auto& e : m.pos) {
        putRec(b, e.rec);
        put16(b, e.x);
        put16(b, e.y);
        put16(b, e.z);
    }
    b.push_back(uint8_t(m.bind.size()));
    for (auto& e : m.bind) {
        putRec(b, e.rec);
        put32(b, e.other);
    }
    b.push_back(uint8_t(m.dir.size()));
    for (auto& e : m.dir) {
        putRec(b, e.rec);
        b.push_back(e.dir);
    }
    b.push_back(uint8_t(m.appearance.size()));
    for (auto& e : m.appearance) {
        putRec(b, e.rec);
        put32(b, e.appearance);
    }
    if (present >= 6) {
        b.push_back(uint8_t(m.pixel.size()));
        for (auto& e : m.pixel) {
            putRec(b, e.rec);
            put16(b, uint16_t(e.pixelX));
            put16(b, uint16_t(e.pixelY));
            put16(b, uint16_t(e.pixelW));
            put16(b, uint16_t(e.pixelZ));
        }
    }
    if (present >= 7) {
        b.push_back(uint8_t(m.bounds.size()));
        for (auto& e : m.bounds) {
            putRec(b, e.rec);
            put16(b, uint16_t(e.boundX));
            put16(b, uint16_t(e.boundY));
            put16(b, uint16_t(e.boundW));
            put16(b, uint16_t(e.boundH));
        }
    }
    if (present >= 8) {
        b.push_back(uint8_t(m.step.size()));
        for (auto& e : m.step) {
            putRec(b, e.rec);
            put16(b, uint16_t(e.stepX));
            put16(b, uint16_t(e.stepY));
            put32(b, e.extra);
        }
    }
    if (present >= 9) {
        b.push_back(uint8_t(m.visContents.size()));
        for (auto& e : m.visContents) {
            putRec(b, e.rec);
            put16(b, uint16_t(e.items.size()));
            for (auto& v : e.items) {
                b.push_back(v.type);
                put32(b, v.value);
            }
        }
    }
    if (present >= 10) {
        b.push_back(uint8_t(m.particles.size()));
        for (auto& e : m.particles) {
            putRec(b, e.rec);
            put32(b, e.particleId);
            if (e.particleId == 0xffff) continue;
            put16(b, uint16_t(e.fixed.size()));
            b.insert(b.end(), e.fixed.begin(), e.fixed.end());
            for (auto& g : e.gens) {
                put16(b, g.key);
                b.push_back(g.type);
                if (g.type != 0xff) {
                    put16(b, uint16_t(g.payload.size()));
                    b.insert(b.end(), g.payload.begin(), g.payload.end());
                }
            }
            if (!e.unterminated) put16(b, 0);
        }
    }
    if (m.hasTail) b.push_back(m.tail);
}

bool decodeInView08(const Bytes& body, InView08& m, string& err) {
    Rd r(body);
    m.flags = r.u8();
    if (m.flags & 2) {
        m.extra1 = r.u16();
        m.hasExtra1 = true;
    }
    if (m.flags & 4) {
        m.extra2 = r.u16();
        m.hasExtra2 = true;
    }
    readObjectArrays(r, m);
    if (r.err) return fail(err, "proto: 0x0008 in-view body truncated");
    if (r.p != body.size()) return fail(err, "proto: 0x0008 did not consume the body");
    return true;
}
Bytes encodeInView08(const InView08& m) {
    Bytes b = {m.flags};
    if (m.flags & 2) put16(b, m.extra1);
    if (m.flags & 4) put16(b, m.extra2);
    writeObjectArrays(b, m);
    return b;
}

// Reads past one self-delimiting DM value.
void dmValueSpan(Rd& r, int depth = 0) {
    uint8_t kind = r.u8();
    switch (kind) {
        case 1:
            r.u32();
            r.u32();
            break;
        case 2:
        case 3:
            r.u32();
            r.u16();
            r.u32();
            break;
        case 4:
            r.u32();
            r.u32();
            break;
        case 6:
            while (!r.err) {
                if (r.u8() == 0) break;
            }
            break;
        case 0xc:
        case 0x2a: r.u32(); break;
        case 0xf:
            for (int n = r.u16(); n > 0 && !r.err; n--) {
                if (depth > 4096) {
                    r.err = true;
                    break;
                }
                dmValueSpan(r, depth + 1);
            }
            break;
    }
}

bool decodeWorldState07(const Bytes& body, WorldState07& m, string& err) {
    Rd r(body);
    m.flags = r.u8();
    if (m.flags & 2) {
        m.mapX = r.u16();
        m.eyeX = r.u16();
        m.hasX = true;
    }
    if (m.flags & 4) {
        m.mapY = r.u16();
        m.eyeY = r.u16();
        m.hasY = true;
    }
    if (m.flags & 6) {
        WorldStateEye e;
        e.kind = r.u8();
        if (e.kind == 0) {
            e.eyeType = r.u8();
            e.eyeValue = r.u32();
        }
        e.viewMode = r.u8();
        e.flags32 = r.u32();
        e.flags32b = r.u32();
        e.glideSize = r.f32();
        e.stepSize = r.f32();
        e.viewX = r.u16();
        e.viewY = r.u16();
        m.eye = e;
    }
    if (m.flags & 8) {
        Bytes s = r.take(2);
        if (!r.err) {
            m.skip08[0] = s[0];
            m.skip08[1] = s[1];
        }
    }
    if (m.flags & 0x10) {
        Bytes s = r.take(2);
        if (!r.err) {
            m.skip10[0] = s[0];
            m.skip10[1] = s[1];
        }
    }
    if (m.flags & 0x20) {
        m.sight = r.u8();
        m.hasSight = true;
    }
    if (m.flags & 0x40) {
        size_t start = r.p;
        dmValueSpan(r);
        if (!r.err) m.dmValue.assign(body.begin() + start, body.begin() + r.p);
    }
    if (m.flags & 0x80) {
        WorldStateVision x;
        x.sub = r.u8();
        if (x.sub & 1) x.seeInDark = r.u8();
        if (x.sub & 2) x.seeInvisible = r.u8();
        if (x.sub & 4) x.sightWide = r.u32();
        if (x.sub & 8)
            for (auto& v : x.rect0x08) v = r.u16();
        if (x.sub & 0x10)
            for (auto& v : x.viewOrigin) v = r.u16();
        if (x.sub & 0x20)
            for (auto& v : x.screenOffset) v = r.u16();
        if (x.sub & 0x40)
            for (auto& v : x.mapBounds) v = r.u16();
        m.vision = x;
    }
    readObjectArrays(r, m.objects);
    if (r.err) return fail(err, "proto: 0x0007 world-state body truncated");
    if (r.p != body.size()) return fail(err, "proto: 0x0007 did not consume the body");
    return true;
}
Bytes encodeWorldState07(const WorldState07& m) {
    Bytes b = {m.flags};
    if (m.flags & 2) {
        put16(b, m.mapX);
        put16(b, m.eyeX);
    }
    if (m.flags & 4) {
        put16(b, m.mapY);
        put16(b, m.eyeY);
    }
    if ((m.flags & 6) && m.eye) {
        const auto& e = *m.eye;
        b.push_back(e.kind);
        if (e.kind == 0) {
            b.push_back(e.eyeType);
            put32(b, e.eyeValue);
        }
        b.push_back(e.viewMode);
        put32(b, e.flags32);
        put32(b, e.flags32b);
        put32(b, f32bits(e.glideSize));
        put32(b, f32bits(e.stepSize));
        put16(b, e.viewX);
        put16(b, e.viewY);
    }
    if (m.flags & 8) b.insert(b.end(), m.skip08.begin(), m.skip08.end());
    if (m.flags & 0x10) b.insert(b.end(), m.skip10.begin(), m.skip10.end());
    if (m.flags & 0x20) b.push_back(m.sight);
    if (m.flags & 0x40) b.insert(b.end(), m.dmValue.begin(), m.dmValue.end());
    if ((m.flags & 0x80) && m.vision) {
        const auto& x = *m.vision;
        b.push_back(x.sub);
        if (x.sub & 1) b.push_back(x.seeInDark);
        if (x.sub & 2) b.push_back(x.seeInvisible);
        if (x.sub & 4) put32(b, x.sightWide);
        if (x.sub & 8)
            for (auto v : x.rect0x08) put16(b, v);
        if (x.sub & 0x10)
            for (auto v : x.viewOrigin) put16(b, v);
        if (x.sub & 0x20)
            for (auto v : x.screenOffset) put16(b, v);
        if (x.sub & 0x40)
            for (auto v : x.mapBounds) put16(b, v);
    }
    writeObjectArrays(b, m.objects);
    return b;
}

// ====================================================================== 0xf0 animate

bool decodeAnimate(const Bytes& body, Animate& a, string& err) {
    Rd r(body);
    a.kind = r.u8();
    a.ref = r.u32();
    a.ver = r.u16();
    a.delay = r.f32();
    a.chain = r.u8();
    int n = r.u16();
    if (r.err) return fail(err, "proto: 0xf0 animate body truncated");
    bool prevExt = false, wantBase = a.chain != 0;
    for (int i = 0; i < n; i++) {
        AnimateStep s;
        s.from = r.u32();
        s.to = r.u32();
        s.time = r.f32();
        s.loop = int32_t(r.u32());
        s.easing = r.u8();
        uint8_t lo = r.u8();
        s.flags = lo;
        if (lo & 0x80) s.flags |= uint32_t(r.u16()) << 16;
        bool head = (s.flags & (0x40000000u | 0x4u)) != 0;
        if (head || prevExt) {
            s.hasDelay = true;
            s.delay = r.f32();
        }
        s.tag = r.u16();
        if (head) wantBase = true;
        if (wantBase) {
            s.hasBase = true;
            s.timeBase = r.f32();
            wantBase = false;
        }
        if (s.flags & 0x10000000u) s.str = r.str();
        if (s.flags & 0x8u) {
            s.hasExt = true;
            s.ext = r.f32();
        }
        prevExt = (s.flags & 0x8u) != 0;
        if (r.err) return fail(err, "proto: 0xf0 animate body truncated");
        a.steps.push_back(std::move(s));
    }
    if (r.p != body.size()) return fail(err, "proto: 0xf0 animate body has trailing slack");
    return true;
}
Bytes encodeAnimate(const Animate& a) {
    Bytes b;
    b.push_back(a.kind);
    put32(b, a.ref);
    put16(b, a.ver);
    put32(b, f32bits(a.delay));
    b.push_back(a.chain);
    put16(b, uint16_t(a.steps.size()));
    bool prevExt = false, wantBase = a.chain != 0;
    for (const auto& s : a.steps) {
        put32(b, s.from);
        put32(b, s.to);
        put32(b, f32bits(s.time));
        put32(b, uint32_t(s.loop));
        b.push_back(s.easing);
        uint8_t lo = uint8_t(s.flags);
        b.push_back(lo);
        if (lo & 0x80) put16(b, uint16_t(s.flags >> 16));
        bool head = (s.flags & (0x40000000u | 0x4u)) != 0;
        if (head || prevExt) put32(b, f32bits(s.delay));
        put16(b, s.tag);
        if (head) wantBase = true;
        if (wantBase) {
            put32(b, f32bits(s.timeBase));
            wantBase = false;
        }
        if (s.flags & 0x10000000u) putStr(b, s.str);
        if (s.flags & 0x8u) put32(b, f32bits(s.ext));
        prevExt = (s.flags & 0x8u) != 0;
    }
    return b;
}

// ====================================================================== 0x76 HUD

bool decodeHud(const Bytes& b, HudList& out, string& err) {
    for (size_t p = 0; p < b.size();) {
        if (p + 3 > b.size()) return fail(err, "proto: 0x76 short header");
        uint8_t op = b[p];
        size_t end = le16(&b[p + 1]);
        if (end <= p || end > b.size()) return fail(err, "proto: 0x76 bad end offset");
        const uint8_t* r = &b[p];
        size_t len = end - p;
        HudSlot s;
        s.op = op;
        if (op == kHudRemove) {
            if (len != 9) return fail(err, "proto: 0x76 remove record length");
            s.index = le32(r + 3);
            s.flags = le16(r + 7);
        } else if (op == kHudAdd || op == kHudAdd3) {
            if (len != 14) return fail(err, "proto: 0x76 add record length");
            s.kind = r[3];
            s.index = le32(r + 4);
            s.ver = le16(r + 8);
            s.appid = le32(r + 10);
        } else {
            return fail(err, "proto: 0x76 unknown tag");
        }
        out.slots.push_back(s);
        p = end;
    }
    return true;
}
Bytes encodeHud(const HudList& l) {
    Bytes b;
    for (const auto& s : l.slots) {
        uint8_t op = s.op ? s.op : kHudAdd;
        if (op == kHudRemove) {
            b.push_back(op);
            put16(b, uint16_t(b.size() + 8));
            put32(b, s.index);
            put16(b, s.flags);
            continue;
        }
        size_t at = b.size();
        b.push_back(op);
        put16(b, uint16_t(at + 14));
        b.push_back(s.kind ? s.kind : 0x02);
        put32(b, s.index);
        put16(b, s.ver);
        put32(b, s.appid);
    }
    return b;
}

// ====================================================================== 0xd8 cell refresh

bool decodeCellRefresh(const Bytes& b, CellRefresh& out, string& err) {
    if (b.size() < 2) return fail(err, "proto: short 0xd8");
    size_t n = le16(&b[0]), p = 2;
    while (p < b.size()) {
        CellRefreshRec rec;
        size_t cnt;
        if (b[p] == 0x01) {
            if (p + 13 > b.size()) return fail(err, "proto: 0xd8 short xy head");
            rec.tag = 1;
            rec.x = le16(&b[p + 1]);
            rec.y = le16(&b[p + 3]);
            rec.z = le16(&b[p + 5]);
            rec.appid = le32(&b[p + 7]);
            cnt = le16(&b[p + 11]);
            p += 13;
        } else {
            if (p + 7 > b.size()) return fail(err, "proto: 0xd8 short ref head");
            rec.tag = b[p];
            rec.ref = le32(&b[p + 1]);
            cnt = le16(&b[p + 5]);
            p += 7;
        }
        for (size_t i = 0; i < cnt; i++) {
            if (p + 5 > b.size()) return fail(err, "proto: 0xd8 short contents entry");
            rec.contents.push_back({b[p], le32(&b[p + 1])});
            p += 5;
        }
        out.records.push_back(std::move(rec));
    }
    if (out.records.size() != n) return fail(err, "proto: 0xd8 header count mismatch");
    return true;
}
Bytes encodeCellRefresh(const CellRefresh& c) {
    Bytes b;
    put16(b, uint16_t(c.records.size()));
    for (const auto& r : c.records) {
        if (r.tag != 1) {
            b.push_back(r.tag);
            put32(b, r.ref);
            put16(b, uint16_t(r.contents.size()));
        } else {
            b.push_back(1);
            put16(b, r.x);
            put16(b, r.y);
            put16(b, r.z);
            put32(b, r.appid);
            put16(b, uint16_t(r.contents.size()));
        }
        for (const auto& e : r.contents) {
            b.push_back(e.type);
            put32(b, e.value);
        }
    }
    return b;
}

// ====================================================================== 0x6a stat panel

bool readStatValue(Rd& r, StatValue& v, int depth) {
    size_t start = r.p;
    v.kind = r.u8();
    if (r.err) return false;
    switch (v.kind) {
        case 0x01:
            v.head = r.u32();
            v.appid = r.u32();
            v.hasAppid = !r.err;
            break;
        case 0x04:
            v.head = r.u32();
            v.appid = r.u32();
            v.hasAppid = !r.err;
            break;
        case 0x02:
        case 0x03:
            v.head = r.u32();
            r.u16();
            v.appid = r.u32();
            v.hasAppid = !r.err;
            break;
        case 0x06: v.text = r.str(); break;
        case 0x0c: r.u32(); break;
        case 0x0f: {
            if (depth > 8) return false;
            int n = r.u16();
            for (int i = 0; i < n && !r.err; i++) {
                StatValue sub;
                if (!readStatValue(r, sub, depth + 1)) return false;
            }
            break;
        }
        case 0x2a: v.num = double(f32from(r.u32())); break;
        default: break;
    }
    if (r.err) return false;
    v.raw.assign(r.b.begin() + start, r.b.begin() + r.p);
    return true;
}
void putStatValue(Bytes& b, const StatValue& v) {
    if (!v.raw.empty()) {
        b.insert(b.end(), v.raw.begin(), v.raw.end());
        return;
    }
    b.push_back(v.kind);
    if (v.kind == 0x06)
        putStr(b, v.text);
    else if (v.kind == 0x2a)
        put32(b, f32bits(float(v.num)));
}

bool decodeStatPanel(const Bytes& body, StatPanel& m, string& err) {
    Rd r(body);
    m.flags = r.u8();
    m.token = r.u8();
    if (r.err) return fail(err, "statpanel: truncated frame");
    auto value = [&](Bytes& keep) {
        StatValue v;
        if (!readStatValue(r, v, 0)) return false;
        keep = v.raw;
        return true;
    };
    if (m.flags & 0x01)
        if (!value(m.value1)) return fail(err, "statpanel: value");
    if (m.flags & 0x02) {
        int n = r.u16();
        m.hasTabs = true;
        for (int i = 0; i < n; i++) {
            string s = r.str();
            if (r.err) return fail(err, "statpanel: tab");
            m.tabs.push_back(s);
        }
        if (r.err) return fail(err, "statpanel: tabs");
    }
    if (m.flags & 0x04) {
        m.selected = r.u16();
        m.hasSelected = true;
        if (r.err) return fail(err, "statpanel: selected");
    }
    if (m.flags & 0x08)
        if (!value(m.value8)) return fail(err, "statpanel: value");
    int nrows = r.u16();
    if (r.err) return fail(err, "statpanel: rows");
    for (int i = 0; i < nrows; i++) {
        StatRow row;
        row.name = r.str();
        if (r.err) return fail(err, "statpanel: row name");
        if (!readStatValue(r, row.value, 0)) return fail(err, "statpanel: row value");
        row.ordinal = r.u16();
        if (r.err) return fail(err, "statpanel: row ordinal");
        m.rows.push_back(std::move(row));
    }
    int nclear = r.u16();
    if (r.err) return fail(err, "statpanel: clears");
    for (int i = 0; i < nclear; i++) {
        m.clears.push_back(r.u16());
        if (r.err) return fail(err, "statpanel: clear");
    }
    if (r.p != body.size()) return fail(err, "statpanel: trailing bytes");
    return true;
}
Bytes encodeStatPanel(const StatPanel& m) {
    Bytes b = {m.flags, m.token};
    if (m.flags & 0x01) b.insert(b.end(), m.value1.begin(), m.value1.end());
    if (m.flags & 0x02) {
        put16(b, uint16_t(m.tabs.size()));
        for (auto& t : m.tabs) putStr(b, t);
    }
    if (m.flags & 0x04) put16(b, m.selected);
    if (m.flags & 0x08) b.insert(b.end(), m.value8.begin(), m.value8.end());
    put16(b, uint16_t(m.rows.size()));
    for (auto& row : m.rows) {
        putStr(b, row.name);
        putStatValue(b, row.value);
        put16(b, row.ordinal);
    }
    put16(b, uint16_t(m.clears.size()));
    for (uint16_t c : m.clears) put16(b, c);
    return b;
}

// ====================================================================== 0x61 / 0x14 / 0x12 grids

constexpr uint32_t kRunMark = 0xffffffffu;

bool decodeMapGrid(uint16_t type, const Bytes& b, MapGrid& g, string& err) {
    if (b.size() < 6) return fail(err, "proto: short map grid");
    g.type = type;
    g.x0 = le16(&b[0]);
    g.y0 = le16(&b[2]);
    g.z = le16(&b[4]);
    size_t p = 6;
    uint32_t cur = 0;
    bool first = true;
    while (p < b.size()) {
        if (p + 4 > b.size()) return fail(err, "proto: map grid truncated at cell");
        uint32_t v = le32(&b[p]);
        p += 4;
        GridToken t;
        if (v == kRunMark) {
            if (p >= b.size()) return fail(err, "proto: map grid run marker missing count");
            int run = b[p] + 1;
            t.lit = false;
            t.run = b[p];
            if (first) run++;
            p++;
            for (int i = 0; i < run; i++) g.cells.push_back(cur);
        } else {
            cur = v;
            t.id = v;
            g.cells.push_back(v);
        }
        g.tokens.push_back(t);
        first = false;
    }
    return true;
}
void putTokens(Bytes& b, const std::vector<GridToken>& ts) {
    for (const auto& t : ts) {
        if (t.lit)
            put32(b, t.id);
        else {
            put32(b, kRunMark);
            b.push_back(t.run);
        }
    }
}
Bytes encodeMapGrid(const MapGrid& g) {
    Bytes b;
    put16(b, g.x0);
    put16(b, g.y0);
    put16(b, g.z);
    putTokens(b, g.tokens);
    return b;
}

// ====================================================================== 0xca / 0xcb

bool decodeRegionVis(uint16_t typ, const Bytes& b, RegionVis& rv, string& err) {
    if (b.size() < 7) return fail(err, "proto: region vis too short");
    rv.type = typ;
    rv.flag = b[0];
    size_t p = 1;
    rv.x1 = le16(&b[p]);
    rv.y1 = le16(&b[p + 2]);
    rv.z1 = le16(&b[p + 4]);
    p += 6;
    rv.x2 = rv.x1;
    rv.y2 = rv.y1;
    rv.z2 = rv.z1;
    if (rv.flag != 0) {
        if (b.size() < p + 6) return fail(err, "proto: region vis two-corner body truncated");
        rv.x2 = le16(&b[p]);
        rv.y2 = le16(&b[p + 2]);
        rv.z2 = le16(&b[p + 4]);
        p += 6;
    }
    long long cells =
        (long long)(int(rv.x2) - int(rv.x1) + 1) * (int(rv.y2) - int(rv.y1) + 1) * (int(rv.z2) - int(rv.z1) + 1);
    if (cells <= 0) return fail(err, "proto: region vis degenerate box");
    while ((long long)rv.appids.size() < cells) {
        if (b.size() < p + 4) return fail(err, "proto: region vis cell stream truncated");
        uint32_t appid = le32(&b[p]);
        p += 4;
        GridToken t;
        if (appid == kRunMark) {
            if (b.size() < p + 1) return fail(err, "proto: region vis blank run missing count");
            int run = b[p++];
            t.lit = false;
            t.run = uint8_t(run);
            for (int i = 0; i < run && (long long)rv.appids.size() < cells; i++) rv.appids.push_back(0xffff);
        } else {
            t.id = appid;
            rv.appids.push_back(appid);
        }
        rv.tokens.push_back(t);
    }
    if (p != b.size()) return fail(err, "proto: region vis trailing bytes");
    return true;
}
Bytes encodeRegionVis(const RegionVis& rv) {
    Bytes b = {rv.flag};
    put16(b, rv.x1);
    put16(b, rv.y1);
    put16(b, rv.z1);
    if (rv.flag) {
        put16(b, rv.x2);
        put16(b, rv.y2);
        put16(b, rv.z2);
    }
    putTokens(b, rv.tokens);
    return b;
}

// ====================================================================== boot frames

bool decodeClientCommands(const Bytes& b, ClientCommands& c, string& err) {
    Rd r(b);
    c.click = r.u8();
    c.dblClick = r.u8();
    c.flag2 = r.u8();
    c.hasResources = r.u8();
    c.b4 = r.u8();
    c.b5 = r.u8();
    c.b6 = r.u8();
    c.b7 = r.u8();
    c.resourceCount = r.u32();
    c.formatFlags = r.u32();
    if (c.formatFlags & 0x80000000u) {
        c.hasMovement = true;
        c.movement = r.u32();
    }
    c.major = r.u16();
    c.compat = r.u16();
    for (auto& v : c.pad) v = r.u8();
    c.label = r.str();
    c.marker = r.u8();
    c.build = r.u16();
    c.zero1 = r.u16();
    c.major2 = r.u16();
    c.zero2 = r.u16();
    if (r.err) return fail(err, "proto: 0x3b truncated");
    if (r.p != b.size()) return fail(err, "proto: 0x3b trailing bytes");
    return true;
}
Bytes encodeClientCommands(const ClientCommands& c) {
    Bytes b = {c.click, c.dblClick, c.flag2, c.hasResources, c.b4, c.b5, c.b6, c.b7};
    put32(b, c.resourceCount);
    put32(b, c.formatFlags);
    if (c.formatFlags & 0x80000000u) put32(b, c.movement);
    put16(b, c.major);
    put16(b, c.compat);
    for (uint8_t v : c.pad) b.push_back(v);
    putStr(b, c.label);
    b.push_back(c.marker);
    put16(b, c.build);
    put16(b, c.zero1);
    put16(b, c.major2);
    put16(b, c.zero2);
    return b;
}

bool decodeWorldInfo(const Bytes& b, WorldInfo& w, string& err) {
    Rd r(b);
    w.name = r.str();
    Bytes sr = r.take(2);
    if (r.err) return fail(err, "proto: 0x72 truncated");
    w.status.assign(sr.begin(), sr.end());
    w.zeros = r.take(10);
    w.nonce = r.u32();
    w.marker = r.u8();
    w.hub = r.str();
    w.pad = r.u8();
    w.skin = r.str();
    w.version = r.u32();
    w.countA = r.u32();
    w.countB = r.u32();
    w.md5 = r.str();
    w.version2 = r.u32();
    if (r.err) return fail(err, "proto: 0x72 truncated");
    if (r.p != b.size()) return fail(err, "proto: 0x72 trailing bytes");
    return true;
}
Bytes encodeWorldInfo(const WorldInfo& w) {
    Bytes b;
    putStr(b, w.name);
    putRaw(b, w.status);
    b.insert(b.end(), w.zeros.begin(), w.zeros.end());
    put32(b, w.nonce);
    b.push_back(w.marker);
    putStr(b, w.hub);
    b.push_back(w.pad);
    putStr(b, w.skin);
    put32(b, w.version);
    put32(b, w.countA);
    put32(b, w.countB);
    putStr(b, w.md5);
    put32(b, w.version2);
    return b;
}

// ====================================================================== canonical rendering

string hexs(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    string s;
    for (size_t i = 0; i < n; i++) {
        s.push_back(d[p[i] >> 4]);
        s.push_back(d[p[i] & 15]);
    }
    return s;
}
string S(const string& s) { return "s:" + hexs(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
string B(const Bytes& b) { return "b:" + hexs(b.data(), b.size()); }
string N(unsigned long long v) { return std::to_string(v); }
string Z(long long v) { return std::to_string(v); }
string F(float f) {
    char b[16];
    std::snprintf(b, sizeof b, "f32:%08x", f32bits(f));
    return b;
}
string F64(double d) {
    uint64_t u;
    std::memcpy(&u, &d, 8);
    char b[32];
    std::snprintf(b, sizeof b, "f64:%016llx", (unsigned long long)u);
    return b;
}
string T(bool v) { return v ? "1" : "0"; }

struct Obj {
    string name, body;
    explicit Obj(const char* n) : name(n) {}
    Obj& add(const char* k, const string& v) {
        if (!body.empty()) body += ',';
        body += k;
        body += '=';
        body += v;
        return *this;
    }
    string str() const { return name + "{" + body + "}"; }
};
template <class V, class Fn>
string list(const V& v, Fn f) {
    string s = "[";
    bool first = true;
    for (const auto& e : v) {
        if (!first) s += ',';
        first = false;
        s += f(e);
    }
    return s + "]";
}
string cRec(const InViewRec& r) { return Obj("InViewRec").add("ID", N(r.id)).add("Key", N(r.key)).str(); }
string cAny16(const uint16_t& v) { return N(v); }
string cAny32(const uint32_t& v) { return N(v); }

string cInView(const InView08& m) {
    return Obj("InView08")
        .add("Flags", N(m.flags))
        .add("Extra1", N(m.extra1))
        .add("Extra2", N(m.extra2))
        .add("HasExtra1", T(m.hasExtra1))
        .add("HasExtra2", T(m.hasExtra2))
        .add("New", list(m.neu, cRec))
        .add("Pos", list(m.pos,
                         [](const InViewPos& e) {
                             return Obj("InViewPos")
                                 .add("InViewRec", cRec(e.rec))
                                 .add("X", N(e.x))
                                 .add("Y", N(e.y))
                                 .add("Z", N(e.z))
                                 .str();
                         }))
        .add("Bind", list(m.bind,
                          [](const InViewBind& e) {
                              return Obj("InViewBind").add("InViewRec", cRec(e.rec)).add("Other", N(e.other)).str();
                          }))
        .add("Dir", list(m.dir,
                         [](const InViewDir& e) {
                             return Obj("InViewDir").add("InViewRec", cRec(e.rec)).add("Dir", N(e.dir)).str();
                         }))
        .add("Appearance", list(m.appearance,
                                [](const InViewAppearance& e) {
                                    return Obj("InViewAppearance")
                                        .add("InViewRec", cRec(e.rec))
                                        .add("Appearance", N(e.appearance))
                                        .str();
                                }))
        .add("Pixel", list(m.pixel,
                           [](const InViewPixel& e) {
                               return Obj("InViewPixel")
                                   .add("InViewRec", cRec(e.rec))
                                   .add("PixelX", Z(e.pixelX))
                                   .add("PixelY", Z(e.pixelY))
                                   .add("PixelW", Z(e.pixelW))
                                   .add("PixelZ", Z(e.pixelZ))
                                   .str();
                           }))
        .add("Bounds", list(m.bounds,
                            [](const InViewBounds& e) {
                                return Obj("InViewBounds")
                                    .add("InViewRec", cRec(e.rec))
                                    .add("BoundX", Z(e.boundX))
                                    .add("BoundY", Z(e.boundY))
                                    .add("BoundW", Z(e.boundW))
                                    .add("BoundH", Z(e.boundH))
                                    .str();
                            }))
        .add("Step", list(m.step,
                          [](const InViewStep& e) {
                              return Obj("InViewStep")
                                  .add("InViewRec", cRec(e.rec))
                                  .add("StepX", Z(e.stepX))
                                  .add("StepY", Z(e.stepY))
                                  .add("Extra", N(e.extra))
                                  .str();
                          }))
        .add("VisContents",
             list(m.visContents,
                  [](const InViewVisContents& e) {
                      return Obj("InViewVisContents")
                          .add("InViewRec", cRec(e.rec))
                          .add("Items",
                               list(e.items,
                                    [](const InViewDMValue& v) {
                                        return Obj("DMValue").add("Type", N(v.type)).add("Value", N(v.value)).str();
                                    }))
                          .str();
                  }))
        .add("Particles", list(m.particles,
                               [](const InViewParticles& e) {
                                   return Obj("InViewParticles")
                                       .add("InViewRec", cRec(e.rec))
                                       .add("ParticleID", N(e.particleId))
                                       .add("Fixed", B(e.fixed))
                                       .add("Gens", list(e.gens,
                                                         [](const ParticleGen& g) {
                                                             return Obj("ParticleGen")
                                                                 .add("Key", N(g.key))
                                                                 .add("Type", N(g.type))
                                                                 .add("Payload", B(g.payload))
                                                                 .str();
                                                         }))
                                       .str();
                               }))
        .add("Tail", N(m.tail))
        .add("HasTail", T(m.hasTail))
        .str();
}

string canonAppearance(const Appearance& a) {
    return Obj("Appearance")
        .add("Appid", N(a.appid))
        .add("Name", S(a.name))
        .add("Suffix", S(a.suffix))
        .add("IconResID", N(a.iconResId))
        .add("IconState", S(a.iconState))
        .add("Text", S(a.text))
        .add("Maptext", S(a.maptext))
        .add("MaptextW", N(a.maptextW))
        .add("MaptextH", N(a.maptextH))
        .add("MaptextX", Z(a.maptextX))
        .add("MaptextY", Z(a.maptextY))
        .add("Dir", N(a.dir))
        .add("AppearanceFlags", N(a.appearanceFlags))
        .add("Slots",
             list(a.slots,
                  [](const AppearanceSlot& s) {
                      return Obj("AppearanceSlot").add("Tag", N(s.tag)).add("ID", N(s.id)).add("Has", T(s.has)).str();
                  }))
        .add("IconRef32", N(a.iconRef32))
        .add("Verbs", list(a.verbs, cAny16))
        .add("Overlays", list(a.overlays, cAny32))
        .add("Underlays", list(a.underlays, cAny32))
        .add("Layer", F(a.layer))
        .add("ScreenLoc", S(a.screenLoc))
        .add("VarsMask", N(a.varsMask))
        .add("Vars", list(a.vars,
                          [](const AppearanceVar& v) {
                              return Obj("AppearanceVar").add("Bit", N(v.bit)).add("Data", B(v.data)).str();
                          }))
        .add("Filters", list(a.filters,
                             [](const AppearanceFilter& f) {
                                 return Obj("AppearanceFilter")
                                     .add("Type", N(f.type))
                                     .add("Flags", N(f.flags))
                                     .add("ID", N(f.id))
                                     .add("ParamMask", N(f.paramMask))
                                     .add("Params", B(f.params))
                                     .add("Str", S(f.str))
                                     .str();
                             }))
        .add("RenderSource", S(a.renderSource))
        .add("RenderTarget", S(a.renderTarget))
        .add("Widths", Obj("AppearanceIDWidths").add("Verb", Z(a.widths.verb)).add("ID", Z(a.widths.id)).str())
        .add("HasColor", T(a.hasColor))
        .add("ColorR", N(a.colorR))
        .add("ColorG", N(a.colorG))
        .add("ColorB", N(a.colorB))
        .add("ColorA", N(a.colorA))
        .add("Plane", Z(a.plane))
        .add("HasPlane", T(a.hasPlane))
        .add("PixelX", Z(a.pixelX))
        .add("PixelY", Z(a.pixelY))
        .add("PixelW", Z(a.pixelW))
        .add("PixelZ", Z(a.pixelZ))
        .add("HasPixelOffsets", T(a.hasPixelOffsets))
        .add("GlideSize", F(a.glideSize))
        .add("HasGlideSize", T(a.hasGlideSize))
        .add("Transform", list(a.transform, F))
        .add("HasTransform", T(a.hasTransform))
        .add("Flags", N(a.flags))
        .add("IconRef", N(a.iconRef))
        .add("OverlayCount", N(a.overlayCount))
        .add("UnderlayCount", N(a.underlayCount))
        .str();
}

string canonStatValue(const StatValue& v) {
    return Obj("StatValue")
        .add("Kind", N(v.kind))
        .add("Text", S(v.text))
        .add("Num", F64(v.num))
        .add("Appid", N(v.appid))
        .add("HasAppid", T(v.hasAppid))
        .add("Head", N(v.head))
        .str();
}

}  // namespace

// ====================================================================== public

bool isWorldType(uint16_t t) {
    switch (t) {
        case 0x26:
        case 0x24:
        case 0x38:
        case 0x08:
        case 0x07:
        case 0xf0:
        case 0x76:
        case 0xd8:
        case 0x6a:
        case 0x61:
        case 0x14:
        case 0x12:
        case 0xca:
        case 0xcb:
        case 0x3b:
        case 0x72:
        case 0x37:
        case 0xc8:
        case 0x9c:
        case 0x6e:
        case 0x6f:
        case 0x21:
        case 0x18:
        case 0x8d:
        case 0xcd: return true;
    }
    return false;
}

bool decodeWorld(uint16_t t, const Bytes& b, WorldMsg& out, string& err) {
    switch (t) {
        case 0x26: {
            Appearance x;
            if (!decodeAppearance(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x24: {
            RefBind24 x;
            if (!decodeRefBind24(b, x, err)) return false;
            out = x;
            return true;
        }
        case 0x38: {
            ClientAppearanceBind x;
            if (!decodeClientBind(b, x, err)) return false;
            out = x;
            return true;
        }
        case 0x08: {
            InView08 x;
            if (!decodeInView08(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x07: {
            WorldState07 x;
            if (!decodeWorldState07(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0xf0: {
            Animate x;
            if (!decodeAnimate(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x76: {
            HudList x;
            if (!decodeHud(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0xd8: {
            CellRefresh x;
            if (!decodeCellRefresh(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x6a: {
            StatPanel x;
            if (!decodeStatPanel(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x61:
        case 0x14:
        case 0x12: {
            MapGrid x;
            if (!decodeMapGrid(t, b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0xca:
        case 0xcb: {
            RegionVis x;
            if (!decodeRegionVis(t, b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x3b: {
            ClientCommands x;
            if (!decodeClientCommands(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x72: {
            WorldInfo x;
            if (!decodeWorldInfo(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case 0x37:
            if (b.size() != 8) return fail(err, "proto: 0x37 body is not 8 bytes");
            out = Metric37{le32(&b[0]), le32(&b[4])};
            return true;
        case 0xc8:
            if (b.size() != 6) return fail(err, "proto: 0xc8 body is not 6 bytes");
            out = IconSize{le16(&b[0]), le16(&b[2]), le16(&b[4])};
            return true;
        case 0x9c: {
            if (b.size() < 2 || b[0] != 0 || b.back() != 0) return fail(err, "proto: 0x9c shape");
            string s(reinterpret_cast<const char*>(&b[1]), b.size() - 2);
            if (s.find('\0') != string::npos) return fail(err, "proto: 0x9c interior NUL");
            out = CommandText{std::move(s)};
            return true;
        }
        case 0x6e:
        case 0x6f:
            if (b.size() != 4) return fail(err, "proto: 0x6e/0x6f body is not 4 bytes");
            out = IdGone{t, le32(&b[0])};
            return true;
        case 0x21:
            if (b.size() != 21) return fail(err, "proto: 0x21 body is not 21 bytes");
            out = EmptyMapViewport{b};
            return true;
        case 0x18:
        case 0x8d:
        case 0xcd:
            if (!b.empty()) return fail(err, "proto: bodyless type with a body");
            out = Bodyless{t};
            return true;
    }
    return fail(err, "proto: no world decoder for this type");
}

Bytes encodeWorld(const WorldMsg& m) {
    struct V {
        Bytes operator()(const Appearance& x) const { return encodeAppearance(x); }
        Bytes operator()(const RefBind24& x) const { return encodeRefBind24(x); }
        Bytes operator()(const ClientAppearanceBind& x) const { return encodeClientBind(x); }
        Bytes operator()(const InView08& x) const { return encodeInView08(x); }
        Bytes operator()(const WorldState07& x) const { return encodeWorldState07(x); }
        Bytes operator()(const Animate& x) const { return encodeAnimate(x); }
        Bytes operator()(const HudList& x) const { return encodeHud(x); }
        Bytes operator()(const CellRefresh& x) const { return encodeCellRefresh(x); }
        Bytes operator()(const StatPanel& x) const { return encodeStatPanel(x); }
        Bytes operator()(const MapGrid& x) const { return encodeMapGrid(x); }
        Bytes operator()(const RegionVis& x) const { return encodeRegionVis(x); }
        Bytes operator()(const ClientCommands& x) const { return encodeClientCommands(x); }
        Bytes operator()(const WorldInfo& x) const { return encodeWorldInfo(x); }
        Bytes operator()(const Metric37& x) const {
            Bytes b;
            put32(b, x.a);
            put32(b, x.b);
            return b;
        }
        Bytes operator()(const IconSize& x) const {
            Bytes b;
            put16(b, x.w);
            put16(b, x.h);
            put16(b, x.pad);
            return b;
        }
        Bytes operator()(const CommandText& x) const {
            Bytes b = {0};
            putStr(b, x.text);
            return b;
        }
        Bytes operator()(const IdGone& x) const {
            Bytes b;
            put32(b, x.id);
            return b;
        }
        Bytes operator()(const EmptyMapViewport& x) const { return x.raw; }
        Bytes operator()(const Bodyless&) const { return {}; }
    };
    return std::visit(V{}, m);
}

std::string canonWorld(const WorldMsg& m) {
    struct V {
        string operator()(const Appearance& x) const { return canonAppearance(x); }
        string operator()(const RefBind24& x) const {
            return Obj("RefBind24").add("Ref", N(x.ref)).add("Appid", N(x.appid)).str();
        }
        string operator()(const ClientAppearanceBind& x) const {
            return Obj("ClientAppearanceBind")
                .add("Appid", N(x.appid))
                .add("Fields", list(x.fields, cAny16))
                .add("NFields", Z(x.nFields))
                .str();
        }
        string operator()(const InView08& x) const { return cInView(x); }
        string operator()(const WorldState07& x) const {
            return Obj("WorldState07")
                .add("Flags", N(x.flags))
                .add("HasX", T(x.hasX))
                .add("MapX", N(x.mapX))
                .add("EyeX", N(x.eyeX))
                .add("HasY", T(x.hasY))
                .add("MapY", N(x.mapY))
                .add("EyeY", N(x.eyeY))
                .add("Eye", x.eye ? Obj("WorldStateEye")
                                        .add("Kind", N(x.eye->kind))
                                        .add("EyeType", N(x.eye->eyeType))
                                        .add("EyeValue", N(x.eye->eyeValue))
                                        .add("ViewMode", N(x.eye->viewMode))
                                        .add("Flags32", N(x.eye->flags32))
                                        .add("Flags32b", N(x.eye->flags32b))
                                        .add("GlideSize", F(x.eye->glideSize))
                                        .add("StepSize", F(x.eye->stepSize))
                                        .add("ViewX", N(x.eye->viewX))
                                        .add("ViewY", N(x.eye->viewY))
                                        .str()
                                  : string("nil"))
                .add("Sight", N(x.sight))
                .add("HasSight", T(x.hasSight))
                .add("DMValue", B(x.dmValue))
                .add("Vision", x.vision ? Obj("WorldStateVision")
                                              .add("Sub", N(x.vision->sub))
                                              .add("SeeInDark", N(x.vision->seeInDark))
                                              .add("SeeInvisible", N(x.vision->seeInvisible))
                                              .add("SightWide", N(x.vision->sightWide))
                                              .add("Rect0x08", list(x.vision->rect0x08, cAny16))
                                              .add("ViewOrigin", list(x.vision->viewOrigin, cAny16))
                                              .add("ScreenOffset", list(x.vision->screenOffset, cAny16))
                                              .add("MapBounds", list(x.vision->mapBounds, cAny16))
                                              .str()
                                        : string("nil"))
                .add("Objects", cInView(x.objects))
                .str();
        }
        string operator()(const Animate& x) const {
            return Obj("Animate")
                .add("Kind", N(x.kind))
                .add("Ref", N(x.ref))
                .add("Ver", N(x.ver))
                .add("Delay", F(x.delay))
                .add("Chain", N(x.chain))
                .add("Steps", list(x.steps,
                                   [](const AnimateStep& s) {
                                       return Obj("AnimateStep")
                                           .add("From", N(s.from))
                                           .add("To", N(s.to))
                                           .add("Time", F(s.time))
                                           .add("Loop", Z(s.loop))
                                           .add("Easing", N(s.easing))
                                           .add("Flags", N(s.flags))
                                           .add("Tag", N(s.tag))
                                           .add("HasDelay", T(s.hasDelay))
                                           .add("Delay", F(s.delay))
                                           .add("HasBase", T(s.hasBase))
                                           .add("TimeBase", F(s.timeBase))
                                           .add("Str", S(s.str))
                                           .add("HasExt", T(s.hasExt))
                                           .add("Ext", F(s.ext))
                                           .str();
                                   }))
                .str();
        }
        string operator()(const HudList& x) const {
            return list(x.slots, [](const HudSlot& s) {
                return Obj("HUDSlot")
                    .add("Op", N(s.op))
                    .add("Kind", N(s.kind))
                    .add("Index", N(s.index))
                    .add("Ver", N(s.ver))
                    .add("Appid", N(s.appid))
                    .add("Flags", N(s.flags))
                    .str();
            });
        }
        string operator()(const CellRefresh& x) const {
            return Obj("CellRefresh")
                .add("Records", list(x.records,
                                     [](const CellRefreshRec& r) {
                                         return Obj("CellRefreshRec")
                                             .add("Tag", N(r.tag))
                                             .add("X", N(r.x))
                                             .add("Y", N(r.y))
                                             .add("Z", N(r.z))
                                             .add("Ref", N(r.ref))
                                             .add("Appid", N(r.appid))
                                             .add("Contents", list(r.contents,
                                                                   [](const CellRefreshRef& c) {
                                                                       return Obj("CellRefreshRef")
                                                                           .add("Type", N(c.type))
                                                                           .add("Value", N(c.value))
                                                                           .str();
                                                                   }))
                                             .str();
                                     }))
                .str();
        }
        string operator()(const StatPanel& x) const {
            return Obj("StatPanelMsg")
                .add("Flags", N(x.flags))
                .add("Token", N(x.token))
                .add("HasTabs", T(x.hasTabs))
                .add("Tabs", list(x.tabs, [](const string& s) { return S(s); }))
                .add("HasSelected", T(x.hasSelected))
                .add("Selected", N(x.selected))
                .add("Rows", list(x.rows,
                                  [](const StatRow& r) {
                                      return Obj("StatRowMsg")
                                          .add("Name", S(r.name))
                                          .add("Value", canonStatValue(r.value))
                                          .add("Ordinal", N(r.ordinal))
                                          .str();
                                  }))
                .add("Clears", list(x.clears, cAny16))
                .str();
        }
        string operator()(const MapGrid& x) const {
            return Obj("MapGrid")
                .add("X0", N(x.x0))
                .add("Y0", N(x.y0))
                .add("Z", N(x.z))
                .add("Cells", list(x.cells, cAny32))
                .str();
        }
        string operator()(const RegionVis& x) const {
            return Obj("RegionVis")
                .add("Type", N(x.type))
                .add("Flag", N(x.flag))
                .add("X1", N(x.x1))
                .add("Y1", N(x.y1))
                .add("Z1", N(x.z1))
                .add("X2", N(x.x2))
                .add("Y2", N(x.y2))
                .add("Z2", N(x.z2))
                .add("Appids", list(x.appids, cAny32))
                .str();
        }
        string operator()(const ClientCommands& x) const {
            return Obj("ClientCommands")
                .add("Click", N(x.click))
                .add("DblClick", N(x.dblClick))
                .add("Flag2", N(x.flag2))
                .add("HasResources", N(x.hasResources))
                .add("B4", N(x.b4))
                .add("B5", N(x.b5))
                .add("B6", N(x.b6))
                .add("B7", N(x.b7))
                .add("ResourceCount", N(x.resourceCount))
                .add("FormatFlags", N(x.formatFlags))
                .add("HasMovement", T(x.hasMovement))
                .add("Movement", N(x.movement))
                .add("Major", N(x.major))
                .add("Compat", N(x.compat))
                .add("Pad", "[" + N(x.pad[0]) + "," + N(x.pad[1]) + "," + N(x.pad[2]) + "]")
                .add("Label", S(x.label))
                .add("Marker", N(x.marker))
                .add("Build", N(x.build))
                .add("Zero1", N(x.zero1))
                .add("Major2", N(x.major2))
                .add("Zero2", N(x.zero2))
                .str();
        }
        string operator()(const WorldInfo& x) const {
            return Obj("WorldInfo")
                .add("Name", S(x.name))
                .add("Status", S(x.status))
                .add("Zeros", B(x.zeros))
                .add("Nonce", N(x.nonce))
                .add("Marker", N(x.marker))
                .add("Hub", S(x.hub))
                .add("Pad", N(x.pad))
                .add("Skin", S(x.skin))
                .add("Version", N(x.version))
                .add("CountA", N(x.countA))
                .add("CountB", N(x.countB))
                .add("MD5", S(x.md5))
                .add("Version2", N(x.version2))
                .str();
        }
        string operator()(const Metric37& x) const { return Obj("Metric37").add("A", N(x.a)).add("B", N(x.b)).str(); }
        string operator()(const IconSize& x) const {
            return Obj("IconSize").add("W", N(x.w)).add("H", N(x.h)).add("Pad", N(x.pad)).str();
        }
        string operator()(const CommandText& x) const { return Obj("CommandText").add("Text", S(x.text)).str(); }
        string operator()(const IdGone& x) const {
            return Obj("IdGone").add("Type", N(x.type)).add("ID", N(x.id)).str();
        }
        string operator()(const EmptyMapViewport& x) const {
            return Obj("EmptyMapViewport").add("Raw", B(x.raw)).str();
        }
        string operator()(const Bodyless& x) const { return Obj("Bodyless").add("Type", N(x.type)).str(); }
    };
    return std::visit(V{}, m);
}

// ====================================================================== 0x20 and the window state

bool decodeTurfGrid(const Bytes& b, size_t ncells, TurfGrid& out, string& err) {
    size_t p = 0, got = 0;
    while (got < ncells) {
        if (p + 4 > b.size()) return fail(err, "proto: turf grid cell stream underflow");
        uint32_t v = le32(&b[p]);
        p += 4;
        GridToken t;
        if (v == kRunMark) {
            if (p >= b.size()) return fail(err, "proto: turf grid run missing count");
            t.lit = false;
            t.run = b[p++];
            got += size_t(t.run) + 1;
        } else {
            t.id = v;
            got++;
        }
        out.tokens.push_back(t);
    }
    if (p + 2 > b.size()) return fail(err, "proto: turf grid bind count");
    size_t n = le16(&b[p]);
    p += 2;
    for (size_t i = 0; i < n; i++) {
        if (p + 8 > b.size()) return fail(err, "proto: turf bind");
        out.binds.push_back({le32(&b[p]), le32(&b[p + 4])});
        p += 8;
    }
    if (p != b.size()) return fail(err, "proto: turf grid trailing bytes");
    return true;
}
Bytes encodeTurfGrid(const TurfGrid& g) {
    Bytes b;
    putTokens(b, g.tokens);
    put16(b, uint16_t(g.binds.size()));
    for (const auto& t : g.binds) {
        put32(b, t.index);
        put32(b, t.appid);
    }
    return b;
}

bool MapView::setBounds(const Bytes& body) {
    if (body.size() < 8) return false;
    maxX = le16(&body[0]);
    maxY = le16(&body[2]);
    w = le16(&body[4]);
    h = le16(&body[6]);
    return true;
}

size_t MapView::footprint(uint16_t ox, uint16_t oy, bool full) const {
    int32_t x1, y1, x2, y2;
    if (full) {
        x1 = y1 = x2 = y2 = 0x7fff;
    } else {
        x1 = int16_t(uint16_t(originX - ox));
        y1 = int16_t(uint16_t(originY - oy));
        x2 = int16_t(uint16_t(uint16_t(x1) - 1 + w));
        y2 = int16_t(uint16_t(uint16_t(y1) - 1 + h));
    }
    size_t n = 0;
    for (int32_t y = 0; y < int32_t(h); y++)
        for (int32_t x = 0; x < int32_t(w); x++) {
            if (x >= x1 && x <= x2 && y >= y1 && y <= y2) continue;
            int32_t wx = int16_t(uint16_t(uint16_t(x) + ox)), wy = int16_t(uint16_t(uint16_t(y) + oy));
            if (wx < 0 || wy < 0 || wx >= int32_t(int16_t(maxX)) || wy >= int32_t(int16_t(maxY))) continue;
            n++;
        }
    return n;
}

void MapView::observe(const MapGrid& g) {
    bool full = g.type == 0x12 || g.type == 0x61 || g.z != z;
    pending = footprint(g.x0, g.y0, full);
    originX = g.x0;
    originY = g.y0;
    z = g.z;
    dirty = true;
}

Bytes gridPreambleBody20(size_t cells, const Bytes& trailer) {
    Bytes b;
    while (cells > 0) {
        size_t c = cells > 256 ? 256 : cells;
        put32(b, 0);
        if (c > 1) {
            put32(b, kRunMark);
            b.push_back(uint8_t(c - 2));
        }
        cells -= c;
    }
    b.insert(b.end(), trailer.begin(), trailer.end());
    return b;
}

Bytes encodePendingInputExpansionRequest() { return Bytes(9, 0); }

}  // namespace within::proto
