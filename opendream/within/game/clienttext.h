#pragma once
#include <string>

namespace within::game {

// A kind-2 input() answer and a verb's text argument are DM-escaped: string escapes and text macros are
// parsed out of them. A kind-4 answer is taken verbatim.
std::string dmUnescapeClientText(const std::string& s);
// An input() default goes to the client as DM-escaped text, each text macro written back as its word.
std::string dmEscapeDefault(const std::string& s);

}  // namespace within::game
