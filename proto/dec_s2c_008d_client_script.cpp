// S2C::ClientScript: client.script, the world's DM script text (<STYLE> sheets for output controls, macros).
#include "proto/registry.h"

namespace fugue::proto {

// [text\0]...: cstrings to the end of the body, joined; a .dms file arrives inlined. Empty when the world sets none.
Text decodeClientScript(ByteSpan body) {
    Text m;
    for (uint8_t c : body)
        if (c) m.text += char(c);
    return m;
}

}  // namespace fugue::proto
