// The types of each engine version that Fugue knows, made by fugue_engine_table from that version's own libraries.
#pragma once
#include "clr.h"
#include <string>
#include <vector>

namespace robust {

std::vector<std::string> knownEngines();
void loadEngine(Universe& u, const std::string& version);  // throws std::runtime_error

// Three bare assemblies in one compressed file, and back.
std::string packEngine(const std::vector<std::string>& assemblies);
std::vector<std::string> unpackEngine(std::string_view packed);

}  // namespace robust
