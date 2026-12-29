// Pure gamepad mapping logic shared by the gamepad router (shell/gamepadrouter.h) and host tests.
// No Qt, no hardware: stick quantization with hysteresis, direction-set diffs and right-stick zoom repeat.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace fugue::shell::gamepad {

enum Direction : int {
    Up = 1,
    Down = 2,
    Left = 4,
    Right = 8,
};

struct Thresholds {
    double press = 0.45;    // deflection needed to enter a direction
    double release = 0.30;  // deflection below which an active direction releases (hysteresis)
};

struct DirectionChange {
    int direction = 0;
    bool pressed = false;
};

// Quantizes a stick reading (x positive right, y positive down) into direction bits. Each axis uses its own
// press/release hysteresis, so a diagonal presses both axes and a slightly off-centre stick does not chatter.
// `previous` is the bit set from the previous sample.
inline int quantizeStick(double x, double y, int previous, Thresholds t = {}) {
    auto axis = [t](double v, int negBit, int posBit, int prev) {
        if (v >= t.press) return posBit;
        if (v <= -t.press) return negBit;
        if ((prev & posBit) && v > t.release) return posBit;
        if ((prev & negBit) && v < -t.release) return negBit;
        return 0;
    };
    return axis(x, Left, Right, previous) | axis(y, Up, Down, previous);
}

// Total ordering of direction bits for stable iteration.
inline constexpr int kDirectionOrder[4] = {Up, Down, Left, Right};

// The press/release transitions between two direction sets. Releases are not guaranteed separate from presses;
// callers that route press/release events may want to emit releases first (as GamepadRouter does).
inline std::vector<DirectionChange> directionChanges(int before, int after) {
    std::vector<DirectionChange> out;
    for (int bit : kDirectionOrder) {
        const bool was = (before & bit) != 0;
        const bool now = (after & bit) != 0;
        if (was != now) out.push_back({bit, now});
    }
    return out;
}

// Right-stick vertical zoom repeater: one notch immediately on deflection past the press threshold, then one every
// `intervalMs` while held, with release hysteresis. Stick up (negative y) is +1 (wheel-up/zoom-in); stick down is -1.
struct ZoomRepeat {
    Thresholds thresholds;
    int64_t intervalMs = 250;
    int direction = 0;
    int64_t nextMs = 0;

    int update(double y, int64_t nowMs) {
        int want = 0;
        if (y <= -thresholds.press) {
            want = 1;
        } else if (y >= thresholds.press) {
            want = -1;
        } else if (direction == 1 && y < -thresholds.release) {
            want = 1;
        } else if (direction == -1 && y > thresholds.release) {
            want = -1;
        }
        if (want == 0) {
            direction = 0;
            return 0;
        }
        if (want != direction) {
            direction = want;
            nextMs = nowMs + intervalMs;
            return direction;
        }
        if (nowMs >= nextMs) {
            nextMs = nowMs + intervalMs;
            return direction;
        }
        return 0;
    }

    void reset() {
        direction = 0;
        nextMs = 0;
    }
};

}  // namespace fugue::shell::gamepad
