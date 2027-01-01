#include "pager/ui/instance.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <algorithm>
#ifdef _WIN32
#include <QLockFile>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
#include "account/store.h"

namespace fugue::pager {

QString instanceName() {
    const QByteArray home = QByteArray::fromStdString(account::fugueDir());
    const QString name =
        "fugue-pager-" +
        QString::fromLatin1(QCryptographicHash::hash(home, QCryptographicHash::Sha256).toHex().left(16));
#ifdef Q_OS_LINUX
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString app = qEnvironmentVariable("FLATPAK_ID");
    if (!app.isEmpty() && !dir.isEmpty()) dir += "/app/" + app;
    if (!dir.isEmpty() && QDir(dir).exists()) return dir + "/" + name;
#endif
    return name;
}

namespace {
bool tell(const QString& name, const QByteArray& line, int timeoutMs) {
    const QDeadlineTimer end(timeoutMs);
    const auto left = [&] { return int(end.remainingTime()); };
    QLocalSocket s;
    s.connectToServer(name);
    if (!s.waitForConnected(left())) return false;
    s.write(line + "\n");
    if (!s.waitForBytesWritten(left())) return false;
    while (!s.canReadLine())
        if (!s.waitForReadyRead(left())) return false;
    return s.readLine() == "ok\n";
}
}  // namespace

bool forwardToRunning(const QString& name, const QString& link, int timeoutMs) {
    return tell(name, link.isEmpty() ? QByteArray("show") : "open " + link.toUtf8(), timeoutMs);
}

// `ended <code> <address> <output in base64> [guest]`
bool reportToRunning(const QString& name, const QString& addr, const GameEnd& end, int timeoutMs) {
    const QByteArray said = QByteArray::fromStdString(end.said).toBase64();
    return tell(
        name, "ended " + QByteArray::number(end.code) + " " + addr.toUtf8() + " " + said + (end.guest ? " guest" : ""),
        timeoutMs);
}

template <class F>
bool RunningPager::within(int timeoutMs, F ask) {
    if (leftMs_ <= 0) return false;
    QElapsedTimer t;
    t.start();
    const bool ok = ask(std::min(timeoutMs, leftMs_));
    leftMs_ -= int(t.elapsed());
    return ok;
}

bool RunningPager::forward(const QString& link, int timeoutMs) {
    return within(timeoutMs, [&](int ms) { return forwardToRunning(name_, link, ms); });
}

bool RunningPager::report(const QString& addr, const GameEnd& end) {
    return within(leftMs_, [&](int ms) { return reportToRunning(name_, addr, end, ms); });
}

InstanceServer::InstanceServer(std::function<void(const QString&)> onRequest, QObject* parent)
    : QObject(parent), server_(new QLocalServer(this)), onRequest_(std::move(onRequest)) {
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* c = server_->nextPendingConnection()) {
            connect(c, &QLocalSocket::disconnected, c, &QObject::deleteLater);
            connect(c, &QLocalSocket::readyRead, this, [this, c] {
                if (!c->canReadLine()) return;
                const QString line = QString::fromUtf8(c->readLine()).trimmed();
                const QStringList ended = line.startsWith("ended ") ? line.split(' ') : QStringList();
                if (line != "show" && !line.startsWith("open ") && ended.size() < 3) {
                    c->disconnectFromServer();
                    return;
                }
                c->write("ok\n");
                c->flush();
                if (!ended.isEmpty()) {
                    GameEnd end;
                    end.code = ended[1].toInt();
                    end.said = QByteArray::fromBase64(ended.value(3).toLatin1()).toStdString();
                    end.guest = ended.value(4) == "guest";
                    QTimer::singleShot(0, this, [this, addr = ended[2], end] {
                        if (onGameEnded_) onGameEnded_(addr, end);
                    });
                    return;
                }
                const QString link = line == "show" ? QString() : line.mid(5);
                QTimer::singleShot(0, this, [this, link] { onRequest_(link); });
            });
        }
    });
}

namespace {
// Held while a pager looks for another one and takes the name, so that of two that start at once only one gets it. Not for
// long, so a lock that stays is not waited for. The kernel's lock, as a Flatpak's process numbers mean nothing outside it.
class NameLock {
#ifdef _WIN32
    QLockFile file_;

public:
    explicit NameLock(const QString& path) : file_(path) { file_.tryLock(3000); }
#else
    int fd_;

public:
    explicit NameLock(const QString& path)
        : fd_(::open(QFile::encodeName(path).constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600)) {
        for (int i = 0; fd_ >= 0 && i < 150 && ::flock(fd_, LOCK_EX | LOCK_NB); i++) QThread::msleep(20);
    }
    ~NameLock() {
        if (fd_ >= 0) ::close(fd_);
    }
#endif
};
}  // namespace

bool InstanceServer::listen(const QString& name) {
    const NameLock lock((QDir::isAbsolutePath(name) ? name : QDir::tempPath() + "/" + name) + ".lock");
    QLocalSocket probe;  // listen() would take the name over even from a live pager
    probe.connectToServer(name);
    if (probe.waitForConnected(1000)) return false;
    QLocalServer::removeServer(name);
    return server_->listen(name);
}

}  // namespace fugue::pager
