// FUGUE_HTML_BACKEND=none: BrowseHost without Qt WebEngine. Pages are not displayed; the headless browser
// handshakes (goonchat doneLoading and navshim pages) are answered through model::HeadlessAcks so servers that
// wait for a browser page do not hang.
#include "shell/browsehost.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>
#include <cstdio>
#include <map>

namespace fugue::shell {
namespace {
#define LOGB(...) std::fprintf(stderr, "[browse] HTML backend none: " __VA_ARGS__)
QString gStorageDir;
}  // namespace

void BrowseHost::setStorageDir(const QString& dir) { gStorageDir = dir; }

BrowseHost::BrowseHost(QWidget* anchor, QObject* parent) : QObject(parent), anchor_(anchor) {
    (void)gStorageDir;
    if (QCoreApplication* app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, [this] { quitting_ = true; });
    LOGB("browser panes are placeholders; answering goonchat/navshim handshakes\n");
}

BrowseHost::~BrowseHost() = default;

void BrowseHost::setHubStorePath(const QString& p) {
    hubPath_ = p;
    hub_.clear();
    if (p.isEmpty()) return;
    QFile f(p);
    if (f.open(QIODevice::ReadOnly)) {
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        for (auto it = o.begin(); it != o.end(); ++it) hub_[it.key()] = it.value().toString();
    }
}

void BrowseHost::open(const QString& name0, const QString& params, const QString& html, quint64 skinRevision) {
    Q_UNUSED(skinRevision);
    model::BrowseParams p = model::parseBrowseParams(params.toStdString());
    QString name = name0;
    if (name.isEmpty()) name = QString::fromStdString(p.window);
    if (name.isEmpty()) name = QStringLiteral("browseroutput");
    openHtml_[name] = html;

    std::map<std::string, std::string> windowHtml;
    for (auto it = openHtml_.cbegin(); it != openHtml_.cend(); ++it)
        windowHtml[it.key().toStdString()] = it.value().toStdString();
    const std::vector<std::string> acks = navAcks_.collect(windowHtml);
    for (const std::string& href : acks) {
        const QString h = QString::fromStdString(href);
        const QString url = h.startsWith("byond:", Qt::CaseInsensitive) ? h : QStringLiteral("byond://") + h;
        LOGB("browse(\"%s\") handshake -> %s\n", name.toUtf8().constData(),
             h.left(140).toUtf8().constData());
        emit byondLink(QUrl::fromEncoded(url.toUtf8(), QUrl::TolerantMode));
    }
    LOGB("browse(\"%s\") (%d bytes) stored, not displayed; %d handshake(s)\n", name.toUtf8().constData(),
         int(html.toUtf8().size()), int(acks.size()));
}

void BrowseHost::close(const QString& name) {
    openHtml_.remove(name);
    pendingDocked_.remove(name);
}


void BrowseHost::pageCall(const QString& window, const QString& fn, const QStringList& args) {
    Q_UNUSED(args);
    const QString sig = window + ":" + fn;
    if (!dropLogged_.contains(sig)) {
        dropLogged_.insert(sig);
        LOGB("page call %s DROPPED - no HTML backend\n", sig.toUtf8().constData());
    }
}

void BrowseHost::adoptControl(const QString& win, const QString& ctl, BrowserPane* pane, bool byWindow) {
    if (pane) pane->name = win + "." + ctl;
    controls_.append({win, ctl, pane, byWindow});
    if (pane) panes_[nextPane_++] = pane;
}

BrowserPane* BrowseHost::takeHidden(const QString&, const QString&) { return nullptr; }

void BrowseHost::releaseControl(BrowserPane* pane) {
    for (int i = 0; i < controls_.size(); i++)
        if (controls_[i].pane == pane) {
            controls_.removeAt(i);
            break;
        }
    if (chatPane_ == pane) chatPane_ = nullptr;
    for (auto it = panes_.begin(); it != panes_.end();) {
        if (it->data() == pane)
            it = panes_.erase(it);
        else
            ++it;
    }
}

void BrowseHost::syncPopupProps(const skin::PropStore&) {}

void BrowseHost::chatLine(const QString&) { ++chatLines_; }

BrowserPane* BrowseHost::paneFor(const QString& window) const {
    for (const Ctl& c : controls_)
        if (c.pane && (c.ctl == window || c.win + "." + c.ctl == window || (c.byWindow && c.win == window)))
            return c.pane;
    return nullptr;
}

BrowserPane* BrowseHost::paneForTarget(const QString& target) const {
    if (BrowserPane* p = paneFor(target)) return p;
    return target.contains('.') ? paneFor(target.section('.', 0, -2)) : nullptr;
}

QWidget* BrowseHost::popupFor(const QString&) const { return nullptr; }

QString BrowseHost::focusIdFor(QWidget*) const { return {}; }

bool BrowseHost::isHiddenPage(const QString&) const { return false; }

QStringList BrowseHost::openWindows() const {
    QStringList l;
    for (auto it = openHtml_.constBegin(); it != openHtml_.constEnd(); ++it) l << it.key();
    l.sort();
    return l;
}

QJsonObject BrowseHost::wingetObject(const QString& id, const QString& propSpec) const {
    Q_UNUSED(id);
    QString spec = propSpec.isEmpty() ? "*" : propSpec;
    QStringList props = spec == "*" ? QStringList{"*"} : spec.split(QRegularExpression("[;,]"), Qt::SkipEmptyParts);
    QJsonObject out;
    if (props == QStringList{"*"}) return out;
    for (const QString& p : props) out[p] = QJsonValue::Null;
    return out;
}

QString BrowseHost::handleCall(BrowserPane*, const model::ByondUrl&) { return {}; }

}  // namespace fugue::shell
