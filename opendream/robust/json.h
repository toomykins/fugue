// Just enough JSON for the answers of the account service and of game servers.
#pragma once
#include <string>
#include <string_view>

namespace robust {

std::string jsonQuoted(std::string_view s);
// The value at a path of names such as "build/engine_version": a string's text, else the word or number as written. The
// first of a list stands for the list. Empty if there is none.
std::string jsonField(const std::string& json, std::string_view path);

}  // namespace robust
