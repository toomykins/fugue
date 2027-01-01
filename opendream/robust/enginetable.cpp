// fugue_engine_table <folder with an engine version's libraries> <file to write, engines/<version>.bin>
#include "clr.h"
#include "engines.h"
#include <cstdio>
#include <fstream>

int main(int argc, char** argv) try {
    if (argc != 3) return std::fprintf(stderr, "usage: fugue_engine_table <folder> <file>\n"), 2;
    robust::Universe u;
    std::vector<std::string> parts;
    for (const char* lib : {"Robust.Shared", "Robust.Shared.Maths", "SpaceWizards.NetSerializer"}) {
        u.load(std::string(argv[1]) + "/" + lib + ".dll");
        parts.push_back(u.bare(parts.size()));
    }
    const std::string packed = robust::packEngine(parts);
    std::ofstream(argv[2], std::ios::binary) << packed;
    std::printf("%s: %zu bytes\n", argv[2], packed.size());
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
