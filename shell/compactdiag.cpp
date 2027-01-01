#include "shell/compactdiag.h"

#include <QDateTime>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>

namespace fugue::shell::compactdiag {
namespace {
QMutex g_mu;
QString g_text;
QString g_persistPath;
QString g_previous;    // the previous run's last line, read once from the state file
QString g_previousAt;  // its run's epoch milliseconds (as written with the line)

QString sanitised(const QString& text) {
    QString t = text;
    t.remove(QLatin1Char('\r')).remove(QLatin1Char('\n'));
    if (t.size() > 300) t = t.left(300);
    return t;
}
}  // namespace

void set(const QString& text) {
    QMutexLocker lock(&g_mu);
    g_text = sanitised(text);
    if (g_persistPath.isEmpty()) return;
    QSaveFile f(g_persistPath);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write((QString::number(QDateTime::currentMSecsSinceEpoch()) + QLatin1Char('\n') + g_text).toUtf8());
    f.commit();
}

void setPersistPath(const QString& path) {
    QMutexLocker lock(&g_mu);
    if (g_persistPath == path) return;
    g_persistPath = path;
    g_previous.clear();
    g_previousAt.clear();
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        // "epoch milliseconds" then the line; read once and removed, so a line from many runs ago is never shown as the
        // previous run's.
        const QString whole = QString::fromUtf8(f.read(16 * 1024));
        g_previousAt = whole.section(QLatin1Char('\n'), 0, 0).trimmed();
        g_previous = sanitised(whole.section(QLatin1Char('\n'), 1)).trimmed();
    }
    f.close();
    QFile::remove(path);
}

QString section() {
    QMutexLocker lock(&g_mu);
    QString out;
    if (!g_previous.isEmpty()) {
        QString when;
        bool ok = false;
        const qlonglong ms = g_previousAt.toLongLong(&ok);
        if (ok) when = QStringLiteral(", ") + QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        out += QStringLiteral("===== compact diag (previous run%1) =====\n%2\n").arg(when, g_previous);
    }
    if (!g_text.isEmpty())
        out += QStringLiteral("===== compact diag (this run, latest layout line) =====\n%1\n").arg(g_text);
    return out;
}

}  // namespace fugue::shell::compactdiag
