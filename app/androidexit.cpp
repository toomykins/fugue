#include "app/androidexit.h"
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#include <mutex>
#include "app/androiddiag.h"

namespace fugue::app {

const shell::exitinfo::Info& androidExitInfo() {
    static std::once_flag once;
    static shell::exitinfo::Info info;
    std::call_once(once, [] {
        // The application context, as androidscale.cpp finds it: this runs before the Activity's context is needed.
        QJniObject app = QJniObject::callStaticObjectMethod("android/app/ActivityThread", "currentApplication",
                                                            "()Landroid/app/Application;");
        if (!app.isValid()) {
            info.error = QStringLiteral("no application context");
            return;
        }
        // At most 12 records are held, 3 are shown; a trace is read up to 96 KB, a native crash's (tombstone) up to 1 MB.
        const QJniObject json = QJniObject::callStaticObjectMethod(
            "io/github/toomykins/fugue/FugueExitInfo", "read", "(Landroid/content/Context;III)Ljava/lang/String;", app.object(), 12,
            98304, 1048576);
        info = shell::exitinfo::parse(json.isValid() ? json.toString().toUtf8() : QByteArray());
        if (info.error.isEmpty() && !info.available && info.api >= 30) info.error = QStringLiteral("the platform call failed");
        androidDiagCheckpoint(QStringLiteral("[android] exit info: api=%1 available=%2 records=%3 newest=%4")
                                  .arg(info.api)
                                  .arg(info.available)
                                  .arg(info.records.size())
                                  .arg(info.records.isEmpty() ? QStringLiteral("-") : info.records.first().reason));
    });
    return info;
}

}  // namespace fugue::app
#endif