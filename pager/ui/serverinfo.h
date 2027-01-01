// What an ss14:// server says of itself, for its page in the window: name, players, tags, description, links and engine.
// The helper asks it (`fugue-qt opendream info`, a process of its own) and limits the size of the answers. Every text comes
// from a stranger: it is cleaned and cut here, and shown as plain text only.
#pragma once
#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <map>
#include <string>

namespace fugue::pager {

struct ServerInfo {
    QString text;     // lines for the page
    QString problem;  // why this Fugue cannot play there, "" if nothing is known to be in the way
};
// output: what the helper printed, which is cut short if it had to be stopped. error: its sentence for the player, or "".
ServerInfo readServerInfo(const QByteArray& output, const QString& error);

class ServerAsker : public QObject {
    Q_OBJECT
public:
    struct Limits {
        int answerMs = 15000;  // for all of it
        int pauseMs = 60000;   // from one question to a server to the next
        int atOnce = 4;
    };
    // helper: opendream.h openDreamHelper(); with "" nobody is asked.
    explicit ServerAsker(std::string helper);
    ServerAsker(std::string helper, Limits limits);
    // Does nothing when the server was asked a short while ago.
    void ask(const QString& addr);

signals:
    void asking(const QString& addr);
    void answered(const QString& addr, const fugue::pager::ServerInfo& info);

private:
    const std::string helper_;
    const Limits limits_;
    std::map<QString, QElapsedTimer> asked_;
    int running_ = 0;
    QString next_;  // the last one that came while too many ran
};

}  // namespace fugue::pager
