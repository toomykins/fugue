// Layout rules of the compact mobile skin (Android; see shell/compactmode.h). Pure geometry over what the skin laid out,
// so they are tested on the host.
#pragma once
#include "skin/layout.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fugue::skin {

// ---- Buttons -> one menu button ------------------------------------------------------------------------------------
//
// A skin's row of BUTTONs (tg's Changelog / Rules / Wiki / Forum / Github / Report Issue across the top) is folded into
// one menu button that lists them. The rule, in full:
//   * a candidate is a BUTTON of the main window (not a floating one) that is visible, enabled, a plain push button
//     (button-type empty or pushbutton: a group or a saved is-checked does not matter), has text and a command, and is at most kRowMaxH px tall and kButtonMaxW wide;
//   * buttons are one row when they are in the same window, their vertical extents overlap by at least half of the
//     shorter one, and each one starts at or after the end of the one before it, at most kRowGap px away;
//   * a row is folded only when it has kFoldMin (3) or more buttons, and no INPUT control in ANY pane of the window shares
//     its screen row (vertical extent): a button beside the chat bar (Say, Hotkeys) is something to tap, not a link list;
//   * everything else stays as the skin drew it. Two buttons, a lone button, an icon-only or toggle button, a tall
//     button and a button in a popup window are never touched.
constexpr int kFoldMin = 3;
constexpr int kRowMaxH = 48;
constexpr int kButtonMaxW = 300;
constexpr int kRowGap = 24;
constexpr int kIconGapMin = 64;  // icon-only buttons sit further out than text ones (NSV's Donate/Discord are ~30-60 px right of the row)
constexpr int kIconJoinMax = 2;  // per folded row: two icons (NSV's Donate and Discord) is a pair, three or more in a run is a toolbar

struct ButtonInfo {
    std::string window;
    Rect rect;
    bool plain = true;       // a push button: not pushbox / checkbox
    bool hasText = false;
    bool hasCommand = false;
    bool iconOnly = false;   // drawn from an image, no text (vg/NSV's Discord and Donate): a client that cannot draw the image shows a blank box
};

inline bool foldCandidate(const ButtonInfo& b) {
    return b.plain && b.hasText && b.hasCommand && !b.rect.empty() && b.rect.dy() <= kRowMaxH && b.rect.dx() <= kButtonMaxW;
}

// Indices into `buttons` of each foldable row, left to right. inputs: the INPUT controls' windows and rects.
inline std::vector<std::vector<int>> foldableRows(const std::vector<ButtonInfo>& buttons,
                                                 const std::vector<ButtonInfo>& inputs) {
    auto overlapY = [](const Rect& a, const Rect& b) {
        const int lo = std::max(a.y0, b.y0), hi = std::min(a.y1, b.y1);
        return std::max(0, hi - lo);
    };
    std::vector<int> order;
    for (size_t i = 0; i < buttons.size(); ++i)
        if (foldCandidate(buttons[i])) order.push_back(int(i));
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const auto &x = buttons[a], &y = buttons[b];
        if (x.window != y.window) return x.window < y.window;
        if (x.rect.x0 != y.rect.x0) return x.rect.x0 < y.rect.x0;
        return x.rect.y0 < y.rect.y0;
    });
    std::vector<std::vector<int>> rows;
    std::vector<bool> used(buttons.size(), false);
    for (int seed : order) {
        if (used[seed]) continue;
        std::vector<int> row{seed};
        used[seed] = true;
        Rect last = buttons[seed].rect, extent = last;
        for (int next : order) {
            if (used[next] || buttons[next].window != buttons[seed].window) continue;
            const Rect& r = buttons[next].rect;
            const int shorter = std::min(extent.dy(), r.dy());
            if (overlapY(extent, r) * 2 < shorter) continue;
            if (r.x0 < last.x1 || r.x0 - last.x1 > kRowGap) continue;
            row.push_back(next);
            used[next] = true;
            last = r;
            extent.y0 = std::min(extent.y0, r.y0);
            extent.y1 = std::max(extent.y1, r.y1);
        }
        if (int(row.size()) < kFoldMin) {
            for (int i : row) used[i] = false;  // not a row: let a later seed try them in another row
            used[seed] = true;
            continue;
        }
        bool beside = false;
        for (const ButtonInfo& in : inputs)
            if (overlapY(extent, in.rect) > 0) beside = true;  // any pane: rects are screen space
        if (!beside) rows.push_back(std::move(row));
    }
    return rows;
}

// An icon-only button on the same screen row as a folded row (same window, vertical extents overlapping by at least half of
// the shorter one) joins that row's menu instead of staying a blank box: {button index, row index}. Its limit is larger
// than a text button's (kIconGapMin, or twice the row's height when that is more) and it measures the distance to the row or
// to an icon already joined to it, nearest first, so a pair of icons (NSV's Donate then Discord) both join. At most
// kIconJoinMax join a row, and a packed run of three or more is a toolbar that joins nothing. Without a row beside it, an
// icon stays as the skin drew it.
inline bool iconCandidate(const ButtonInfo& b) {
    return b.iconOnly && b.plain && b.hasCommand && !b.rect.empty() && b.rect.dy() <= kRowMaxH;
}

inline std::vector<std::pair<int, int>> iconJoins(const std::vector<ButtonInfo>& buttons, const std::vector<std::vector<int>>& rows) {
    std::vector<std::pair<int, int>> out;
    std::vector<bool> joined(buttons.size(), false);
    // A run of three or more icon-only buttons packed together (same window, same band, each within kRowGap of the one
    // before) is a toolbar, not a pair of stray icons: none of it joins.
    std::vector<bool> inToolbar(buttons.size(), false);
    std::vector<int> icons;
    for (size_t i = 0; i < buttons.size(); ++i)
        if (iconCandidate(buttons[i])) icons.push_back(int(i));
    std::sort(icons.begin(), icons.end(), [&](int a, int b) { return buttons[a].rect.x0 < buttons[b].rect.x0; });
    auto packed = [&](int a, int b) {
        const ButtonInfo& p = buttons[a];
        const ButtonInfo& q = buttons[b];
        if (p.window != q.window) return false;
        const int lo = std::max(p.rect.y0, q.rect.y0), hi = std::min(p.rect.y1, q.rect.y1);
        if (std::max(0, hi - lo) * 2 < std::min(p.rect.dy(), q.rect.dy())) return false;
        return std::max({0, q.rect.x0 - p.rect.x1, p.rect.x0 - q.rect.x1}) <= kRowGap;
    };
    for (size_t i = 0; i < icons.size();) {
        size_t j = i + 1;
        while (j < icons.size() && packed(icons[j - 1], icons[j])) ++j;
        if (j - i >= 3)
            for (size_t k = i; k < j; ++k) inToolbar[icons[k]] = true;
        i = j;
    }
    for (size_t r = 0; r < rows.size(); ++r) {
        const ButtonInfo& first = buttons[rows[r].front()];
        int y0 = first.rect.y0, y1 = first.rect.y1, x0 = first.rect.x0, x1 = first.rect.x1;
        for (int k : rows[r]) {
            y0 = std::min(y0, buttons[k].rect.y0);
            y1 = std::max(y1, buttons[k].rect.y1);
            x0 = std::min(x0, buttons[k].rect.x0);
            x1 = std::max(x1, buttons[k].rect.x1);
        }
        const int limit = std::max(2 * (y1 - y0), kIconGapMin);
        for (int taken = 0; taken < kIconJoinMax;) {
            int best = -1, bestGap = limit + 1;
            for (size_t i = 0; i < buttons.size(); ++i) {
                const ButtonInfo& b = buttons[i];
                if (joined[i] || inToolbar[i] || !iconCandidate(b)) continue;
                if (b.window != first.window) continue;
                const int lo = std::max(y0, b.rect.y0), hi = std::min(y1, b.rect.y1);
                if (std::max(0, hi - lo) * 2 < std::min(y1 - y0, b.rect.dy())) continue;
                const int gap = std::max({0, b.rect.x0 - x1, x0 - b.rect.x1});
                if (gap < bestGap) {
                    best = int(i);
                    bestGap = gap;
                }
            }
            if (best < 0) break;
            joined[best] = true;
            ++taken;
            out.emplace_back(best, int(r));
            x0 = std::min(x0, buttons[best].rect.x0);
            x1 = std::max(x1, buttons[best].rect.x1);
        }
    }
    return out;
}

inline Rect unionOf(const std::vector<ButtonInfo>& buttons, const std::vector<int>& row) {
    Rect u = buttons[row.front()].rect;
    for (int i : row) {
        const Rect& r = buttons[i].rect;
        u.x0 = std::min(u.x0, r.x0);
        u.y0 = std::min(u.y0, r.y0);
        u.x1 = std::max(u.x1, r.x1);
        u.y1 = std::max(u.y1, r.y1);
    }
    return u;
}

// ---- The status pane --------------------------------------------------------------------------------------------------
//
// Which CHILD divider separates the status pane from the chat: one side holds an INFO control or a BROWSER named like a
// stat browser, the other an OUTPUT control or a BROWSER named like a chat. firstIsStatus says which side collapses.
struct PaneControl {
    Rect rect;
    std::string type;  // INFO, OUTPUT, BROWSER, ...
    std::string name;
    std::string top;  // floating window, "" = main
};
struct StatusSplit {
    std::string path;
    bool firstIsStatus = true;
    bool vert = true;
    bool found = false;
};

struct MapChatSplit {
    std::string path;
    bool mapFirst = true;
    bool found = false;
    double frac = 0.5;
    Rect box;
    int divider = 0;
};

// Autofit is connection-scoped. A real drag opts out until the next skin/session
// connection; layout-driven splitter updates never touch this state.
struct MapAutoFitState {
    bool manuallyAdjusted = false;
    void reconnect() { manuallyAdjusted = false; }
    void skinLoadResult(bool succeeded) {
        if (succeeded) reconnect();
    }
    void userDragged() { manuallyAdjusted = true; }
    bool enabled(bool compact) const { return compact && !manuallyAdjusted; }
};

inline MapChatSplit mapChatSplitter(const std::vector<Splitter>& splitters, const std::vector<PaneControl>& controls,
                                    const std::string& mapId) {
    auto lower = [](std::string v) {
        for (char& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
        return v;
    };
    const std::string wanted = lower(mapId);
    auto isMap = [&](const PaneControl& c) {
        return c.type == "MAP" && lower(c.name) == wanted;
    };
    auto isChat = [](const PaneControl& c) {
        if (c.type == "OUTPUT") return true;
        if (c.type != "BROWSER") return false;
        std::string name = c.name;
        for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return name.find("chat") != std::string::npos || name.find("output") != std::string::npos;
    };
    auto inSide = [](const Splitter& sp, bool first, const PaneControl& c) {
        if (c.top != sp.top || c.rect.empty()) return false;
        const int x = (c.rect.x0 + c.rect.x1) / 2, y = (c.rect.y0 + c.rect.y1) / 2;
        if (sp.vert)
            return (first ? x >= sp.box.x0 && x < sp.rect.x0 : x >= sp.rect.x1 && x < sp.box.x1) &&
                   y >= sp.box.y0 && y < sp.box.y1;
        return (first ? y >= sp.box.y0 && y < sp.rect.y0 : y >= sp.rect.y1 && y < sp.box.y1) &&
               x >= sp.box.x0 && x < sp.box.x1;
    };
    for (const Splitter& sp : splitters) {
        if (!sp.top.empty() || !sp.vert || sp.rect.empty()) continue;
        bool mapFirst = false, chatSecond = false, mapSecond = false, chatFirst = false;
        for (const PaneControl& c : controls) {
            mapFirst = mapFirst || (isMap(c) && inSide(sp, true, c));
            mapSecond = mapSecond || (isMap(c) && inSide(sp, false, c));
            chatFirst = chatFirst || (isChat(c) && inSide(sp, true, c));
            chatSecond = chatSecond || (isChat(c) && inSide(sp, false, c));
        }
        if (mapFirst && chatSecond && !(mapSecond && chatFirst))
            return {sp.path, true, true, sp.frac, sp.box, sp.rect.dx()};
        if (mapSecond && chatFirst && !(mapFirst && chatSecond))
            return {sp.path, false, true, sp.frac, sp.box, sp.rect.dx()};
    }
    return {};
}

// Return the map side's CHILD percentage, constrained to leave a usable chat
// column and map column. No result means the window is too narrow to fit safely.
inline std::optional<double> mapFitSplitterPercent(const MapChatSplit& split, double sceneAspect,
                                                    int mapHeight, int minMapWidth = 120, int minChatWidth = 120) {
    if (!split.found || split.box.dx() <= 0 || mapHeight <= 0 || !std::isfinite(sceneAspect) ||
        sceneAspect <= 0 || minMapWidth < 0 || minChatWidth < 0)
        return {};
    const int available = split.box.dx() - std::max(0, split.divider);
    if (available < minMapWidth + minChatWidth) return {};
    const double wanted = double(mapHeight) * sceneAspect;
    if (!std::isfinite(wanted)) return {};
    const int mapWidth =
        int(std::lround(std::clamp(wanted, double(minMapWidth), double(available - minChatWidth))));
    const double mapFraction = double(mapWidth) / available;
    return (split.mapFirst ? mapFraction : 1.0 - mapFraction) * 100.0;
}

// Compact mode keeps the collapsed-pane restore target in a row before the native chat surface.
// Work in skin coordinates and never return a negative height.
constexpr int kStatusRestoreRow = 44;
inline Rect reserveStatusRestoreRow(Rect chat, int row = kStatusRestoreRow) {
    const int used = std::clamp(row, 0, std::max(0, chat.dy()));
    chat.y0 += used;
    return chat;
}

inline bool nameHas(const std::string& name, std::initializer_list<const char*> words) {
    std::string low;
    for (char c : name) low += char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* w : words)
        if (low.find(w) != std::string::npos) return true;
    return false;
}
inline bool isStatControl(const PaneControl& c) {
    return c.type == "INFO" || (c.type == "BROWSER" && nameHas(c.name, {"stat", "info"}));
}
inline bool isChatControl(const PaneControl& c) {
    return c.type == "OUTPUT" || (c.type == "BROWSER" && nameHas(c.name, {"chat", "output"}));
}

inline StatusSplit statusSplitter(const std::vector<Splitter>& splitters, const std::vector<PaneControl>& controls) {
    auto side = [&](const Splitter& sp, bool first, auto&& pred) {
        for (const PaneControl& c : controls) {
            if (c.top != sp.top || c.rect.empty() || !pred(c)) continue;
            const int cx = (c.rect.x0 + c.rect.x1) / 2, cy = (c.rect.y0 + c.rect.y1) / 2;
            const bool in = sp.vert ? (first ? cx >= sp.box.x0 && cx < sp.rect.x0 : cx >= sp.rect.x1 && cx < sp.box.x1) &&
                                          cy >= sp.box.y0 && cy < sp.box.y1
                                    : (first ? cy >= sp.box.y0 && cy < sp.rect.y0 : cy >= sp.rect.y1 && cy < sp.box.y1) &&
                                          cx >= sp.box.x0 && cx < sp.box.x1;
            if (in) return true;
        }
        return false;
    };
    for (const Splitter& sp : splitters) {
        if (!sp.top.empty() || sp.rect.empty()) continue;
        const bool firstStat = side(sp, true, isStatControl), secondChat = side(sp, false, isChatControl);
        const bool secondStat = side(sp, false, isStatControl), firstChat = side(sp, true, isChatControl);
        if (firstStat && secondChat && !(secondStat && firstChat)) return {sp.path, true, sp.vert, true};
        if (secondStat && firstChat && !(firstStat && secondChat)) return {sp.path, false, sp.vert, true};
    }
    return {};
}

// The percent a collapsed status side is set to: 0 if it is the first side, 100 if the second.
inline double collapsedPct(const StatusSplit& s) { return s.firstIsStatus ? 0 : 100; }

}  // namespace fugue::skin
