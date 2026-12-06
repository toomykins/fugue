// skin/scriptmacros.h - the `macro` blocks of a client.script (DM Script), as a macro set.
//
// The DM Reference "macros (client script)": a `macro` line opens a block of indented entries, each a key spec in the
// skin's format followed by `return "command"`, either on the same line or in an indented body that may also hold
// `set name = ...` lines (ignored here). The returned string is run as typed commands; `\n` separates several, and a
// trailing `\...` asks for the command to be put in the input bar for editing instead (kept in the command as the
// literal suffix kScriptEditSuffix). A return that is not a quoted string runs the rest of the line as written.
// `<tag>...</tag>` blocks and // and /* */ comments are not part of any macro.
#pragma once
#include <string>
#include <string_view>

#include "skin/macro.h"

namespace fugue::skin {

inline constexpr std::string_view kScriptEditSuffix = "\\...";

MacroSet parseScriptMacros(std::string_view script);

}  // namespace fugue::skin
