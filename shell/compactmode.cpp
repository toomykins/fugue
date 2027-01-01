#include "shell/compactmode.h"
#include <QByteArray>
#include <QSettings>
#include <algorithm>
#include <atomic>
#include <mutex>

namespace fugue::shell::compact {
namespace {
struct State {
    std::mutex mu;
    QString path;  // empty: in memory only
    Setting setting = Setting::Auto;
    QString server;  // scope of the status-pane state (host_port); empty: the unscoped default
    bool collapsed = false;
    double restore = 50;
    bool pageCollapsed = false;  // the stat part of a tgui panel page (NSV / Bee's tgui chat window), hidden inside the page
};
State& state() {
    static State* s = new State;  // never destroyed: read from the GUI thread during shutdown
    return *s;
}
int forcedFromEnv() {
    const QByteArray v = qgetenv("FUGUE_COMPACT");
    if (v == "1") return 1;
    if (v == "0") return 0;
    return -1;
}
// NOTE: settings.ini is shared with the sign-in / account settings (other groups in the same file). Everything here
// lives under the "compact/" group so the two never collide; the per-server status state is
// "compact/servers/<host_port>/...". Nothing outside "compact/" is read or written here.
QString serverGroup(const State& s) {
    QString k = s.server;
    k.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QLatin1Char('\\'), QLatin1Char('_'));
    return k.isEmpty() ? QStringLiteral("compact") : QStringLiteral("compact/servers/") + k;
}
void save(State& s) {
    if (s.path.isEmpty()) return;
    QSettings f(s.path, QSettings::IniFormat);
    f.setValue(QStringLiteral("compact/mode"), s.setting == Setting::Off ? QStringLiteral("off") : QStringLiteral("auto"));
    f.setValue(serverGroup(s) + QStringLiteral("/statusCollapsed"), s.collapsed);
    f.setValue(serverGroup(s) + QStringLiteral("/statusRestorePct"), s.restore);
    f.setValue(serverGroup(s) + QStringLiteral("/pageStatCollapsed"), s.pageCollapsed);
}
void loadServer(State& s) {
    s.collapsed = false;  // default for a server never seen: the status pane shown, half and half
    s.restore = 50;
    s.pageCollapsed = false;
    if (s.path.isEmpty()) return;
    QSettings f(s.path, QSettings::IniFormat);
    s.collapsed = f.value(serverGroup(s) + QStringLiteral("/statusCollapsed"), false).toBool();
    s.restore = std::clamp(f.value(serverGroup(s) + QStringLiteral("/statusRestorePct"), 50.0).toDouble(), 0.0, 100.0);
    s.pageCollapsed = f.value(serverGroup(s) + QStringLiteral("/pageStatCollapsed"), false).toBool();
}
}  // namespace

bool decide(bool available, int forced, Setting setting, QSizeF usable) {
    if (forced == 1) return true;
    if (forced == 0 || !available || setting == Setting::Off) return false;
    return usable.height() < kMaxHeightDp || usable.width() < kMaxWidthDp;
}

bool available() {
#ifdef Q_OS_ANDROID
    return true;
#else
    return forcedFromEnv() != -1;
#endif
}

void init(const QString& settingsPath) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.path = settingsPath;
    if (settingsPath.isEmpty()) return;
    QSettings f(settingsPath, QSettings::IniFormat);
    s.setting = f.value(QStringLiteral("compact/mode")).toString() == QStringLiteral("off") ? Setting::Off : Setting::Auto;
    loadServer(s);
}

void setServer(const QString& key) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.server = key;
    loadServer(s);
}

Setting setting() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.setting;
}
void setSetting(Setting v) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.setting = v;
    save(s);
}
std::atomic<bool> g_pages{false};
bool pagesActive() { return g_pages.load(); }
std::atomic<bool> g_statusOffered{false};
bool pagesStatusOffered() { return g_statusOffered.load(); }
void setPagesStatusOffered(bool on) { g_statusOffered.store(on); }
void setPagesActive(bool on) { g_pages.store(on); }
std::atomic<bool> g_pageList{false};
bool pageListOpen() { return g_pageList.load(); }
void setPageListOpen(bool open) { g_pageList.store(open); }
bool active(QSizeF usable) { return decide(available(), forcedFromEnv(), setting(), usable); }

bool statusCollapsed() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.collapsed;
}
void setStatusCollapsed(bool v) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.collapsed = v;
    save(s);
}
bool pageStatCollapsed() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.pageCollapsed;
}
void setPageStatCollapsed(bool v) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.pageCollapsed = v;
    save(s);
}
double statusRestorePct() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.restore;
}
void setStatusRestorePct(double pct) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mu);
    s.restore = std::clamp(pct, 0.0, 100.0);
    save(s);
}

}  // namespace fugue::shell::compact
