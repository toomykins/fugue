#include "engines.h"
#include <stdexcept>
#include <zstd.h>

namespace robust {

// Made by CMake from engines/*.bin, and ended by an entry without a name.
struct Engine {
    const char* version;
    const char *begin, *end;
};
extern const Engine kEngines[];

std::vector<std::string> knownEngines() {
    std::vector<std::string> out;
    for (const Engine* e = kEngines; e->version; e++) out.push_back(e->version);
    return out;
}

void loadEngine(Universe& u, const std::string& version) {
    for (const Engine* e = kEngines; e->version; e++) {
        if (version != e->version) continue;
        for (std::string& a : unpackEngine({e->begin, size_t(e->end - e->begin)})) u.add(std::move(a));
        return;
    }
    throw std::runtime_error("engine " + version + " is not known here");
}

std::string packEngine(const std::vector<std::string>& assemblies) {
    std::string all;
    for (const std::string& a : assemblies) {
        for (int i = 0; i < 4; i++) all += char(a.size() >> (8 * i));
        all += a;
    }
    std::string out(ZSTD_compressBound(all.size()), 0);
    const size_t n = ZSTD_compress(out.data(), out.size(), all.data(), all.size(), 19);
    if (ZSTD_isError(n)) throw std::runtime_error("cannot compress");
    out.resize(n);
    return out;
}

std::vector<std::string> unpackEngine(std::string_view packed) {
    const auto size = ZSTD_getFrameContentSize(packed.data(), packed.size());
    if (size > 64 << 20) throw std::runtime_error("a damaged engine table");
    std::string all(size, 0);
    if (ZSTD_decompress(all.data(), all.size(), packed.data(), packed.size()) != size)
        throw std::runtime_error("a damaged engine table");
    std::vector<std::string> out;
    for (size_t at = 0; at + 4 <= all.size();) {
        size_t n = 0;
        for (int i = 0; i < 4; i++) n |= size_t(uint8_t(all[at + size_t(i)])) << (8 * i);
        if (n > all.size() - at - 4) throw std::runtime_error("a damaged engine table");
        out.push_back(all.substr(at + 4, n));
        at += 4 + n;
    }
    return out;
}

}  // namespace robust
