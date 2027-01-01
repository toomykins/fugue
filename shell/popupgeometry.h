// Pure geometry for Android browser popup sheets (host-testable, no Qt).
//
// Units: browse() size=/pos= are used by desktop Fugue as LOGICAL pixels (shell/browsehost.cpp open(): w->resize(W,H)).
// On Android a logical pixel is a dp. vg/NanoUI multiply their sizes by the client's reported `dpi`, so Android reports
// kAndroidReportedDpi (1): a requested size then already is in dp and is never divided by anything here. A page's own
// `winset size=` (device px) is divided by the window's DPR once in BrowseHost::applyWinset, as on desktop.
//
// A sheet is: header (title, drag handle, resize grip, close button) + content (the WebView). No footer: screen height is scarce.
#pragma once
#include <algorithm>
#include <cmath>

namespace fugue::shell::popupgeometry {

// The `dpi` Android publishes to winget(client, "dpi"). Qt's Android logicalDotsPerInch is density * 72 (2.4375 at
// density 3.25), which made vg multiply every popup size by 2-3x for a client whose logical pixels are already dp.
constexpr double kAndroidReportedDpi = 1.0;

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct Size {
    int w = 0;
    int h = 0;
};

struct Params {
    Rect client;             // skin client area in the anchor window's logical coordinates
    int header = 44;         // sheet header height (also the close button target)
    int margin = 8;          // kept between a sheet and the client edges
    int minContentW = 200;   // never shrink below this (unless the client itself is smaller)
    int minContentH = 150;
};

struct Geometry {
    Rect sheet;              // total sheet rect, anchor coordinates
    Rect content;            // content rect, sheet-local coordinates
    int desiredContentW = 0; // the size that was asked for (before fitting)
    int desiredContentH = 0;
};

inline int chrome(const Params& p) { return std::max(0, p.header); }
inline int availW(const Params& p) { return std::max(1, p.client.w - 2 * std::max(0, p.margin)); }
inline int availH(const Params& p) { return std::max(1, p.client.h - 2 * std::max(0, p.margin) - chrome(p)); }
inline int minW(const Params& p) { return std::min(p.minContentW, availW(p)); }
inline int minH(const Params& p) { return std::min(p.minContentH, availH(p)); }

// The requested size when it fits; otherwise scaled down uniformly (aspect ratio preserved), never below the minimum.
inline Size fitOriginal(int reqW, int reqH, const Params& p) {
    const int w = std::max(1, reqW);
    const int h = std::max(1, reqH);
    const double s = std::min({1.0, double(availW(p)) / w, double(availH(p)) / h});
    Size out{std::max(1, int(std::lround(w * s))), std::max(1, int(std::lround(h * s)))};
    out.w = std::min(std::max(out.w, minW(p)), availW(p));
    out.h = std::min(std::max(out.h, minH(p)), availH(p));
    return out;
}

// A size the user chose: each dimension is only bounded by the minimum and the client (no aspect constraint).
inline Size clampUser(int w, int h, const Params& p) {
    return {std::min(std::max(w, minW(p)), availW(p)), std::min(std::max(h, minH(p)), availH(p))};
}

// A user resize from a sheet whose top-left is (x, y): the content may not run past the client's right/bottom margin.
inline Size clampUserResize(int x, int y, int w, int h, const Params& p) {
    const int m = std::max(0, p.margin);
    const int maxW = std::max(1, p.client.x + p.client.w - m - x);
    const int maxH = std::max(1, p.client.y + p.client.h - m - y - chrome(p));
    Size s = clampUser(w, h, p);
    s.w = std::max(1, std::min(s.w, maxW));
    s.h = std::max(1, std::min(s.h, maxH));
    // The minimum wins over the right/bottom edge only when there is room to slide left/up (place() does that).
    s.w = std::max(s.w, std::min(minW(p), availW(p)));
    s.h = std::max(s.h, std::min(minH(p), availH(p)));
    return s;
}

// Puts a (already fitted) content size in a sheet: clamped fully inside the client; no position => centered.
inline Geometry place(Size content, bool posSet, int posX, int posY, const Params& p) {
    Geometry g;
    g.desiredContentW = content.w;
    g.desiredContentH = content.h;
    const int m = std::max(0, p.margin);
    const int sheetW = std::max(1, std::min(content.w, availW(p)));
    const int contentH = std::max(0, std::min(content.h, availH(p)));
    const int sheetH = std::max(1, chrome(p) + contentH);
    const int minX = p.client.x + m;
    const int minY = p.client.y + m;
    const int maxX = std::max(minX, p.client.x + p.client.w - m - sheetW);
    const int maxY = std::max(minY, p.client.y + p.client.h - m - sheetH);
    int x = 0, y = 0;
    if (posSet) {
        x = std::clamp(posX, minX, maxX);
        y = std::clamp(posY, minY, maxY);
    } else {
        x = minX + std::max(0, (maxX - minX) / 2);
        y = minY + std::max(0, (maxY - minY) / 2);
    }
    g.sheet = Rect{x, y, sheetW, sheetH};
    g.content = Rect{0, std::max(0, p.header), sheetW, contentH};
    return g;
}

struct Request {
    int requestedW = 0;  // browse size=, logical px; <= 0 uses the fallback
    int requestedH = 0;
    int fallbackW = 480;
    int fallbackH = 600;
    bool posSet = false;
    int posX = 0;  // browse pos=, logical px
    int posY = 0;
    Params params;
};

// The initial presentation of a browse() popup: original size (fitted uniformly only if it does not fit), original pos
// clamped inside the client, else centered.
inline Geometry compute(const Request& r) {
    const int w = r.requestedW > 0 ? r.requestedW : r.fallbackW;
    const int h = r.requestedH > 0 ? r.requestedH : r.fallbackH;
    Geometry g = place(fitOriginal(w, h, r.params), r.posSet, r.posX, r.posY, r.params);
    g.desiredContentW = std::max(1, w);
    g.desiredContentH = std::max(1, h);
    return g;
}


// Header grip (top-right corner of the sheet). Dragging it by (dx, dy) moves that corner with the finger: the sheet's
// left edge and bottom edge stay put, the right edge follows dx and the top edge follows dy. `x`,`y` are the sheet's
// top-left and (w,h) its content size when the drag began. The top edge never leaves the client margin, the content never
// gets smaller than the minimum, and the right edge never passes the client's right margin.
struct Resized {
    Rect sheet;     // new sheet rect (anchor coordinates)
    Size content;   // new content size
};
inline Resized resizeFromTopRight(int x, int y, int w, int h, int dx, int dy, const Params& p) {
    const int m = std::max(0, p.margin);
    const int bottom = y + chrome(p) + h;
    const int minTop = p.client.y + m;
    const int maxTop = std::max(minTop, bottom - chrome(p) - minH(p));
    const int top = std::clamp(y + dy, minTop, maxTop);
    const int newH = std::max(1, bottom - top - chrome(p));
    const int maxW = std::max(1, p.client.x + p.client.w - m - x);
    const int newW = std::max(1, std::min(std::max(w + dx, minW(p)), std::min(availW(p), maxW)));
    Resized r;
    r.content = Size{newW, newH};
    r.sheet = Rect{x, top, newW, chrome(p) + newH};
    return r;
}

// What the user chose for one window id this session. Size and position are tracked separately: a header move records
// only the position, a grip resize only the size. A recorded value beats every later world/page write for that id until
// the session ends; an unrecorded one is left to the world.
struct UserState {
    bool sized = false;
    bool moved = false;
    int w = 0, h = 0;  // content size
    int x = 0, y = 0;  // sheet top-left
    void noteResize(int contentW, int contentH) {
        sized = true;
        w = contentW;
        h = contentH;
    }
    void noteMove(int sheetX, int sheetY) {
        moved = true;
        x = sheetX;
        y = sheetY;
    }
    bool worldMaySize() const { return !sized; }
    bool worldMayMove() const { return !moved; }
};
// A sheet moved by the user (header drag): top-left clamped so the whole sheet stays inside the client.
inline Rect moveSheet(int x, int y, int w, int h, const Params& p) {
    const int m = std::max(0, p.margin);
    const int minX = p.client.x + m;
    const int minY = p.client.y + m;
    const int maxX = std::max(minX, p.client.x + p.client.w - m - w);
    const int maxY = std::max(minY, p.client.y + p.client.h - m - h);
    return Rect{std::clamp(x, minX, maxX), std::clamp(y, minY, maxY), w, h};
}

}  // namespace fugue::shell::popupgeometry