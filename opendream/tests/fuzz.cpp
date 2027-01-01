// opendream_fuzz: a server's library is a stranger's file. Damages one in many ways and reads it as the bridge would; to be
// refused is a good outcome, and so is no complaint, while a crash ends the program. The same cases every time.
//
// With opendream/ by itself this is robust_fuzz <library> [cases] [seed], for a longer run, best with the sanitizers:
//   cmake -S opendream -B out -DCMAKE_CXX_FLAGS=-fsanitize=address,undefined && cmake --build out --target robust_fuzz
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <random>

#include "engines.h"
#include "schema.h"

namespace {

// How many of the usual cases are refused. A check that is gone often shows only in this number: without the sanitizers
// not every read beyond the end is a crash. After a change that is meant to refuse more or less it is to be put right.
constexpr int kCases = 400, kRefused = 294;

void read(std::string library) {
    robust::Universe u;
    robust::loadEngine(u, robust::knownEngines().at(0));
    u.add(std::move(library));
    const robust::Schema s(u);
    if (s.hash().size() != 64) throw std::logic_error("no hash");
    u.enumValues("OpenDreamShared.Dream.DreamValueType");
}

std::string damaged(const std::string& good, std::mt19937& random) {
    const auto below = [&](size_t n) { return size_t(random()) % n; };
    // Most of a library is code, so half of the damage goes to its metadata
    const size_t meta = good.find("BSJB");
    std::string bad = good;
    for (size_t n = size_t(1) << below(8); n > 0; n--) {
        const size_t from = below(2) ? meta : 0;
        const size_t at = from + below(below(2) ? bad.size() - from : 2048);
        const size_t how = below(6), other = below(bad.size());
        if (at < bad.size()) bad[at] = how < 4 ? char(random()) : how == 4 ? '\xFF' : bad[other];
    }
    if (below(8) == 0) bad.resize(below(bad.size()));
    return bad;
}

}  // namespace

#ifdef FUGUE_TEST_ENTRY
int FUGUE_TEST_ENTRY(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
#ifdef FUGUE_OD_LIBRARY
    const char* path = argc > 1 ? argv[1] : FUGUE_OD_LIBRARY "/OpenDreamShared.dll";
#else
    if (argc < 2) return std::fprintf(stderr, "usage: robust_fuzz <library> [cases] [seed]\n"), 2;
    const char* path = argv[1];
#endif
    const int cases = argc > 2 ? std::atoi(argv[2]) : kCases;
    std::mt19937 random(argc > 3 ? unsigned(std::atoi(argv[3])) : 1);
    std::ifstream f(path, std::ios::binary);
    const std::string good(std::istreambuf_iterator<char>(f), {});
    try {
        if (good.find("BSJB") == good.npos) throw std::runtime_error("not a library");
        read(good);
    } catch (const std::exception& e) { return std::printf("FAIL %s, undamaged: %s\n", path, e.what()), 1; }

    int refused = 0;
    std::map<std::string, int> why;
    double slowest = 0;
    for (int i = 0; i < cases; i++) {
        std::string bad = damaged(good, random);
        const auto from = std::chrono::steady_clock::now();
        try {
            read(std::move(bad));
        } catch (const std::exception& e) {
            refused++;
            const std::string text = e.what();
            why[text.starts_with("metadata: ") || text.starts_with("not ") ? text : "other"]++;
        }
        slowest = std::max(slowest, std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count());
    }
    for (const auto& [text, n] : why) std::printf("%6d %s\n", n, text.c_str());
    std::printf("%d damaged libraries, %d refused\nthe slowest took %.2f s\n", cases, refused, slowest);
    if (argc == 1 && refused != kRefused) return std::printf("FAIL not the %d of before\n", kRefused), 1;
    return std::puts("PASS"), 0;
}
