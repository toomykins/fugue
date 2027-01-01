// One pager per user: a second `fugue-qt pager [link]` hands its link, or a request to show the window, to the pager already
// running and exits. The channel is a local socket in the user's runtime directory (Flatpak: the app's shared one), named
// after the Fugue state directory, so a run with another HOME is its own pager.
#pragma once
#include <QObject>
#include <QString>
#include <functional>
#include "pager/launch.h"

class QLocalServer;

namespace fugue::pager {

QString instanceName();
// Sends `link` ("" = show the window) to the pager listening on `name`. True once that pager has taken it.
bool forwardToRunning(const QString& name, const QString& link, int timeoutMs = 3000);

// Tells that pager of a game on addr that a clicked link started without it (app/launcher.cpp), and how it ended.
bool reportToRunning(const QString& name, const QString& addr, const GameEnd& end, int timeoutMs = 3000);

// The two above for one start of Fugue, which asks several times: all of them together wait limitMs at most, so that a pager
// that hangs does not hold up the window that opens in its place.
class RunningPager {
public:
    explicit RunningPager(const QString& name, int limitMs = 10000) : name_(name), leftMs_(limitMs) {}
    bool forward(const QString& link, int timeoutMs = 10000);
    bool report(const QString& addr, const GameEnd& end);

private:
    template <class F>
    bool within(int timeoutMs, F ask);
    const QString name_;
    int leftMs_;
};

class InstanceServer : public QObject {
public:
    explicit InstanceServer(std::function<void(const QString& link)> onRequest, QObject* parent = nullptr);
    // False when another pager answers on `name`; a socket left behind by a pager that died is replaced.
    bool listen(const QString& name);
    void onGameEnded(std::function<void(const QString& addr, const GameEnd& end)> f) { onGameEnded_ = std::move(f); }

private:
    QLocalServer* server_;
    std::function<void(const QString&)> onRequest_;
    std::function<void(const QString&, const GameEnd&)> onGameEnded_;
};

}  // namespace fugue::pager
