#include "app/websandbox.h"
#include "app/ownmemory.h"

#ifdef __linux__
#include <sched.h>
#include <sys/wait.h>
#include <unistd.h>
#include <QPushButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QWebEngineProfile>
#endif
#include <cstdio>
#include <memory>

namespace fugue {

#ifdef __linux__
namespace {

const char* const kProfileFile = "/etc/apparmor.d/io.github.toomykins.Fugue.AppImage";

// As Chromium does: a user namespace, then other namespaces inside it. AppArmor lets the first succeed without the
// rights to make the others.
bool namespacesWork() {
    const pid_t child = fork();
    if (child < 0) return true;  // unknown: let Chromium find out
    if (child == 0) _exit(unshare(CLONE_NEWUSER) == 0 && unshare(CLONE_NEWPID | CLONE_NEWNET) == 0 ? 0 : 1);
    int status = 0;
    return waitpid(child, &status, 0) != child || (WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

// By whoever started Fugue.
bool switchedOff() {
    return !qEnvironmentVariableIsEmpty("QTWEBENGINE_DISABLE_SANDBOX") ||
           qgetenv("QTWEBENGINE_CHROMIUM_FLAGS").split(' ').contains("--no-sandbox");
}

bool apparmorRestricts() {
    QFile f("/proc/sys/kernel/apparmor_restrict_unprivileged_userns");
    return f.open(QIODevice::ReadOnly) && f.readAll().trimmed() == "1";
}

// Asks for the administrator's password (pkexec) and loads the profile. Empty: done; else what went wrong.
QString addProfile(const std::string& profile) {
    QProcess p;
    // The AppImage's own libraries are not for the system's programs.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("LD_LIBRARY_PATH");
    p.setProcessEnvironment(env);
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start("pkexec", {"/bin/sh", "-c",
                       "umask 022; printf %s \"$2\" > \"$1\" && apparmor_parser -r \"$1\" || { rm -f \"$1\"; exit 1; }",
                       "sh", kProfileFile, QString::fromStdString(profile)});
    QEventLoop wait;
    QObject::connect(&p, &QProcess::finished, &wait, &QEventLoop::quit);
    QObject::connect(&p, &QProcess::errorOccurred, &wait, &QEventLoop::quit);
    if (p.state() != QProcess::NotRunning) wait.exec();
    if (p.error() == QProcess::FailedToStart) return "pkexec did not start.";
    if (p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0) return {};
    const QString said = QString::fromUtf8(p.readAll()).trimmed();
    return said.isEmpty() ? "The permission was not given." : said;
}

}  // namespace

bool webSandboxWorks() { return qEnvironmentVariableIsEmpty("APPIMAGE") || switchedOff() || namespacesWork(); }

void startWebEngine() {
    QWebEngineProfile::defaultProfile();
#ifdef FUGUE_RELEASE
    closeOwnMemory();  // it holds a bearer token
#endif
}

bool webPagesSandboxed() {
    if (switchedOff() || QFile::exists("/.flatpak-info")) return true;
    const QString own = QFile::symLinkTarget("/proc/self/ns/user");
    const QByteArray parent = "\nPPid:\t" + QByteArray::number(getpid()) + "\n";
    for (const QString& pid : QDir("/proc").entryList({"[0-9]*"}, QDir::Dirs)) {
        QFile status("/proc/" + pid + "/status"), command("/proc/" + pid + "/cmdline");
        if (!status.open(QIODevice::ReadOnly) || !status.readAll().contains(parent)) continue;
        if (!command.open(QIODevice::ReadOnly)) continue;
        const QByteArrayList args =
            command.readAll().replace('\0', ' ').split(' ');  // Chromium rewrites it with spaces
        // The other one starts what Chromium does not sandbox this way, such as the GPU process.
        if (!args.contains("--type=zygote") || args.contains("--no-zygote-sandbox")) continue;
        const QString its = QFile::symLinkTarget("/proc/" + pid + "/ns/user");
        return !its.isEmpty() && its != own;
    }
    return false;
}

int webSandboxRefused(int argc, char** argv, bool window) {
    const QString what = "This system does not let Fugue put web pages in a sandbox.";
    const QString why =
        "Chat and many game windows are web pages that come from the game server. Without the sandbox they could reach "
        "your files and sign-ins, so Fugue does not start.";
    const QString otherwise = "The system has to allow unprivileged user namespaces.";
    const std::string profile =
        apparmorRestricts() ? webSandboxProfile(qgetenv("APPIMAGE").toStdString()) : std::string();
    std::fprintf(stderr, "fugue: %s\n%s\n%s\n", qPrintable(what), qPrintable(why), qPrintable(otherwise));
    if (!profile.empty())
        std::fprintf(stderr, "Or save this as %s and run: sudo apparmor_parser -r %s\n\n%s", kProfileFile, kProfileFile,
                     profile.c_str());
    if (!window) return 1;

    std::unique_ptr<QApplication> app;
    if (!qApp) app = std::make_unique<QApplication>(argc, argv);
    const bool canAdd = !profile.empty() && !QStandardPaths::findExecutable("pkexec").isEmpty();
    QMessageBox box(QMessageBox::Warning, "Fugue", what);
    box.setInformativeText(canAdd
                               ? why +
                                     "\n\nFugue can add a permission for this file to the system. This needs an "
                                     "administrator's password, once. If you move or rename the file, Fugue asks again."
                               : why + "\n\n" + otherwise);
    QPushButton* add = canAdd ? box.addButton("Add permission", QMessageBox::AcceptRole) : nullptr;
    box.addButton(QMessageBox::Close);
    if (!profile.empty()) box.setDetailedText(QString("%1\n\n%2").arg(kProfileFile, QString::fromStdString(profile)));
    box.exec();
    if (!add || box.clickedButton() != add) return 1;
    const QString wrong = addProfile(profile);
    if (wrong.isEmpty())
        QMessageBox::information(nullptr, "Fugue", "The permission was added. Please start Fugue again.");
    else
        QMessageBox::warning(nullptr, "Fugue", "The permission could not be added.\n\n" + wrong);
    return wrong.isEmpty() ? 0 : 1;
}
#else
bool webSandboxWorks() { return true; }
bool webPagesSandboxed() { return true; }
void startWebEngine() {
#ifdef FUGUE_RELEASE
    closeOwnMemory();  // it holds a bearer token
#endif
}
int webSandboxRefused(int, char**, bool) { return 1; }
#endif

}  // namespace fugue
