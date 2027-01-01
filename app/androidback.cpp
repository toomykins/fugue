#include "app/androidback.h"
#ifdef Q_OS_ANDROID
#include <QApplication>
#include <QDialog>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <atomic>
#include "app/backdecision.h"
#include "shell/compactmode.h"
#include "shell/androidpopups.h"

namespace fugue::app {
namespace {
std::atomic<bool> g_gameActive{false};  // read on the Android UI thread, written on the GUI thread
std::atomic<bool> g_confirmOpen{false};
QPointer<QWidget> g_gameWindow;         // GUI thread only
QPointer<QMessageBox> g_confirm;        // GUI thread only

// GUI thread. A Qt::Dialog window: Qt's Android window code shows the system bars again for a regular top-level window
// (QAndroidPlatformWindow::updateSystemUiVisibility -> showNormal) but skips Popup/Dialog/Sheet windows, so the immersive
// fullscreen stays. (The Logs viewer is the same kind of window.)
void showConfirm() {
    if (g_confirm) return;
    // Over a modal window that is up (and could not be closed by Back), not behind it: a child of a non-modal window under a modal one
    // would be blocked by it.
    QWidget* parent = QApplication::activeModalWidget();
    if (!parent) parent = g_gameWindow.data();
    auto* box = new QMessageBox(QMessageBox::Question, QStringLiteral("Fugue"), QStringLiteral("Disconnect and quit?"),
                                QMessageBox::NoButton, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    QPushButton* quit = box->addButton(QStringLiteral("Quit"), QMessageBox::AcceptRole);
    QPushButton* cancel = box->addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
    box->setDefaultButton(cancel);
    box->setEscapeButton(cancel);
    box->setStyleSheet(QStringLiteral("QPushButton { min-height: 48px; min-width: 110px; }"));
    g_confirm = box;
    g_confirmOpen = true;
    QObject::connect(box, &QDialog::finished, qApp, [box, quit](int) {
        g_confirmOpen = false;
        if (box->clickedButton() == quit) {
            QCoreApplication::quit();
        }
    });
    box->open();  // not exec(): the game keeps running behind it
}
// GUI thread. Back with a QMenu (or other Qt popup) open closes that; with a modal Qt window such as the Logs viewer open it
// closes that (a QDialog is rejected); only with neither does it ask to quit.
void closeWhatIsOpenOrConfirm() {
    if (QWidget* popup = QApplication::activePopupWidget()) {
        popup->close();
        return;
    }
    QWidget* modal = QApplication::activeModalWidget();
    if (modal && modal != g_gameWindow.data() && modal != g_confirm.data()) {
        if (auto* d = qobject_cast<QDialog*>(modal)) d->reject();
        else modal->close();
        return;
    }
    showConfirm();
}
}  // namespace

void androidBackSetGameWindow(QWidget* window) {
    g_gameWindow = window;
    g_gameActive = window != nullptr;
    if (window)
        QObject::connect(window, &QObject::destroyed, qApp, [] { g_gameActive = false; });
}

bool androidBackHandle() {
    if (!qApp) return false;  // Back can arrive before the QApplication exists or after it is gone
    const bool popup = shell::androidHasOpenPopup();
    const bool confirm = g_confirmOpen.load();
    const bool game = g_gameActive.load();
    const bool pageList = shell::compact::pageListOpen();  // set by the page itself (it posts list-open / list-closed)
    const BackDecision d = decideBack(popup, confirm, game, pageList);
    switch (d) {
        case BackDecision::Pass: return false;
        case BackDecision::ClosePopup:
            QMetaObject::invokeMethod(qApp, [] { shell::androidCloseTopPopupByPlayer("back"); }, Qt::QueuedConnection);
            return true;
        case BackDecision::CancelConfirm:
            QMetaObject::invokeMethod(qApp, [] { if (g_confirm) g_confirm->reject(); }, Qt::QueuedConnection);
            return true;
        case BackDecision::ClosePageList:
            // Consumed at once (this is the Android UI thread and must answer now); the page closes on the GUI thread. If the
            // page was already gone the flag is cleared there, so a stale flag swallows one Back at most.
            QMetaObject::invokeMethod(qApp, [] {
                if (g_gameWindow) QMetaObject::invokeMethod(g_gameWindow.data(), "closeCompactPageList");
                else shell::compact::setPageListOpen(false);
            }, Qt::QueuedConnection);
            return true;
        case BackDecision::ConfirmQuit:
            QMetaObject::invokeMethod(qApp, [] { closeWhatIsOpenOrConfirm(); }, Qt::QueuedConnection);
            return true;
    }
    return false;
}

}  // namespace fugue::app
#endif
