// S2C::IconSize: world.icon_size. [width u16][height u16][flags u16]; "32x48" arrives as 32, 48.
#include "proto/registry.h"

namespace fugue::proto {

IconSize decodeIconSize(ByteSpan body) {
    Reader r(body);
    IconSize m;
    m.width = r.u16();
    m.height = r.u16();
    m.flags = r.u16();
    return m;
}

}  // namespace fugue::proto
