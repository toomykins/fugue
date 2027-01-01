#include "messages.h"
#include <cstdio>

namespace within::proto {
namespace {

using std::string;

bool fail(string& err, const char* m) {
    err = m;
    return false;
}

// ---- MouseRef ----
MouseRef decodeMouseRef(const uint8_t* b) {
    MouseRef r;
    r.kind = b[0];
    if (r.kind == kMouseRefTurf) {
        r.x = le16(b + 1);
        r.y = le16(b + 3);
    } else
        r.ref = le32(b + 1);
    return r;
}
void putMouseRef(Bytes& b, const MouseRef& r) {
    b.push_back(r.kind);
    if (r.kind == kMouseRefTurf) {
        put16(b, r.x);
        put16(b, r.y);
    } else
        put32(b, r.ref);
}

// advCstr: read a lenient cstring at pos, clamped; returns the string and the new position.
string advCstr(const Bytes& b, size_t& p) {
    if (p > b.size()) p = b.size();
    size_t n;
    string s = cstr(b.data() + p, b.size() - p, n);
    p += n;
    return s;
}

// ---- client -> server ----
bool decodeVerb(const Bytes& b, VerbInvoke& v, string& err) {
    if (b.size() < 10) return fail(err, "proto: short verb");
    v = {};
    v.verbId = le16(&b[2]);
    v.srcKind = b[4];
    v.srcRef = le32(&b[5]);
    size_t argc = b[9], p = 10;
    for (size_t i = 0; i < argc && p < b.size(); i++) {
        VerbArg a;
        a.tag = b[p++];
        switch (a.tag) {
            case 0x02:
            case 0x04: a.str = advCstr(b, p); break;  // 0x04: text taken as it is
            case 0x01:
                if (p + 4 <= b.size()) a.num = f32from(le32(&b[p]));
                p += 4;
                break;
            case 0x00:
                if (p < b.size()) a.kind = b[p];
                p++;
                if (p + 4 <= b.size()) a.ref = le32(&b[p]);
                p += 4;
                break;
            default: break;
        }
        v.args.push_back(std::move(a));
    }
    return true;
}

bool decodeClick(const Bytes& b, Click& c, string& err) {
    if (b.size() < 16) return fail(err, "proto: short click");
    c = {};
    c.sub = b[0];
    c.over = decodeMouseRef(&b[4]);
    // Three values follow the count at 9: the place is an atom, or on a row of the info panel a string.
    size_t p = 16;
    if (b[10] == 0x02) {
        p = 11;
        c.tab = advCstr(b, p);
    } else {
        c.loc = decodeMouseRef(&b[11]);
        if (c.loc.kind == kMouseRefTurf) {
            c.tileX = c.loc.x;
            c.tileY = c.loc.y;
        }
    }
    if (p < b.size() && b[p] == 0x02) {
        p++;
        c.control = advCstr(b, p);
    }
    if (p < b.size() && b[p] == 0x02) {
        p++;
        c.params = advCstr(b, p);
    }
    return true;
}

bool decodeMouseValues(const Bytes& b, size_t argc, size_t p, std::vector<MouseValue>& out, string& err) {
    for (size_t i = 0; i < argc; i++) {
        if (p >= b.size()) return fail(err, "proto: extended mouse command truncated");
        MouseValue v;
        v.tag = b[p++];
        switch (v.tag) {
            case 0x00:
                if (p + 5 > b.size()) return fail(err, "proto: short atom value");
                v.atom = decodeMouseRef(&b[p]);
                p += 5;
                break;
            case 0x01:
                if (p + 4 > b.size()) return fail(err, "proto: short number value");
                v.num = f32from(le32(&b[p]));
                p += 4;
                break;
            case 0x02: {
                size_t n;
                string s = cstr(b.data() + p, b.size() - p, n);
                if (n == 0 || p + n > b.size() || b[p + n - 1] != 0)
                    return fail(err, "proto: unterminated string value");
                v.str = std::move(s);
                p += n;
                break;
            }
            default: return fail(err, "proto: unknown value tag");
        }
        out.push_back(std::move(v));
    }
    if (p != b.size()) return fail(err, "proto: trailing bytes after mouse values");
    return true;
}

bool decodeMouseExt(const Bytes& b, MouseExt& m, string& err) {
    if (b.size() < 10) return fail(err, "proto: short extended mouse command");
    m = {};
    m.event = le16(&b[2]);
    return decodeMouseValues(b, b[9], 10, m.values, err);
}

bool decodeMouseHover(const Bytes& b, MouseHover& m, string& err) {
    if (b.size() < 10) return fail(err, "proto: short hover report");
    m = {};
    m.over = decodeMouseRef(&b[4]);
    return decodeMouseValues(b, b[9], 10, m.values, err);
}

bool decodeCommand(const Bytes& b, Msg& out, string& err) {
    if (b.empty()) return fail(err, "proto: empty 0x0002 command");
    switch (b[0]) {
        case 0x00:
            if (b.size() < 3) return fail(err, "proto: short move");
            out = Move{b[2]};
            return true;
        case 0x02: {
            VerbInvoke v;
            if (!decodeVerb(b, v, err)) return false;
            out = std::move(v);
            return true;
        }
        case kMouseSubClick:
        case kMouseSubDblClick:
        case kMouseSubUp:
        case kMouseSubDown: {
            Click c;
            if (!decodeClick(b, c, err)) return false;
            out = std::move(c);
            return true;
        }
        case kMouseSubExt: {
            MouseExt m;
            if (!decodeMouseExt(b, m, err)) return false;
            out = std::move(m);
            return true;
        }
        case kMouseSubHover: {
            MouseHover m;
            if (!decodeMouseHover(b, m, err)) return false;
            out = std::move(m);
            return true;
        }
    }
    return fail(err, "proto: unknown 0x0002 sub-command");
}

bool decodeAlertRequest(const Bytes& b, AlertRequest& r, string& err) {
    if (b.size() < 4) return fail(err, "proto: 0x92 alert body too short");
    r = {};
    r.id = le32(&b[0]);
    size_t p = 4, n;
    r.message = cstr(b.data() + p, b.size() - p, n);
    if (n == 0) return fail(err, "proto: 0x92 unterminated message");
    p += n;
    r.title = cstr(b.data() + p, b.size() - p, n);
    if (n == 0) return fail(err, "proto: 0x92 unterminated title");
    p += n;
    if (b.size() - p < 2) return fail(err, "proto: 0x92 truncated before the button count");
    size_t count = le16(&b[p]);
    p += 2;
    for (size_t i = 0; i < count; i++) {
        string s = cstr(b.data() + p, b.size() - p, n);
        if (n == 0) return fail(err, "proto: 0x92 unterminated button");
        p += n;
        r.buttons.push_back(std::move(s));
    }
    if (p != b.size()) return fail(err, "proto: 0x92 trailing bytes");
    return true;
}

bool decodeInputRequest(const Bytes& b, InputRequest& r, string& err) {
    r = {};
    size_t p = 0, n;
    string* dst[3] = {&r.title, &r.def, &r.message};
    for (auto* d : dst) {
        *d = cstr(b.data() + p, b.size() - p, n);
        if (n == 0) return fail(err, "proto: 0x62 unterminated string");
        p += n;
    }
    if (b.size() - p != 10) return fail(err, "proto: 0x62 tail is not 10 bytes");
    r.typeMask = le32(&b[p]);
    r.filter = b[p + 4];
    r.filterKind = b[p + 5];
    r.id = le32(&b[p + 6]);
    return true;
}

bool decodeInputReply(const Bytes& b, InputReply& r, string& err) {
    if (b.empty()) return fail(err, "proto: 0x62 reply is empty");
    r = {};
    r.kind = b[0];
    size_t p = 1;
    switch (r.kind) {
        case 0:
            if (b.size() < p + 5) return fail(err, "proto: 0x62 reply kind 0 is truncated");
            r.refKind = b[p++];
            r.ref = le32(&b[p]);
            p += 4;
            break;
        case 1:
            if (b.size() < p + 4) return fail(err, "proto: 0x62 reply kind 1 is truncated");
            r.num = f32from(le32(&b[p]));
            p += 4;
            break;
        case 2:
        case 4: {
            size_t n;
            r.text = cstr(b.data() + p, b.size() - p, n);
            if (n == 0) return fail(err, "proto: 0x62 reply has an unterminated string");
            p += n;
            break;
        }
        default: return fail(err, "proto: 0x62 reply kind out of range");
    }
    if (b.size() - p != 4) return fail(err, "proto: 0x62 reply id");
    r.id = le32(&b[p]);
    return true;
}

// ---- server -> client ----
bool decodeSound(const Bytes& b, Sound& out, string& err) {
    if (b.size() < 9) return fail(err, "proto: short sound");
    Sound s;
    s.resId = le32(&b[0]);
    s.repeat = b[4];
    s.wait = b[5];
    s.channel = b[6];
    s.volume = le16(&b[7]);
    if (b.size() < 10) {
        out = s;
        return true;
    }
    s.hasMarker = true;
    s.marker = b[9];
    auto unresolved = [&] {
        Sound u;
        u.resId = s.resId;
        u.repeat = s.repeat;
        u.wait = s.wait;
        u.channel = s.channel;
        u.volume = s.volume;
        u.hasMarker = true;
        u.marker = s.marker;
        u.unresolved.assign(b.begin() + 9, b.end());
        u.hasUnresolved = true;
        out = std::move(u);
        return true;
    };
    if (s.marker & ~(kSoundPanBlock | kSound3D | kSoundChannelOverride)) return unresolved();
    size_t p = 10;
    if (s.marker & kSoundPanBlock) {
        if (b.size() - p < 9) return unresolved();
        s.pan = le16(&b[p]);
        s.frequency = f32from(le32(&b[p + 2]));
        s.priority = b[p + 6];
        s.status = b[p + 7];
        s.environment = int8_t(b[p + 8]);
        p += 9;
    }
    if (s.marker & kSound3D) {
        if (b.size() - p < 16) return unresolved();
        s.x = f32from(le32(&b[p]));
        s.y = f32from(le32(&b[p + 4]));
        s.z = f32from(le32(&b[p + 8]));
        s.falloff = f32from(le32(&b[p + 12]));
        p += 16;
    }
    if (s.marker & kSoundChannelOverride) {
        if (b.size() - p < 2) return unresolved();
        s.channelWide = le16(&b[p]);
        p += 2;
    }
    if (p != b.size()) return unresolved();
    out = std::move(s);
    return true;
}

bool decodeVerbEntry(const Bytes& b, VerbEntry& e, string& err) {
    if (b.size() < 3) return fail(err, "proto: short verb entry");
    e = {};
    e.id = le16(&b[0]);
    size_t p = 2;
    e.name = advCstr(b, p);
    e.desc = advCstr(b, p);
    e.category = advCstr(b, p);
    if (p + 4 > b.size()) return fail(err, "proto: verb entry truncated");
    e.head = b[p];
    e.src = b[p + 1];
    e.flags = b[p + 2];
    p += 3;
    if (e.flags & 0x80) {
        if (p + 5 > b.size()) return fail(err, "proto: verb entry extended-flags truncated");
        e.flagsExt = le32(&b[p]);
        e.extByte = b[p + 4];
        p += 5;
    }
    if (p >= b.size()) return fail(err, "proto: verb entry missing argc");
    size_t argc = b[p++];
    for (size_t i = 0; i < argc && p + 6 <= b.size(); i++) {
        e.args.push_back({le32(&b[p]), b[p + 4], b[p + 5]});
        p += 6;
    }
    return true;
}

bool decodeBrowseRscBatch(const Bytes& b, BrowseRscBatch& out, string& err) {
    out = {};
    for (size_t p = 0; p < b.size();) {
        if (b.size() - p < 4) return fail(err, "proto: 0xfe record: short res id");
        string name;
        size_t q;
        if (!cstrz(b.data(), b.size(), p + 4, name, q)) return fail(err, "proto: 0xfe record name");
        out.records.push_back({le32(&b[p]), std::move(name)});
        p = q;
    }
    return true;
}

bool decodeImageOp(uint16_t typ, const Bytes& b, ImageOp& op, string& err) {
    if (b.size() < 9) return fail(err, "proto: short image op");
    op = {};
    op.op = typ;
    op.imageId = le32(&b[0]);
    op.appid = le32(&b[4]);
    op.locKind = b[8];
    if (op.locKind == 0x07 && b.size() >= 13)
        op.cell = le32(&b[9]);
    else if (op.locKind != 0x07 && b.size() >= 13)
        op.locRef = le32(&b[9]);
    if (b.size() >= 15) {
        size_t m = le16(&b[13]);
        if (b.size() < 15 + 5 * m) return fail(err, "proto: image op vis_contents");
        for (size_t i = 0; i < m; i++) op.visContents.push_back({b[15 + 5 * i], le32(&b[16 + 5 * i])});
    }
    return true;
}

}  // namespace

// ---------------------------------------------------------------- decode dispatch

bool decodeVerbExpansionReply(const Bytes& b, VerbExpansionReply& out) {
    if (b.size() < 2) return false;
    size_t count = le16(&b[0]), p = 2;
    out = {};
    for (size_t i = 0; i < count; i++) {
        size_t n;
        string s = cstr(b.data() + p, b.size() - p, n);
        if (n == 0) return false;
        out.choices.push_back(std::move(s));
        p += n;
    }
    return p == b.size();
}

bool decodeVerbExpansionRequest(const Bytes& b, VerbExpansionRequest& out) {
    constexpr size_t kMid = 10;
    if (b.size() < 1 + kMid + 1) return false;
    out = {};
    out.ordinal = b[0];
    size_t p = 1 + kMid;
    size_t count = b[p++];
    for (size_t i = 0; i < count; i++) {
        if (p >= b.size()) return false;
        uint8_t tag = b[p++];
        if (tag != 0x02) return false;
        size_t n;
        string s = cstr(b.data() + p, b.size() - p, n);
        if (n == 0) return false;
        out.priorArgs.push_back(std::move(s));
        p += n;
    }
    return p < b.size();
}

bool decode(Dir dir, uint16_t typ, const Bytes& b, Msg& out, string& err) {
    if (dir == Dir::ClientToServer) {
        if (typ == type::Command) return decodeCommand(b, out, err);
        if (typ == type::ResourceData) {
            if (b.size() >= 13) {
                out = ResourceRequest{le32(&b[0]), le32(&b[9])};
                return true;
            }
            if (b.size() >= 9) {
                out = ResourceRequest{le32(&b[0]), b[8]};
                return true;
            }
            return fail(err, "proto: short 0x9f request");
        }
        if (typ == 0x000b || typ == 0x000c || typ == 0x003d || typ == 0x0073) {
            AtomResync r;
            r.type = typ;
            for (size_t i = 0; i + 4 <= b.size(); i += 4) r.ids.push_back(le32(&b[i]));
            out = std::move(r);
            return true;
        }
        if (typ == 0x000d || typ == 0x0019) {
            SessionAck a;
            a.type = typ;
            if (b.size() >= 4)
                a.counter = le32(&b[0]);
            else if (b.size() >= 2)
                a.counter = le16(&b[0]);
            else if (b.size() >= 1)
                a.counter = b[0];
            out = a;
            return true;
        }
        if (typ == type::MeasureText) {
            if (b.size() != 8) return fail(err, "proto: 0xfc reply is not 8 bytes");
            out = MeasureTextReply{le16(&b[0]), le16(&b[2]), le32(&b[4])};
            return true;
        }
        if (typ == type::Winget) {
            string v;
            size_t p;
            if (!cstrz(b.data(), b.size(), 0, v, p)) return fail(err, "proto: 0xa9 reply value");
            if (b.size() - p != 4) return fail(err, "proto: 0xa9 reply reqid");
            out = WingetReply{std::move(v), le32(&b[p])};
            return true;
        }
        if (typ == type::AlertPrompt) {
            if (b.size() < 5) return fail(err, "proto: 0x92 reply too short");
            size_t n;
            string s = cstr(b.data() + 4, b.size() - 4, n);
            if (n == 0) return fail(err, "proto: 0x92 reply unterminated");
            if (4 + n != b.size()) return fail(err, "proto: 0x92 reply trailing bytes");
            out = AlertReply{le32(&b[0]), std::move(s)};
            return true;
        }
        if (typ == type::InputPrompt) {
            InputReply r;
            if (!decodeInputReply(b, r, err)) return false;
            out = std::move(r);
            return true;
        }
        if (typ == 0x006b) {
            if (b.size() < 3) return fail(err, "proto: stat tab select too short");
            StatTabSelect s;
            s.index = le16(&b[0]);
            s.token = b[2];
            size_t i = 3;
            while (i < b.size() && b[i] != 0) i++;
            s.name.assign(reinterpret_cast<const char*>(b.data() + 3), i - 3);
            out = std::move(s);
            return true;
        }
    }
    // The direction-blind arms (also reached by a client->server type none of the arms above claimed).
    switch (typ) {
        case type::Session: {
            if (b.size() < 2) return fail(err, "proto: short session");
            Session s;
            s.reason = le16(&b[0]);
            if (b.size() >= 6) s.requiredVersion = le32(&b[2]);
            out = s;
            return true;
        }
        case type::Pong:
            if (b.size() < 6) return fail(err, "proto: short pong");
            out = Pong{le16(&b[0]), le32(&b[2])};
            return true;
        case type::ResourceList: {
            if (b.size() % 5 != 0) return fail(err, "proto: 0x0e length not a multiple of 5");
            ResourceList l;
            for (size_t p = 0; p + 5 <= b.size(); p += 5) l.push_back({le32(&b[p]), b[p + 4]});
            out = std::move(l);
            return true;
        }
        case type::Text: {
            size_t n;
            string s = cstr(b.data(), b.size(), n);
            if (!s.empty() && s.back() == '\n') s.pop_back();
            out = TextOutput{std::move(s)};
            return true;
        }
        case type::Output: {
            size_t n;
            string v = cstr(b.data(), b.size(), n);
            if (!v.empty() && v.back() == '\n') v.pop_back();
            size_t m;
            string c = cstr(b.data() + n, b.size() - n, m);
            out = Output{std::move(v), std::move(c)};
            return true;
        }
        case type::Sound: {
            Sound s;
            if (!decodeSound(b, s, err)) return false;
            out = std::move(s);
            return true;
        }
        case type::VerbEntry: {
            VerbEntry e;
            if (!decodeVerbEntry(b, e, err)) return false;
            out = std::move(e);
            return true;
        }
        case type::RefBind:
            if (b.size() < 8) return fail(err, "proto: short 0x09");
            out = RefBind{le32(&b[0]), le32(&b[4])};
            return true;
        case type::Link: {
            size_t n;
            out = Link{cstr(b.data(), b.size(), n)};
            return true;
        }
        case type::Browse: {
            size_t n, m;
            string html = cstr(b.data(), b.size(), n);
            string params = cstr(b.data() + n, b.size() - n, m);
            bool close = n + m < b.size() && b[n + m] == 0x01;
            out = Browse{std::move(html), std::move(params), close};
            return true;
        }
        case type::Winset: {
            string c, p;
            size_t q, r;
            if (!cstrz(b.data(), b.size(), 0, c, q)) return fail(err, "proto: 0xa8 control");
            if (!cstrz(b.data(), b.size(), q, p, r)) return fail(err, "proto: 0xa8 props");
            if (r != b.size()) return fail(err, "proto: 0xa8 trailing bytes");
            out = Winset{std::move(c), std::move(p)};
            return true;
        }
        case type::Winget: {
            string c, p;
            size_t q, r;
            if (!cstrz(b.data(), b.size(), 0, c, q)) return fail(err, "proto: 0xa9 control");
            if (!cstrz(b.data(), b.size(), q, p, r)) return fail(err, "proto: 0xa9 prop");
            if (b.size() - r < 4) return fail(err, "proto: 0xa9 reqid");
            Winget w;
            w.control = std::move(c);
            w.prop = std::move(p);
            w.reqId = le32(&b[r]);
            r += 4;
            if (r < b.size()) {
                w.flag = b[r];
                w.hasFlag = true;
                r++;
            }
            if (r != b.size()) return fail(err, "proto: 0xa9 trailing bytes");
            out = std::move(w);
            return true;
        }
        case type::BrowseRsc: {
            BrowseRscBatch x;
            if (!decodeBrowseRscBatch(b, x, err)) return false;
            out = std::move(x);
            return true;
        }
        case type::SkinText: {
            SkinText s;
            if (b.empty()) {
                out = s;
                return true;
            }
            size_t p;
            if (!cstrz(b.data(), b.size(), 0, s.dmf, p)) return fail(err, "proto: 0xaf skin text");
            if (p < b.size()) {
                size_t q;
                if (!cstrz(b.data(), b.size(), p, s.hub, q)) return fail(err, "proto: 0xaf hub");
                s.hasHub = true;
                p = q;
            }
            if (p < b.size()) {
                if (b.size() - p < 2) return fail(err, "proto: 0xaf flags word");
                s.flags = le16(&b[p]);
                s.hasFlags = true;
                p += 2;
            }
            if (p != b.size()) return fail(err, "proto: 0xaf trailing bytes");
            out = std::move(s);
            return true;
        }
        case type::SkinRes: {
            if (b.size() < 4) return fail(err, "proto: short 0xef");
            string hub;
            size_t p;
            if (!cstrz(b.data(), b.size(), 4, hub, p)) return fail(err, "proto: 0xef hub");
            if (b.size() - p != 2) return fail(err, "proto: 0xef flags");
            out = SkinRes{le32(&b[0]), std::move(hub), le16(&b[p])};
            return true;
        }
        case type::ImageCreate:
        case type::ImageModify: {
            ImageOp op;
            if (!decodeImageOp(typ, b, op, err)) return false;
            out = std::move(op);
            return true;
        }
        case type::ImageDelete: {
            if (b.size() < 4 || b.size() % 4 != 0) return fail(err, "proto: 0x34 body is not a list of u32 ids");
            ImageOp op;
            op.op = 0x0034;
            op.imageId = le32(&b[0]);
            for (size_t i = 4; i < b.size(); i += 4) op.moreIds.push_back(le32(&b[i]));
            out = std::move(op);
            return true;
        }
        case type::Bounds: {
            if (b.size() < 14) return fail(err, "proto: short bounds");
            Bounds bd;
            bd.maxX = le16(&b[0]);
            bd.maxY = le16(&b[2]);
            bd.winW = le16(&b[4]);
            bd.winH = le16(&b[6]);
            bd.viewW = le16(&b[12]);
            bd.view = uint16_t(uint16_t(bd.viewW - 1) / 2);
            bd.viewH = b.size() >= 16 ? le16(&b[14]) : bd.viewW;
            if (b.size() >= 24) bd.rest.assign(b.begin() + 8, b.begin() + 24);
            out = std::move(bd);
            return true;
        }
        case type::Flick: {
            if (b.size() != 11 && b.size() != 7) return fail(err, "proto: 0xc7 body is not 7 or 11 bytes");
            Flick f;
            f.loc = {b[0], le32(&b[1]), le16(&b[5])};
            if (b.size() == 11) {
                f.appid = le32(&b[7]);
                f.hasAppid = true;
            }
            out = f;
            return true;
        }
        case type::MeasureText: {
            size_t n, m;
            string text = cstr(b.data(), b.size(), n);
            if (n == 0) return fail(err, "proto: 0xfc unterminated text");
            string style = cstr(b.data() + n, b.size() - n, m);
            size_t p = n + m;
            if (b.size() - p != 6) return fail(err, "proto: 0xfc tail is not 6 bytes");
            out = MeasureTextRequest{std::move(text), std::move(style), le16(&b[p]), le32(&b[p + 2])};
            return true;
        }
        case type::AlertPrompt: {
            AlertRequest r;
            if (!decodeAlertRequest(b, r, err)) return false;
            out = std::move(r);
            return true;
        }
        case type::InputPrompt: {
            InputRequest r;
            if (!decodeInputRequest(b, r, err)) return false;
            out = std::move(r);
            return true;
        }
        case type::Signal71:
            if (b.size() != 4) return fail(err, "proto: 0x71 body is not 4 bytes");
            out = Signal71{le32(&b[0])};
            return true;
    }
    if (dir == Dir::ServerToClient && isWorldType(typ)) {
        WorldMsg w;
        if (!decodeWorld(typ, b, w, err)) return false;
        out = std::move(w);
        return true;
    }
    return fail(err, "proto: no decoder");
}

// ---------------------------------------------------------------- encoders

Bytes encodeMove(const Move& m) { return {0x00, 0x00, m.dir, 0x00, 0x00, 0xff, 0xff, 0x00, 0x00, 0x00}; }

std::optional<Bytes> encodeVerb(const VerbInvoke& v) {
    Bytes b(10);
    b[0] = 0x02;
    b[2] = uint8_t(v.verbId);
    b[3] = uint8_t(v.verbId >> 8);
    b[4] = v.srcKind;
    for (int i = 0; i < 4; i++) b[5 + i] = uint8_t(v.srcRef >> (8 * i));
    b[9] = uint8_t(v.args.size());
    for (const auto& a : v.args) {
        b.push_back(a.tag);
        switch (a.tag) {
            case 0x02: putStr(b, a.str); break;
            case 0x01: put32(b, f32bits(a.num)); break;
            case 0x00:
                if (a.kind != kMouseRefObj && a.kind != kMouseRefMob && a.kind != kMouseRefTurf) return std::nullopt;
                b.push_back(a.kind);
                put32(b, a.ref);
                break;
        }
    }
    return b;
}

Bytes encodeClick(const Click& c) {
    uint8_t sub = c.sub ? c.sub : kMouseSubClick;
    MouseRef over = c.over, loc = c.loc;
    if (over == MouseRef{}) over = MouseRef{kMouseRefMob, 0, 0, 0};
    if (loc == MouseRef{}) loc = MouseRef{kMouseRefTurf, 0, c.tileX, c.tileY};
    Bytes b = {sub, 0x00, 0xff, 0xff};
    putMouseRef(b, over);
    b.push_back(0x03);
    if (c.tab) {
        b.push_back(0x02);
        putStr(b, *c.tab);
    } else {
        b.push_back(0x00);
        putMouseRef(b, loc);
    }
    b.push_back(0x02);
    putStr(b, c.control);
    b.push_back(0x02);
    putStr(b, c.params);
    return b;
}

static void putMouseValues(Bytes& b, const std::vector<MouseValue>& values) {
    b.push_back(uint8_t(values.size()));
    for (const auto& v : values) {
        b.push_back(v.tag);
        switch (v.tag) {
            case 0x00: putMouseRef(b, v.atom); break;
            case 0x01: put32(b, f32bits(v.num)); break;
            case 0x02: putStr(b, v.str); break;
        }
    }
}

Bytes encodeMouseExt(const MouseExt& m) {
    Bytes b = {kMouseSubExt, 0x00};
    put16(b, m.event);
    for (int x : {0x00, 0xff, 0xff, 0x00, 0x00}) b.push_back(uint8_t(x));
    putMouseValues(b, m.values);
    return b;
}

Bytes encodeMouseHover(const MouseHover& m) {
    Bytes b = {kMouseSubHover, 0x00, 0xff, 0xff};
    putMouseRef(b, m.over);
    putMouseValues(b, m.values);
    return b;
}

Bytes encodeResourceRequest(const ResourceRequest& r) {
    Bytes b;
    put32(b, r.resId);
    for (int i = 0; i < 4; i++) b.push_back(0xff);
    b.push_back(0);
    put32(b, r.nextPacket);
    return b;
}

Bytes encodeSession(const Session& s) {
    Bytes b;
    put16(b, s.reason);
    if (s.requiredVersion) put32(b, s.requiredVersion);
    return b;
}
Bytes encodePong(const Pong& p) {
    Bytes b;
    put16(b, p.msg);
    put32(b, p.value);
    return b;
}
Bytes encodeResourceList(const ResourceList& l) {
    Bytes b;
    for (const auto& e : l) {
        put32(b, e.id);
        b.push_back(e.type);
    }
    return b;
}
Bytes encodeText(const TextOutput& t) {
    Bytes b;
    putRaw(b, t.text);
    b.push_back('\n');
    b.push_back(0);
    return b;
}
Bytes encodeOutput(const Output& o) {
    Bytes b;
    putRaw(b, o.value);
    b.push_back('\n');
    b.push_back(0);
    putStr(b, o.control);
    return b;
}

Bytes encodeSound(const Sound& s) {
    Bytes b;
    put32(b, s.resId);
    b.push_back(s.repeat);
    b.push_back(s.wait);
    b.push_back(s.channel);
    put16(b, s.volume);
    if (s.hasUnresolved) {
        b.insert(b.end(), s.unresolved.begin(), s.unresolved.end());
        return b;
    }
    if (!s.hasMarker) return b;
    b.push_back(s.marker);
    if (s.marker & kSoundPanBlock) {
        put16(b, s.pan);
        put32(b, f32bits(s.frequency));
        b.push_back(s.priority);
        b.push_back(s.status);
        b.push_back(uint8_t(s.environment));
    }
    if (s.marker & kSound3D) {
        put32(b, f32bits(s.x));
        put32(b, f32bits(s.y));
        put32(b, f32bits(s.z));
        put32(b, f32bits(s.falloff));
    }
    if (s.marker & kSoundChannelOverride) put16(b, s.channelWide);
    return b;
}

Bytes encodeVerbEntry(const VerbEntry& e) {
    Bytes b;
    put16(b, e.id);
    putStr(b, e.name);
    putStr(b, e.desc);
    putStr(b, e.category);
    b.push_back(e.head);
    b.push_back(e.src);
    b.push_back(e.flags);
    if (e.flags & 0x80) {
        put32(b, e.flagsExt);
        b.push_back(e.extByte);
    }
    b.push_back(uint8_t(e.args.size()));
    for (const auto& a : e.args) {
        put32(b, a.typeMask);
        b.push_back(a.filter);
        b.push_back(a.filterKind);
    }
    return b;
}

Bytes encodeRefBind(const RefBind& r) {
    Bytes b;
    put32(b, r.ref);
    put32(b, r.appid);
    b.push_back(0);
    return b;
}

Bytes encodeAck09(uint32_t counter, const Bytes& tail) {
    Bytes b;
    put32(b, counter);
    if (tail.size() < 5) {
        for (int i = 0; i < 5; i++) b.push_back(0);
    } else
        b.insert(b.end(), tail.begin(), tail.end());
    return b;
}

Bytes encodeLink(const Link& l) {
    Bytes b;
    putStr(b, l.url);
    return b;
}
Bytes encodeBrowse(const Browse& x) {
    Bytes b;
    putStr(b, x.html);
    putStr(b, x.params);
    b.push_back(x.close ? 1 : 0);
    return b;
}
Bytes encodeWinset(const Winset& w) {
    Bytes b;
    putStr(b, w.control);
    putStr(b, w.props);
    return b;
}
Bytes encodeWinget(const Winget& w) {
    Bytes b;
    putStr(b, w.control);
    putStr(b, w.prop);
    put32(b, w.reqId);
    if (w.hasFlag) b.push_back(w.flag);
    return b;
}
Bytes encodeBrowseRscBatch(const BrowseRscBatch& x) {
    Bytes b;
    for (const auto& r : x.records) {
        put32(b, r.resId);
        putStr(b, r.name);
    }
    return b;
}
Bytes encodeSkinText(const SkinText& s) {
    Bytes b;
    if (s.dmf.empty() && !s.hasHub && !s.hasFlags) return b;
    putStr(b, s.dmf);
    if (s.hasHub) putStr(b, s.hub);
    if (s.hasFlags) put16(b, s.flags);
    return b;
}
Bytes encodeSkinRes(const SkinRes& s) {
    Bytes b;
    put32(b, s.resId);
    putStr(b, s.hub);
    put16(b, s.flags);
    return b;
}

Bytes encodeImageOp(const ImageOp& op) {
    Bytes b;
    if (op.op == 0x0034) {
        put32(b, op.imageId);
        for (uint32_t id : op.moreIds) put32(b, id);
        return b;
    }
    put32(b, op.imageId);
    put32(b, op.appid);
    b.push_back(op.locKind);
    put32(b, op.locKind == 0x07 ? op.cell : op.locRef);
    put16(b, uint16_t(op.visContents.size()));
    for (const auto& c : op.visContents) {
        b.push_back(c.type);
        put32(b, c.value);
    }
    return b;
}

Bytes encodeBounds(const Bounds& bd) {
    Bytes b(24, 0);
    auto p16 = [&](size_t i, uint16_t v) {
        b[i] = uint8_t(v);
        b[i + 1] = uint8_t(v >> 8);
    };
    p16(0, bd.maxX);
    p16(2, bd.maxY);
    uint16_t w = bd.winW, h = bd.winH;
    if (w == 0 || h == 0) {
        w = uint16_t(bd.maxX + bd.view);
        h = uint16_t(bd.maxY + bd.view);
    }
    p16(4, w);
    p16(6, h);
    if (bd.rest.size() == 16) {
        std::copy(bd.rest.begin(), bd.rest.end(), b.begin() + 8);
        return b;
    }
    p16(8, uint16_t(bd.maxX - 1));
    p16(10, uint16_t(bd.maxY - 1));
    p16(12, uint16_t(2 * bd.view + 1));
    p16(14, uint16_t(2 * bd.view + 1));
    p16(16, 2);
    p16(18, 2);
    p16(20, 2);
    p16(22, 2);
    return b;
}

Bytes encodeFlick(const Flick& f) {
    Bytes b;
    b.push_back(f.loc.kind);
    put32(b, f.loc.ref);
    put16(b, f.loc.aux);
    if (f.hasAppid) put32(b, f.appid);
    return b;
}

Bytes encodeMeasureTextRequest(const MeasureTextRequest& m) {
    Bytes b;
    putStr(b, m.text);
    putStr(b, m.style);
    put16(b, m.width);
    put32(b, m.id);
    return b;
}
Bytes encodeMeasureTextReply(const MeasureTextReply& r) {
    Bytes b;
    put16(b, r.width);
    put16(b, r.height);
    put32(b, r.id);
    return b;
}
Bytes encodeWingetReply(const WingetReply& r) {
    Bytes b;
    putStr(b, r.value);
    put32(b, r.reqId);
    return b;
}
Bytes encodeAlertRequest(const AlertRequest& r) {
    Bytes b;
    put32(b, r.id);
    putStr(b, r.message);
    putStr(b, r.title);
    put16(b, uint16_t(r.buttons.size()));
    for (const auto& s : r.buttons) putStr(b, s);
    return b;
}
Bytes encodeAlertReply(const AlertReply& r) {
    Bytes b;
    put32(b, r.id);
    putStr(b, r.answer);
    return b;
}
Bytes encodeInputRequest(const InputRequest& r) {
    Bytes b;
    putStr(b, r.title);
    putStr(b, r.def);
    putStr(b, r.message);
    put32(b, r.typeMask);
    b.push_back(r.filter);
    b.push_back(r.filterKind);
    put32(b, r.id);
    return b;
}
Bytes encodeInputReply(const InputReply& r) {
    Bytes b = {r.kind};
    switch (r.kind) {
        case 0:
            b.push_back(0);  // only decode keeps refKind
            put32(b, r.ref);
            break;
        case 1: put32(b, f32bits(r.num)); break;
        default: putStr(b, r.text); break;
    }
    put32(b, r.id);
    return b;
}
Bytes encodeSignal71(const Signal71& s) {
    Bytes b;
    put32(b, s.value);
    return b;
}
Bytes encodeVerbExpansionReply(const VerbExpansionReply& r) {
    Bytes b;
    put16(b, uint16_t(r.choices.size()));
    for (const auto& s : r.choices) putStr(b, s);
    return b;
}
Bytes encodeVerbExpansionRequest(const VerbExpansionRequest& r) {
    Bytes b;
    b.push_back(r.ordinal);
    for (int x : {0, 0, 0, 0, 0, 2, 0, 0, 0, 0}) b.push_back(uint8_t(x));
    b.push_back(uint8_t(r.priorArgs.size()));
    for (const auto& s : r.priorArgs) {
        b.push_back(0x02);
        putStr(b, s);
    }
    b.push_back(0x00);
    return b;
}

std::optional<Bytes> reencode(const Msg& m) {
    struct V {
        std::optional<Bytes> operator()(const Move& x) const { return encodeMove(x); }
        std::optional<Bytes> operator()(const VerbInvoke& x) const { return encodeVerb(x); }
        std::optional<Bytes> operator()(const Click& x) const { return encodeClick(x); }
        std::optional<Bytes> operator()(const MouseExt& x) const { return encodeMouseExt(x); }
        std::optional<Bytes> operator()(const MouseHover& x) const { return encodeMouseHover(x); }
        std::optional<Bytes> operator()(const ResourceRequest& x) const { return encodeResourceRequest(x); }
        std::optional<Bytes> operator()(const AtomResync&) const { return std::nullopt; }
        std::optional<Bytes> operator()(const SessionAck&) const { return std::nullopt; }
        std::optional<Bytes> operator()(const StatTabSelect&) const { return std::nullopt; }
        std::optional<Bytes> operator()(const MeasureTextReply& x) const { return encodeMeasureTextReply(x); }
        std::optional<Bytes> operator()(const WingetReply& x) const { return encodeWingetReply(x); }
        std::optional<Bytes> operator()(const AlertReply& x) const { return encodeAlertReply(x); }
        std::optional<Bytes> operator()(const InputReply& x) const { return encodeInputReply(x); }
        std::optional<Bytes> operator()(const Session& x) const { return encodeSession(x); }
        std::optional<Bytes> operator()(const Pong& x) const { return encodePong(x); }
        std::optional<Bytes> operator()(const ResourceList& x) const { return encodeResourceList(x); }
        std::optional<Bytes> operator()(const TextOutput& x) const { return encodeText(x); }
        std::optional<Bytes> operator()(const Output& x) const { return encodeOutput(x); }
        std::optional<Bytes> operator()(const Sound& x) const { return encodeSound(x); }
        std::optional<Bytes> operator()(const VerbEntry& x) const { return encodeVerbEntry(x); }
        std::optional<Bytes> operator()(const RefBind& x) const { return encodeRefBind(x); }
        std::optional<Bytes> operator()(const Link& x) const { return encodeLink(x); }
        std::optional<Bytes> operator()(const Browse& x) const { return encodeBrowse(x); }
        std::optional<Bytes> operator()(const Winset& x) const { return encodeWinset(x); }
        std::optional<Bytes> operator()(const Winget& x) const { return encodeWinget(x); }
        std::optional<Bytes> operator()(const BrowseRscBatch& x) const { return encodeBrowseRscBatch(x); }
        std::optional<Bytes> operator()(const SkinText& x) const { return encodeSkinText(x); }
        std::optional<Bytes> operator()(const SkinRes& x) const { return encodeSkinRes(x); }
        std::optional<Bytes> operator()(const ImageOp& x) const { return encodeImageOp(x); }
        std::optional<Bytes> operator()(const Bounds& x) const { return encodeBounds(x); }
        std::optional<Bytes> operator()(const Flick& x) const { return encodeFlick(x); }
        std::optional<Bytes> operator()(const MeasureTextRequest& x) const { return encodeMeasureTextRequest(x); }
        std::optional<Bytes> operator()(const AlertRequest& x) const { return encodeAlertRequest(x); }
        std::optional<Bytes> operator()(const InputRequest& x) const { return encodeInputRequest(x); }
        std::optional<Bytes> operator()(const Signal71& x) const { return encodeSignal71(x); }
        std::optional<Bytes> operator()(const WorldMsg& x) const { return encodeWorld(x); }
        std::optional<Bytes> operator()(const VerbExpansionReply& x) const { return encodeVerbExpansionReply(x); }
        std::optional<Bytes> operator()(const VerbExpansionRequest& x) const { return encodeVerbExpansionRequest(x); }
    };
    return std::visit(V{}, m);
}

// ---------------------------------------------------------------- canonical rendering

namespace {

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
template <class T, class F>
string list(const std::vector<T>& v, F f) {
    string s = "[";
    for (size_t i = 0; i < v.size(); i++) {
        if (i) s += ',';
        s += f(v[i]);
    }
    return s + "]";
}

string cMouseRef(const MouseRef& r) {
    return Obj("MouseRef").add("Kind", N(r.kind)).add("Ref", N(r.ref)).add("X", N(r.x)).add("Y", N(r.y)).str();
}

}  // namespace

string canon(const Msg& m) {
    struct V {
        string operator()(const Move& x) const { return Obj("Move").add("Dir", N(x.dir)).str(); }
        string operator()(const VerbInvoke& x) const {
            return Obj("VerbInvoke")
                .add("VerbID", N(x.verbId))
                .add("SrcKind", N(x.srcKind))
                .add("SrcRef", N(x.srcRef))
                .add("Args", list(x.args,
                                  [](const VerbArg& a) {
                                      return Obj("VerbArg")
                                          .add("Tag", N(a.tag))
                                          .add("Str", S(a.str))
                                          .add("Num", F(a.num))
                                          .add("Kind", N(a.kind))
                                          .add("Ref", N(a.ref))
                                          .str();
                                  }))
                .str();
        }
        string operator()(const Click& x) const {
            return Obj("Click")
                .add("Sub", N(x.sub))
                .add("Over", cMouseRef(x.over))
                .add("Loc", cMouseRef(x.loc))
                .add("TileX", N(x.tileX))
                .add("TileY", N(x.tileY))
                .add("Control", S(x.control))
                .add("Params", S(x.params))
                .str();
        }
        static string cMouseValue(const MouseValue& v) {
            return Obj("MouseValue")
                .add("Tag", N(v.tag))
                .add("Atom", cMouseRef(v.atom))
                .add("Num", F(v.num))
                .add("Str", S(v.str))
                .str();
        }
        string operator()(const MouseExt& x) const {
            return Obj("MouseExt").add("Event", N(x.event)).add("Values", list(x.values, cMouseValue)).str();
        }
        string operator()(const MouseHover& x) const {
            return Obj("MouseHover").add("Over", cMouseRef(x.over)).add("Values", list(x.values, cMouseValue)).str();
        }
        string operator()(const ResourceRequest& x) const {
            return Obj("ResourceRequest").add("ResID", N(x.resId)).add("NextPacket", N(x.nextPacket)).str();
        }
        string operator()(const AtomResync& x) const {
            return Obj("AtomResync")
                .add("Type", N(x.type))
                .add("IDs", list(x.ids, [](uint32_t v) { return N(v); }))
                .str();
        }
        string operator()(const SessionAck& x) const {
            return Obj("SessionAck").add("Type", N(x.type)).add("Counter", N(x.counter)).str();
        }
        string operator()(const MeasureTextReply& x) const {
            return Obj("MeasureTextReply").add("Width", N(x.width)).add("Height", N(x.height)).add("ID", N(x.id)).str();
        }
        string operator()(const WingetReply& x) const {
            return Obj("WingetReply").add("Value", S(x.value)).add("ReqID", N(x.reqId)).str();
        }
        string operator()(const AlertReply& x) const {
            return Obj("AlertReply").add("ID", N(x.id)).add("Answer", S(x.answer)).str();
        }
        string operator()(const InputReply& x) const {
            return Obj("InputReply")
                .add("Kind", N(x.kind))
                .add("Text", S(x.text))
                .add("Num", F(x.num))
                .add("Ref", N(x.ref))
                .add("ID", N(x.id))
                .str();
        }
        string operator()(const StatTabSelect& x) const {
            return Obj("StatTabSelect").add("Index", N(x.index)).add("Token", N(x.token)).add("Name", S(x.name)).str();
        }
        string operator()(const Session& x) const {
            return Obj("Session").add("Reason", N(x.reason)).add("RequiredVersion", N(x.requiredVersion)).str();
        }
        string operator()(const Pong& x) const {
            return Obj("Pong").add("Msg", N(x.msg)).add("Value", N(x.value)).str();
        }
        string operator()(const ResourceList& x) const {
            return list(x, [](const ResourceEntry& e) {
                return Obj("ResourceEntry").add("ID", N(e.id)).add("Type", N(e.type)).str();
            });
        }
        string operator()(const TextOutput& x) const { return Obj("TextOutput").add("Text", S(x.text)).str(); }
        string operator()(const Output& x) const {
            return Obj("Output").add("Value", S(x.value)).add("Control", S(x.control)).str();
        }
        string operator()(const Sound& x) const {
            return Obj("Sound")
                .add("ResID", N(x.resId))
                .add("Repeat", N(x.repeat))
                .add("Wait", N(x.wait))
                .add("Channel", N(x.channel))
                .add("Volume", N(x.volume))
                .add("HasMarker", T(x.hasMarker))
                .add("Marker", N(x.marker))
                .add("Pan", N(x.pan))
                .add("Frequency", F(x.frequency))
                .add("Priority", N(x.priority))
                .add("Status", N(x.status))
                .add("Environment", Z(x.environment))
                .add("X", F(x.x))
                .add("Y", F(x.y))
                .add("Z", F(x.z))
                .add("Falloff", F(x.falloff))
                .add("ChannelWide", N(x.channelWide))
                .add("Unresolved", B(x.unresolved))
                .str();
        }
        string operator()(const VerbEntry& x) const {
            return Obj("VerbEntry")
                .add("ID", N(x.id))
                .add("Name", S(x.name))
                .add("Desc", S(x.desc))
                .add("Category", S(x.category))
                .add("Head", N(x.head))
                .add("Src", N(x.src))
                .add("Flags", N(x.flags))
                .add("FlagsExt", N(x.flagsExt))
                .add("ExtByte", N(x.extByte))
                .add("Args", list(x.args,
                                  [](const VerbArgSpec& a) {
                                      return Obj("VerbArgSpec")
                                          .add("TypeMask", N(a.typeMask))
                                          .add("Filter", N(a.filter))
                                          .add("FilterKind", N(a.filterKind))
                                          .str();
                                  }))
                .str();
        }
        string operator()(const RefBind& x) const {
            return Obj("RefBind").add("Ref", N(x.ref)).add("Appid", N(x.appid)).str();
        }
        string operator()(const Link& x) const { return Obj("Link").add("URL", S(x.url)).str(); }
        string operator()(const Browse& x) const {
            return Obj("Browse").add("HTML", S(x.html)).add("Params", S(x.params)).add("Close", T(x.close)).str();
        }
        string operator()(const Winset& x) const {
            return Obj("Winset").add("Control", S(x.control)).add("Props", S(x.props)).str();
        }
        string operator()(const Winget& x) const {
            return Obj("Winget")
                .add("Control", S(x.control))
                .add("Prop", S(x.prop))
                .add("ReqID", N(x.reqId))
                .add("Flag", N(x.flag))
                .add("HasFlag", T(x.hasFlag))
                .str();
        }
        string operator()(const BrowseRscBatch& x) const {
            return Obj("BrowseRscBatch")
                .add("Records", list(x.records,
                                     [](const BrowseRsc& r) {
                                         return Obj("BrowseRsc").add("ResID", N(r.resId)).add("Name", S(r.name)).str();
                                     }))
                .str();
        }
        string operator()(const SkinText& x) const {
            return Obj("SkinText")
                .add("DMF", S(x.dmf))
                .add("Hub", S(x.hub))
                .add("HasHub", T(x.hasHub))
                .add("Flags", N(x.flags))
                .add("HasFlags", T(x.hasFlags))
                .str();
        }
        string operator()(const SkinRes& x) const {
            return Obj("SkinRes").add("ResID", N(x.resId)).add("Hub", S(x.hub)).add("Flags", N(x.flags)).str();
        }
        string operator()(const ImageOp& x) const {
            return Obj("ImageOp")
                .add("Op", N(x.op))
                .add("ImageID", N(x.imageId))
                .add("Appid", N(x.appid))
                .add("LocKind", N(x.locKind))
                .add("Cell", N(x.cell))
                .add("LocRef", N(x.locRef))
                .add("VisContents",
                     list(x.visContents,
                          [](const DMValue& v) {
                              return Obj("DMValue").add("Type", N(v.type)).add("Value", N(v.value)).str();
                          }))
                .add("MoreIDs", list(x.moreIds, [](uint32_t v) { return N(v); }))
                .str();
        }
        string operator()(const Bounds& x) const {
            return Obj("Bounds")
                .add("MaxX", N(x.maxX))
                .add("MaxY", N(x.maxY))
                .add("WinW", N(x.winW))
                .add("WinH", N(x.winH))
                .add("View", N(x.view))
                .add("ViewW", N(x.viewW))
                .add("ViewH", N(x.viewH))
                .add("Rest", B(x.rest))
                .str();
        }
        string operator()(const Flick& x) const {
            return Obj("Flick")
                .add("Loc",
                     Obj("AtomLoc").add("Kind", N(x.loc.kind)).add("Ref", N(x.loc.ref)).add("Aux", N(x.loc.aux)).str())
                .add("Appid", N(x.appid))
                .add("HasAppid", T(x.hasAppid))
                .str();
        }
        string operator()(const MeasureTextRequest& x) const {
            return Obj("MeasureTextRequest")
                .add("Text", S(x.text))
                .add("Style", S(x.style))
                .add("Width", N(x.width))
                .add("ID", N(x.id))
                .str();
        }
        string operator()(const AlertRequest& x) const {
            return Obj("AlertRequest")
                .add("ID", N(x.id))
                .add("Message", S(x.message))
                .add("Title", S(x.title))
                .add("Buttons", list(x.buttons, [](const string& s) { return S(s); }))
                .str();
        }
        string operator()(const InputRequest& x) const {
            return Obj("InputRequest")
                .add("Title", S(x.title))
                .add("Default", S(x.def))
                .add("Message", S(x.message))
                .add("TypeMask", N(x.typeMask))
                .add("Filter", N(x.filter))
                .add("FilterKind", N(x.filterKind))
                .add("ID", N(x.id))
                .str();
        }
        string operator()(const Signal71& x) const { return Obj("Signal71").add("Value", N(x.value)).str(); }
        string operator()(const WorldMsg& x) const { return canonWorld(x); }
        string operator()(const VerbExpansionReply& x) const {
            return Obj("VerbExpansionReply")
                .add("Choices", list(x.choices, [](const string& s) { return S(s); }))
                .str();
        }
        string operator()(const VerbExpansionRequest& x) const {
            return Obj("VerbExpansionRequest")
                .add("Ordinal", N(x.ordinal))
                .add("PriorArgs", list(x.priorArgs, [](const string& s) { return S(s); }))
                .str();
        }
    };
    return std::visit(V{}, m);
}

}  // namespace within::proto
