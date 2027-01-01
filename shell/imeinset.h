// Soft-keyboard inset math for Android (pure, host-testable, no Qt).
//
// Units (Qt 6.11 qandroidinputcontext.cpp): QAndroidInputContext::keyboardRect() returns
// QtAndroidInput::softwareKeyboardRect(), the rectangle Java reported through keyboardGeometryChanged, in raw NATIVE
// pixels with no QHighDpi conversion. QInputMethod::keyboardRectangle() hands that out unchanged, so it must be divided by
// the window's devicePixelRatioF() (which already includes any QT_SCALE_FACTOR) before it is compared with Qt's logical
// window coordinates. The Java signals (WindowInsets.Type.ime(), visible-frame comparison) are native px too.
#pragma once
#include <algorithm>
#include <cmath>

namespace fugue::shell::imeinset {

struct RectF {
    double x = 0, y = 0, w = 0, h = 0;
    double bottom() const { return y + h; }
};

inline double safeDpr(double dpr) { return dpr > 0.0 ? dpr : 1.0; }

inline RectF nativeToLogical(const RectF& r, double dpr) {
    const double d = safeDpr(dpr);
    return {r.x / d, r.y / d, r.w / d, r.h / d};
}

// The inset (logical px) a keyboard rectangle in NATIVE px puts on the bottom of a window whose top is at windowTop
// (logical screen coordinates) and which is windowH tall. A hidden keyboard, an empty rectangle and a floating keyboard
// (its bottom edge clearly above the window's bottom) give 0; a docked or partial-height keyboard gives the covered
// height, capped to maxFraction of the window so the client can never vanish.
inline int insetFromKeyboardRect(bool visible, const RectF& nativeRect, double dpr, double windowTop, double windowH,
                                 double maxFraction = 0.75, double dockedSlack = 6.0) {
    if (!visible || nativeRect.h <= 0.0 || windowH <= 0.0) return 0;
    const RectF kb = nativeToLogical(nativeRect, dpr);
    const double windowBottom = windowTop + windowH;
    if (kb.bottom() < windowBottom - dockedSlack) return 0;  // floating: it does not cover the bottom edge
    const double covered = windowBottom - std::max(kb.y, windowTop);
    return int(std::lround(std::clamp(covered, 0.0, windowH * maxFraction)));
}

// The inset from a native-px bottom inset (WindowInsets.Type.ime().bottom, or the visible-frame difference).
inline int insetFromNativeBottom(int nativePx, bool visible, double dpr, double windowH, double maxFraction = 0.75) {
    if (!visible || nativePx <= 0 || windowH <= 0.0) return 0;
    return int(std::lround(std::clamp(nativePx / safeDpr(dpr), 0.0, windowH * maxFraction)));
}

// Two signals for the same keyboard (Java insets/layout and Qt): they agree when both work, and the larger wins when one
// is late or missing.
inline int combine(int a, int b) { return std::max(a, b); }

// Debounce hysteresis: an inset that moves by only a dp or two (animation rounding, a second signal for the same
// keyboard) is not re-applied, so a relayout never feeds back into another one.
inline bool worthApplying(int current, int next, int slack = 2) { return std::abs(next - current) > slack || (next == 0) != (current == 0); }

}  // namespace fugue::shell::imeinset