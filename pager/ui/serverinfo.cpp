#include "pager/ui/serverinfo.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStringList>
#include <QTime>
#include <QTimer>
#include "pager/launch.h"
#include "pager/opendream.h"

namespace fugue::pager {
namespace {

// Without characters that are not shown or that turn the text around, and of size letters at most.
QString clean(const QString& s, int size, bool lines = false) {
    std::u32string out;
    for (char32_t c : s.toStdU32String()) {
        if (lines && c == '\n') {
            out += c;
            continue;
        }
        switch (QChar::category(c)) {
            case QChar::Other_Control:
            case QChar::Separator_Line:
            case QChar::Separator_Paragraph: out += U' '; break;
            case QChar::Other_Format:
            case QChar::Other_Surrogate:
            case QChar::Other_PrivateUse: break;
            default: out += c;
        }
        if (int(out.size()) > size) {
            out.back() = U'\u2026';
            break;
        }
    }
    const QString t = QString::fromStdU32String(out);
    return lines ? t.trimmed() : t.simplified();
}

}  // namespace

ServerInfo readServerInfo(const QByteArray& output, const QString& error) {
    // Three lines, each a JSON string: the answers to /status and to /info, and what is wrong with the engine.
    const QList<QByteArray> lines = output.split('\n');
    const auto line = [&](int i) {
        return QJsonDocument::fromJson("[" + lines.value(i) + "]").array().at(0).toString();
    };
    const QJsonObject status = QJsonDocument::fromJson(line(0).toUtf8()).object();
    const QJsonObject info = QJsonDocument::fromJson(line(1).toUtf8()).object();
    QStringList text;
    if (const QString name = clean(status["name"].toString(), 120); !name.isEmpty()) text << name;
    const auto count = [&](const char* key) {
        const double n = status[key].toDouble(-1);
        return n >= 0 && n <= 1e6 ? int(n) : -1;
    };
    if (const int players = count("players"), most = count("soft_max_players"); players >= 0)
        text << QString("Players: %1%2 (at %3)")
                    .arg(QString::number(players), most > 0 ? QString(" of %1").arg(most) : QString(),
                         QTime::currentTime().toString("HH:mm"));
    QStringList tags;
    for (const auto& t : status["tags"].toArray())
        if (const QString tag = clean(t.toString(), 40); !tag.isEmpty() && tags.size() < 20) tags << tag;
    if (!tags.isEmpty()) text << "Tags: " + tags.join(", ");
    if (const QString about = clean(info["desc"].toString(), 2000, true); !about.isEmpty()) text << "" << about;
    QStringList links;
    for (const auto& l : info["links"].toArray()) {
        const QString url = clean(l.toObject()["url"].toString(), 200),
                      name = clean(l.toObject()["name"].toString(), 40);
        if ((url.startsWith("https://") || url.startsWith("http://")) && links.size() < 10)
            links << (name.isEmpty() ? url : name + ": " + url);
    }
    if (!links.isEmpty()) text << "" << links;
    if (text.isEmpty())
        text << (!error.isEmpty()           ? clean(error, 200)
                 : lines.value(0).isEmpty() ? QString("The server does not answer.")
                                            : QString("The server's answer makes no sense."));
    return {text.join('\n'), clean(line(2), 200)};
}

ServerAsker::ServerAsker(std::string helper) : ServerAsker(std::move(helper), Limits()) {}
ServerAsker::ServerAsker(std::string helper, Limits limits) : helper_(std::move(helper)), limits_(limits) {}

void ServerAsker::ask(const QString& addr) {
    if (helper_.empty()) return;
    if (const auto last = asked_.find(addr); last != asked_.end() && !last->second.hasExpired(limits_.pauseMs)) return;
    if (running_ >= limits_.atOnce) {
        next_ = addr;
        return;
    }
    asked_[addr].start();
    running_++;
    emit asking(addr);
    auto* p = new QProcess(this);
    p->setProcessEnvironment(childEnvironment(AccountKind::Byond));  // no SS14 account goes along
    const auto done = [this, p, addr] {
        running_--;
        p->deleteLater();
        const std::string said = openDreamError(p->readAllStandardError().toStdString());
        emit answered(addr, readServerInfo(p->readAllStandardOutput(), QString::fromStdString(said)));
        if (!next_.isEmpty()) ask(std::exchange(next_, {}));
    };
    connect(p, &QProcess::finished, this, done);
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) done();
    });
    QTimer::singleShot(limits_.answerMs, p, &QProcess::kill);
    p->start(QString::fromStdString(helper_), {"opendream", "info", "--address", addr}, QIODevice::ReadOnly);
}

}  // namespace fugue::pager
