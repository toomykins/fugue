#include "looks.h"
#include "session.h"

namespace robust {
namespace {

int count(BitReader& r) {
    int n = r.varI32();
    if (n < 0 || size_t(n) > r.left()) throw std::runtime_error("bad count in an appearance");
    return n;
}

using H = void (*)(BitReader&, Look&, Schema&);
#define P(name, ...) {name, [](BitReader& r, Look& l, [[maybe_unused]] Schema& s) { __VA_ARGS__; }}
const std::map<std::string_view, H> kHandlers = {
    P("Name", l.name = r.text()),
    P("Desc", (void)l; r.string()),
    P("Id", l.id = r.varU32()),
    P("Icon", l.icon = r.varI32()),
    P("IconState", l.iconState = r.string()),
    P("Direction", l.dir = r.u8()),
    P("DoesntInheritDirection", (void)r; l.inheritsDir = false),
    P("PixelOffset", l.pixelX = r.varI32(); l.pixelY = r.varI32()),
    P("PixelOffset2", l.pixelW = r.varI32(); l.pixelZ = r.varI32()),
    P("Color", for (uint8_t& c : l.color) c = r.u8()),
    P("Alpha", l.alpha = r.u8()),
    P("GlideSize", l.glide = r.f32()),
    P("Layer", l.layer = r.f32()),
    P("Plane", l.plane = r.varI32()),
    P("BlendMode", l.blend = r.u8()),
    P("AppearanceFlags", l.appearanceFlags = r.i32()),
    P("VisFlags", l.visFlags = r.u8()),
    P("Invisibility", l.invisibility = int8_t(r.u8())),
    P("Opacity", l.opacity = r.boolean()),
    P("Override", l.override = r.boolean()),
    P("RenderSource", l.renderSource = r.string()),
    P("RenderTarget", l.renderTarget = r.string()),
    P("MouseOpacity", l.mouseOpacity = r.u8()),
    P("ColorMatrix", for (int i = 0; i < 20; i++) l.matrix.push_back(r.f32())),
    P("Overlays", for (int n = count(r); n > 0; n--) l.overlays.push_back(r.varU32())),
    P("Underlays", for (int n = count(r); n > 0; n--) l.underlays.push_back(r.varU32())),
    P("VisContents", for (int n = count(r); n > 0; n--) l.visContents.push_back(r.i32())),
    P("Verbs", for (int n = count(r); n > 0; n--) l.verbs.push_back(r.varI32())),
    P("Transform", for (float& f : l.transform) f = r.f32()),
    P("Maptext", l.maptext = r.text()),
    P("MaptextSize", l.maptextW = r.varI32(); l.maptextH = r.varI32()),
    P("MaptextOffset", l.maptextX = r.varI32(); l.maptextY = r.varI32()),
    P("EnabledMouseEvents", l.mouseEvents = r.u8()),
    P("MouseDragPointer", l.dragPointer = r.varI32()),
    P("MouseDropZone", (void)r; l.dropZone = true),
    P("MouseOverPointer", l.overPointer = r.varI32()),
    P("MouseDropPointer", l.dropPointer = r.varI32()),
    P("Luminosity", l.luminosity = r.varI32()),
    P("VisTurfs",
      for (int n = count(r); n > 0; n--) {
          int x = r.varI32(), y = r.varI32(), z = r.varI32();
          l.visTurfs.push_back({x, y, z});
      }),
    P("Filters",
      for (int n = r.i32(); n > 0; n--) {
          std::string b = r.bytes(size_t(r.varI32()));
          Reader t{{reinterpret_cast<const uint8_t*>(b.data()), b.size()}};
          l.filters.push_back(s.readObject(t));
      }),
};
#undef P

}  // namespace

LookReader::LookReader(Universe& u, Schema& s) : schema_(s) {
    for (auto& [name, number] : u.enumValues("OpenDreamShared.Dream.IconAppearanceProperty")) {
        auto h = kHandlers.find(name);
        properties_[number] = {name, h == kHandlers.end() ? nullptr : h->second};
        if (name == "End") end_ = number;
    }
}

Look LookReader::one(BitReader& r) {
    Look l;
    for (;;) {
        int64_t p = r.u8();
        if (p == end_) return l;
        auto it = properties_.find(p);
        if (it == properties_.end())
            throw std::runtime_error("appearance property " + std::to_string(p) + " is not in the server's library");
        // Properties have no length, so nothing after an unknown one can be read.
        if (!it->second.read) throw std::runtime_error("unknown appearance property " + it->second.name);
        it->second.read(r, l, schema_);
    }
}

std::vector<Look> LookReader::read(std::string_view deflated) {
    std::string plain = inflateRaw(deflated);
    BitReader r(reinterpret_cast<const uint8_t*>(plain.data()), plain.size() * 8);
    std::vector<Look> out;
    for (int n = r.i32(); n > 0; n--) out.push_back(one(r));
    if (r.left() >= 8) throw std::runtime_error("appearances: " + std::to_string(r.left() / 8) + " bytes left over");
    return out;
}

}  // namespace robust
