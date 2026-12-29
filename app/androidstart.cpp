// Android start screen: touch-sized Qt Widgets dialog for server address and BYOND sign-in.
// The password lives only in memory for one signIn() call and is never saved or logged. Settings store only the
// server address and account name under <AppDataLocation>/settings.ini.
#include "app/androidstart.h"
#include "app/androiddiag.h"
#include "account/keyblock.h"
#include "account/login.h"
#include "account/records.h"
#include "pager/signin.h"
#include "pager/target.h"
#include "shell/paste.h"
#include <QClipboard>
#include <QCloseEvent>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScroller>
#include <QSettings>
#include <QSizePolicy>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <cstdio>
#include <memory>
#include <string>

namespace fugue::app {
namespace {

QString savedAccountSpelling(const QString& keyPath, const std::string& account) {
    QFile f(keyPath);
    if (f.open(QIODevice::ReadOnly)) {
        const std::string raw = f.readAll().toStdString();
        for (const std::string& name : account::keyNames(raw))
            if (account::ckey(name) == account::ckey(account)) return QString::fromStdString(name);
    }
    return QString::fromStdString(account);
}

class AndroidStartDialog : public QDialog {
public:
    explicit AndroidStartDialog(const QString& stateDir, QWidget* parent = nullptr)
        : QDialog(parent), stateDir_(stateDir), settingsPath_(QDir(stateDir).filePath("settings.ini")),
          keyTxtPath_(QDir(stateDir).filePath("key.txt")) {
        QDir().mkpath(stateDir_);
        setWindowTitle(QStringLiteral("Fugue"));
        setModal(true);

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(8, 8, 8, 8);
        outer->setSpacing(6);
        scrollArea_ = new QScrollArea(this);
        scrollArea_->setWidgetResizable(true);
        scrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scrollArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        scrollArea_->setFrameShape(QFrame::NoFrame);
        scrollArea_->setMinimumHeight(60);
        outer->addWidget(scrollArea_, 1);
        // Qt Widgets on Android receives synthesized mouse events for touch drags; this makes the viewport drag-scroll
        // with kinetic movement. Fields remain tappable/editable because they receive their own press/drag events.
        QScroller::grabGesture(scrollArea_->viewport(), QScroller::LeftMouseButtonGesture);

        auto* content = new QWidget(scrollArea_);
        content->setAutoFillBackground(true);
        scrollArea_->setWidget(content);
        auto* layout = new QVBoxLayout(content);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(6);

        auto* header = new QHBoxLayout();
        header->setContentsMargins(0, 0, 0, 0);
        header->setSpacing(10);
        auto* title = new QLabel(QStringLiteral("Fugue"), content);
        QFont titleFont = title->font();
        titleFont.setBold(true);
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.2);
        title->setFont(titleFont);
        header->addWidget(title);
        auto* subtitle = new QLabel(QStringLiteral("Connect to a BYOND server"), content);
        header->addWidget(subtitle);
        header->addStretch(1);
        logsBtn_ = new QPushButton(QStringLiteral("Logs"), content);
        logsBtn_->setMinimumHeight(40);
        logsBtn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        logsBtn_->setToolTip(QStringLiteral("View logs to copy and share; logs may be copied wholesale"));
        header->addWidget(logsBtn_);
        layout->addLayout(header);

        if (androidDiagPreviousRunCrashed(stateDir_)) {
            // The platform's reason (CRASH_NATIVE, ANR, LOW_MEMORY, SIGNALED, ...) when Android 11+ named one; the Logs text it
            // points to now carries the previous run (exit reason, trace excerpt, the tail of its log).
            const QString why = androidDiagPreviousRunReason();
            auto* crashNote = new QLabel(why.isEmpty() ? QStringLiteral("Previous run ended unexpectedly - tap Logs, then Copy to share it")
                                                       : QStringLiteral("Previous run ended unexpectedly (%1) - tap Logs, then Copy to share it").arg(why),
                                         content);
            crashNote->setWordWrap(true);
            crashNote->setStyleSheet(QStringLiteral("color: #b00020;"));
            layout->addWidget(crashNote);
        }

        auto* form = new QGridLayout();
        form->setContentsMargins(0, 0, 0, 0);
        form->setHorizontalSpacing(8);
        form->setVerticalSpacing(6);
        form->setColumnStretch(1, 1);
        serverEdit_ = shell::wirePaste(new QLineEdit(content));
        serverEdit_->setPlaceholderText(QStringLiteral("host:port"));
        serverEdit_->setMinimumHeight(42);
        accountEdit_ = shell::wirePaste(new QLineEdit(content));
        accountEdit_->setPlaceholderText(QStringLiteral("Your BYOND key (ckey)"));
        accountEdit_->setInputMethodHints(Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
        accountEdit_->setMinimumHeight(42);
        passEdit_ = shell::wirePaste(new QLineEdit(content));
        passEdit_->setEchoMode(QLineEdit::Password);
        passEdit_->setPlaceholderText(QStringLiteral("Not saved; sent only to BYOND"));
        passEdit_->setMinimumHeight(42);
        auto addRow = [&](int row, const QString& text, QWidget* field) {
            auto* label = new QLabel(text, content);
            label->setBuddy(field);
            label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            form->addWidget(label, row, 0);
            form->addWidget(field, row, 1);
        };
        addRow(0, QStringLiteral("Server address"), serverEdit_);
        addRow(1, QStringLiteral("BYOND account"), accountEdit_);
        addRow(2, QStringLiteral("Password"), passEdit_);
        layout->addLayout(form);

        auto* note = new QLabel(
            QStringLiteral("Note: /vg/station requires a BYOND account. Guest connections may be refused or limited."),
            content);
        note->setWordWrap(true);
        note->setStyleSheet(QStringLiteral("color: #555555;"));
        layout->addWidget(note);

        status_ = new QLabel(content);
        status_->setWordWrap(true);
        status_->setVisible(false);  // takes layout height only when it has text
        layout->addWidget(status_);

        layout->addStretch(1);

        // Pinned button row: stays visible below the scroll area even when the IME shrinks the viewport.
        auto* buttons = new QHBoxLayout();
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(6);
        signInBtn_ = new QPushButton(QStringLiteral("Sign in and connect"), this);
        signInBtn_->setDefault(true);
        signInBtn_->setMinimumHeight(44);
        signInBtn_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttons->addWidget(signInBtn_, 2);
        guestBtn_ = new QPushButton(QStringLiteral("Play as guest"), this);
        guestBtn_->setMinimumHeight(44);
        guestBtn_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        buttons->addWidget(guestBtn_, 1);
        cancelBtn_ = new QPushButton(QStringLiteral("Cancel"), this);
        cancelBtn_->setMinimumHeight(44);
        buttons->addWidget(cancelBtn_);
        outer->addLayout(buttons);

        QScreen* scr = screen();
        if (!scr) scr = QGuiApplication::primaryScreen();
        int maxW = 560, maxH = 340;
        if (scr) {
            const QRect avail = scr->availableGeometry();
            maxW = qMax(240, avail.width() - 24);
            maxH = qMax(180, avail.height() - 24);
        }
        setMinimumWidth(qMin(320, maxW));
        setMaximumWidth(maxW);
        setMaximumHeight(maxH);
        const int dialogW = qMin(520, maxW);
        const int dialogH = qMin(maxH, qMax(180, sizeHint().height()));
        resize(dialogW, dialogH);

        QSettings settings(settingsPath_, QSettings::IniFormat);
        QString server = settings.value(QStringLiteral("server"), QStringLiteral("game.ss13.moe:7777")).toString();
        if (server.trimmed().isEmpty()) server = QStringLiteral("game.ss13.moe:7777");
        serverEdit_->setText(server);
        accountEdit_->setText(settings.value(QStringLiteral("account")).toString());

        connect(signInBtn_, &QPushButton::clicked, this, [this] { submitSignIn(); });
        connect(guestBtn_, &QPushButton::clicked, this, [this] { submitGuest(); });
        connect(cancelBtn_, &QPushButton::clicked, this, [this] { reject(); });
        connect(passEdit_, &QLineEdit::returnPressed, this, [this] { submitSignIn(); });
        connect(logsBtn_, &QPushButton::clicked, this, [this] { openLogs(); });
    }

    ~AndroidStartDialog() override {
        clearPassword();
        if (signThread_) {
            if (signThread_->isRunning()) signThread_->wait();
            delete signThread_;
            signThread_ = nullptr;
        }
    }

    AndroidStartResult result() const { return result_; }

    void reject() override {
        if (busy_) return;
        clearPassword();
        QDialog::reject();
    }

protected:
    void closeEvent(QCloseEvent* e) override {
        if (busy_) {
            e->ignore();
            return;
        }
        clearPassword();
        QDialog::closeEvent(e);
    }

private:
    void clearPassword() { passEdit_->clear(); }

    void revealStatus() {
        if (!scrollArea_ || !status_) return;
        if (QWidget* content = scrollArea_->widget()) {
            if (QLayout* layout = content->layout()) layout->activate();
        }
        QTimer::singleShot(0, this, [this] {
            if (scrollArea_ && status_ && status_->isVisibleTo(this))
                scrollArea_->ensureWidgetVisible(status_, 0, 8);
        });
    }

    void showError(const QString& text) {
        status_->setStyleSheet(QStringLiteral("color: #b00020;"));
        status_->setText(text);
        status_->setVisible(true);
        revealStatus();
    }

    void openLogs() {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Fugue logs"));
        dlg.setModal(true);
        QScreen* scr = screen();
        if (!scr) scr = QGuiApplication::primaryScreen();
        int maxW = 560, maxH = 340;
        if (scr) {
            const QRect avail = scr->availableGeometry();
            maxW = qMax(240, avail.width() - 24);
            maxH = qMax(180, avail.height() - 24);
        }
        dlg.setMinimumWidth(qMin(320, maxW));
        dlg.setMaximumWidth(maxW);
        dlg.setMaximumHeight(maxH);
        auto* lay = new QVBoxLayout(&dlg);
        lay->setContentsMargins(8, 8, 8, 8);
        lay->setSpacing(6);
        auto* view = shell::wirePaste(new QPlainTextEdit(&dlg));
        view->setReadOnly(true);
        const QString logText = androidDiagReadTail(stateDir_, 400);
        if (logText.contains(QStringLiteral("Crash trace")))
            dlg.setWindowTitle(QStringLiteral("Fugue logs - Crash trace"));
        view->setPlainText(logText);
        QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        view->setFont(mono);
        lay->addWidget(view, 1);
        QScroller::grabGesture(view->viewport(), QScroller::LeftMouseButtonGesture);
        auto* buttons = new QHBoxLayout();
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(6);
        auto* copyBtn = new QPushButton(QStringLiteral("Copy"), &dlg);
        copyBtn->setMinimumHeight(44);
        copyBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        copyBtn->setToolTip(QStringLiteral("Copy the entire shown log text; logs may be copied wholesale"));
        auto* closeBtn = new QPushButton(QStringLiteral("Close"), &dlg);
        closeBtn->setMinimumHeight(44);
        buttons->addWidget(copyBtn, 1);
        buttons->addWidget(closeBtn);
        lay->addLayout(buttons);
        connect(copyBtn, &QPushButton::clicked, &dlg, [view, copyBtn] {
            QGuiApplication::clipboard()->setText(view->toPlainText());
            copyBtn->setText(QStringLiteral("Copied"));
        });
        connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
        dlg.resize(qMin(520, maxW), qMin(maxH, qMax(240, sizeHint().height() + 120)));
        dlg.exec();
    }

    void setBusy(bool busy) {
        busy_ = busy;
        serverEdit_->setEnabled(!busy);
        accountEdit_->setEnabled(!busy);
        passEdit_->setEnabled(!busy);
        signInBtn_->setEnabled(!busy);
        guestBtn_->setEnabled(!busy);
        cancelBtn_->setEnabled(!busy);
        logsBtn_->setEnabled(!busy);
        if (busy) {
            status_->setStyleSheet(QStringLiteral("color: #333333;"));
            status_->setText(QStringLiteral("Signing in to BYOND..."));
            status_->setVisible(true);
            revealStatus();
        }
    }

    void saveSettings(const std::string& target, const QString& account) {
        QSettings settings(settingsPath_, QSettings::IniFormat);
        settings.setValue(QStringLiteral("server"), QString::fromStdString(target));
        settings.setValue(QStringLiteral("account"), account.trimmed());
        settings.sync();
    }

    bool parseServer(std::string* target) {
        std::string err;
        auto parsed = pager::parseTarget(serverEdit_->text().trimmed().toStdString(), &err);
        if (!parsed) {
            showError(QString::fromStdString(err));
            return false;
        }
        *target = *parsed;
        return true;
    }

    void submitGuest() {
        if (busy_) return;
        std::string target;
        if (!parseServer(&target)) return;
        clearPassword();
        saveSettings(target, accountEdit_->text().trimmed());
        result_.action = AndroidStartResult::Guest;
        result_.target = target;
        result_.account.clear();
        result_.keyTxtPath = keyTxtPath_.toStdString();
        accept();
    }

    void submitSignIn() {
        if (busy_) return;
        std::string target;
        if (!parseServer(&target)) return;
        const QString accountText = accountEdit_->text().trimmed();
        if (accountText.isEmpty()) {
            showError(QString::fromStdString(pager::plainSignInMessage(pager::SignInFailure::MissingInput)));
            return;
        }
        const std::string account = accountText.toStdString();
        const std::string keyPath = keyTxtPath_.toStdString();
        if (passEdit_->text().isEmpty()) {
            std::string why;
            if (QFileInfo::exists(keyTxtPath_) &&
                account::mintLocalAccountLogin(account, keyPath, "", &why).has_value()) {
                const QString spelled = savedAccountSpelling(keyTxtPath_, account);
                qputenv("FUGUE_KEYTXT", keyTxtPath_.toUtf8());
                saveSettings(target, spelled);
                result_.action = AndroidStartResult::Connect;
                result_.target = target;
                result_.account = spelled.toStdString();
                result_.keyTxtPath = keyPath;
                accept();
                return;
            }
            showError(QStringLiteral("No saved sign-in for this account. Enter your BYOND password."));
            return;
        }

        // Run the blocking hub sign-in off the UI thread; keep the password only in this one worker's memory.
        auto secret = std::make_shared<std::string>(passEdit_->text().toStdString());
        passEdit_->clear();
        auto result = std::make_shared<pager::SignInResult>();
        setBusy(true);
        QThread* thread = QThread::create([account, keyPath, secret, result]() {
            *result = pager::signIn(account, *secret, keyPath);
            secret->assign(secret->size(), '\0');
        });
        signThread_ = thread;
        connect(thread, &QThread::finished, this, [this, thread, result, target]() {
            if (signThread_ == thread) signThread_ = nullptr;
            thread->deleteLater();
            const pager::SignInResult r = *result;
            if (!r.ok) {
                setBusy(false);
                showError(QString::fromStdString(pager::plainSignInMessage(r.failure)));
                return;
            }
            const QString keyPath = QString::fromStdString(r.keyTxtPath.empty() ? keyTxtPath_.toStdString()
                                                                                 : r.keyTxtPath);
            qputenv("FUGUE_KEYTXT", keyPath.toUtf8());
            saveSettings(target, QString::fromStdString(r.account));
            result_.action = AndroidStartResult::Connect;
            result_.target = target;
            result_.account = r.account;
            result_.keyTxtPath = keyPath.toStdString();
            setBusy(false);
            accept();
        });
        thread->start();
    }

    QString stateDir_;
    QString settingsPath_;
    QString keyTxtPath_;
    QScrollArea* scrollArea_ = nullptr;
    QLineEdit* serverEdit_ = nullptr;
    QLineEdit* accountEdit_ = nullptr;
    QLineEdit* passEdit_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* logsBtn_ = nullptr;
    QPushButton* signInBtn_ = nullptr;
    QPushButton* guestBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QThread* signThread_ = nullptr;
    bool busy_ = false;
    AndroidStartResult result_;
};

}  // namespace

AndroidStartResult runAndroidStartDialog(const QString& stateDir) {
    AndroidStartDialog dialog(stateDir);
    dialog.exec();
    return dialog.result();
}

}  // namespace fugue::app
