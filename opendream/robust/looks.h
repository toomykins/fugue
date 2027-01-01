// OpenDream's appearances. The numbers of their properties come from the server's own library, by name.
#pragma once
#include <optional>
#include "bits.h"
#include "schema.h"

namespace robust {

// What a server does not send is as MutableAppearance has it at first. Its layer and plane are those of who wears it.
struct Look {
    uint32_t id = 0;
    std::string name, iconState, renderSource, renderTarget, maptext;
    std::optional<int> icon;  // any number may name a file
    int dir = 2, plane = -32767, invisibility = 0, luminosity = 0;
    int pixelX = 0, pixelY = 0, pixelW = 0, pixelZ = 0;
    int maptextW = 32, maptextH = 32, maptextX = 0, maptextY = 0;
    int appearanceFlags = 0, visFlags = 0, blend = 0, mouseOpacity = 1, mouseEvents = 0;
    int dragPointer = 0, overPointer = 0, dropPointer = 0;
    bool inheritsDir = true, opacity = false, override = false, dropZone = false;
    uint8_t color[4] = {255, 255, 255, 255}, alpha = 255;
    float glide = 8, layer = -1;
    std::vector<float> matrix;  // 5 rows of 4
    std::array<float, 6> transform{1, 0, 0, 1, 0, 0};
    std::vector<uint32_t> overlays, underlays;
    std::vector<int> visContents, verbs;
    std::vector<std::array<int, 3>> visTurfs;  // vg's fork has turfs in a vis_contents
    bool holds() const { return !visContents.empty() || !visTurfs.empty(); }
    std::vector<Value> filters;
};

class LookReader {
public:
    LookReader(Universe& u, Schema& s);
    // The appearances in a deflated block, as MsgAllAppearances and NewAppearancesEvent carry them.
    std::vector<Look> read(std::string_view deflated);

private:
    Look one(BitReader& r);
    using Handler = void (*)(BitReader&, Look&, Schema&);
    struct Property {
        std::string name;
        Handler read = nullptr;
    };
    std::map<int64_t, Property> properties_;
    int64_t end_ = -1;
    Schema& schema_;
};

}  // namespace robust
