#include "pager/ui/display.h"
#include <QDir>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTcpSocket>

namespace fugue::pager {

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
namespace {
constexpr int kWaitMs = 3000;

bool answers(const QString& path, bool abstract = false) {
    QLocalSocket s;
    if (abstract) s.setSocketOptions(QLocalSocket::AbstractNamespaceOption);
    s.connectToServer(path);
    return s.waitForConnected(kWaitMs);
}

// [host]:number[.screen]. One with a / in it names a protocol or a socket, which is left to Qt.
bool xAnswers(const QString& display) {
    if (display.contains('/')) return true;
    static const QRegularExpression form(R"(^(?:\[(.+)\]|(.*)):(\d{1,5})(?:\.\d+)?$)");
    const auto m = form.match(display);
    if (!m.hasMatch() || m.captured(2) == "unix") return false;  // Qt takes neither
    const QString host = m.captured(1) + m.captured(2);
    if (host.isEmpty()) {
        const QString path = "/tmp/.X11-unix/X" + m.captured(3);
        return answers(path) || answers(path, true);
    }
    QTcpSocket s;
    s.connectToHost(host, quint16(6000 + m.captured(3).toInt()));
    return s.waitForConnected(kWaitMs);
}
}  // namespace

bool displayNamed() {
    for (const char* v : {"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "QT_QPA_PLATFORM"})
        if (!qEnvironmentVariableIsEmpty(v)) return true;
    return false;
}

bool displayAnswers(QString* name) {
    const QString platform = qEnvironmentVariable("QT_QPA_PLATFORM"), x = qEnvironmentVariable("DISPLAY"),
                  wayland = qEnvironmentVariable("WAYLAND_DISPLAY");
    const bool any = platform.isEmpty();
    if ((!any && !platform.startsWith("xcb") && !platform.startsWith("wayland")) ||
        !qEnvironmentVariableIsEmpty("WAYLAND_SOCKET"))
        return true;
    if (name) *name = x.isEmpty() ? wayland : x;
    if ((any || platform.contains("wayland")) && !wayland.isEmpty() &&
        answers(QDir(qEnvironmentVariable("XDG_RUNTIME_DIR")).absoluteFilePath(wayland)))
        return true;
    return (any || platform.contains("xcb")) && !x.isEmpty() && xAnswers(x);
}
#else
bool displayNamed() { return true; }
bool displayAnswers(QString*) { return true; }
#endif

}  // namespace fugue::pager
