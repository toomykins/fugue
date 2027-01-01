// Compact mobile layout: when it is on, and what Fugue remembers about it.
//
// It is meant for Android phones (a short or narrow screen), where the stat-tab strip, a row of skin buttons and the
// status pane take room the chat needs. Desktop is never affected unless FUGUE_COMPACT=1 is set (a development switch
// that forces the mode on any build; FUGUE_COMPACT=0 forces it off).
//
// Rule (decide()): compact is on when the build is Android (or the switch is set) and the player has not turned it
// off in Client > Compact mobile layout, and the usable window is short or narrow: height < kMaxHeightDp (500) or
// width < kMaxWidthDp (600), in Qt logical px, which on Android are density-independent px.
#pragma once
#include <QSizeF>
#include <QString>

namespace fugue::shell::compact {

constexpr int kMaxHeightDp = 500;
constexpr int kMaxWidthDp = 600;

enum class Setting { Auto, Off };

// The pure rule. forced: -1 unset, 0 off, 1 on (FUGUE_COMPACT).
bool decide(bool available, int forced, Setting setting, QSizeF usableDp);

// Whether this build offers the mode at all: an Android build, or FUGUE_COMPACT set to 0/1.
bool available();

// Reads and writes the settings file (settings.ini in the state directory). Without init() the state is in memory.
void init(const QString& settingsPath);
// Scopes the status-pane state to one server (the world key, host_port): each server remembers its own collapse and restore
// split, defaulting to shown at 50. Call after init(). The keys live under compact/ in the shared settings.ini.
void setServer(const QString& key);

Setting setting();
void setSetting(Setting s);

// Whether pages (the stat browser script) are told compact is on: set by the window, read when a page is served.
bool pagesActive();
void setPagesActive(bool on);
// Whether pages are offered the status-pane toggle (the window found a status/chat split): read when a page is served.
bool pagesStatusOffered();
void setPagesStatusOffered(bool on);
// A page's stat tab list is open (the page says so through the bridge): Android Back closes it before anything else.
bool pageListOpen();
void setPageListOpen(bool open);
bool active(QSizeF usableDp);  // decide() with this build's availability, FUGUE_COMPACT and the saved setting

// The status pane collapsed so the chat takes the whole side, and the split to restore it to (percent of the status
// side, 0..100). Remembered across sessions.
// The stat part of a tgui panel page (NSV's chat window with its Stat tabs) hidden inside the page, per server like the above.
bool pageStatCollapsed();
void setPageStatCollapsed(bool collapsed);
bool statusCollapsed();
void setStatusCollapsed(bool collapsed);
double statusRestorePct();
void setStatusRestorePct(double pct);

}  // namespace fugue::shell::compact
