// When a grow-only GPU buffer should be rebuilt smaller: it has been over-sized for a sustained run of frames.
#pragma once
#include <cstdint>

namespace fugue::shell {
struct ShrinkGate {
    static constexpr uint64_t kFloor = 1u << 20;  // a buffer this small is never worth rebuilding
    static constexpr int kFrames = 600;           // sustained: consecutive preparations, not one quiet frame
    static constexpr uint64_t kSlack = 4;         // use below 1/4 of capacity counts as over-sized
    int quiet = 0;
    bool shrink(uint64_t capacity, uint64_t need) {
        if (capacity <= kFloor || need * kSlack > capacity) {
            quiet = 0;
            return false;
        }
        if (++quiet < kFrames) return false;
        quiet = 0;
        return true;
    }
};
}  // namespace fugue::shell
