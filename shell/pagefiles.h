// The files between pages and the player.
//
// Files that pages give the player: a link with `download`, a blob: or data: URL, an attachment or a file the browser
// cannot show, the Save entries of the browser's right-click menu, and showSaveFilePicker, which browserpane.cpp replaces.
// Each is taken into a private folder and then gets the "Save As" window of FileSaver, like a file of ftp().
//
// A page can ask without the player, so a pane has one file at a time, from the request to the end of its window, and
// after one that was not saved it must wait, unless the player clicked in the pane since. A page the player cannot see
// gets no window.
//
// Files that pages ask the player for, by <input type=file> or showOpenFilePicker: a window of FileSaver too, which goes
// when the page goes. The browser lets a page ask for 5 seconds after a click or key of the player; after a cancelled
// choice the page needs another one.
#pragma once
#include <QDeadlineTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <memory>
#include "shell/filesaver.h"

class QWebEngineDownloadRequest;
class QWebEngineProfile;

namespace fugue::shell {

class BrowserPane;

class PageFiles : public QObject {
    Q_OBJECT
public:
    // For every pane of this profile. Without a saver, and for a pane with another profile, Chromium drops the files.
    explicit PageFiles(QWebEngineProfile* profile, QObject* parent = nullptr);
    ~PageFiles() override;
    void setSaver(FileSaver* s) { saver_ = s; }
    // Tells the player that a file of this pane is not to be had.
    void refuse(BrowserPane* pane, const QString& name, const QString& why);
    void refuseTooLarge(BrowserPane* pane, const QString& name);
    // For BrowserPane::choose. Does not return while the window is up.
    QStringList choose(BrowserPane* pane, bool several, const QStringList& accept);
    void endChoice() {
        if (saver_) saver_->endChoice();
    }
    void setForgetForTest(int ms) { forgetMs_ = ms; }
    QString folder() const { return dir_ ? dir_->path() : QString(); }  // where they arrive; empty before the first

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    struct Pane {
        bool busy = false;
        bool toldUnseen = false;
        int unsaved = 0;  // files in a row that were not saved
        QDeadlineTimer pause;
        QDeadlineTimer clicked;  // runs after a click or key of the player that no file has used up
        bool cancelled = false;  // the last choice came to nothing, and the player has not clicked or typed since
    };
    struct Arriving {
        const BrowserPane* of;  // to compare with, as it may be on its way out
        QPointer<BrowserPane> pane;
        QString name, path;
    };
    void take(QWebEngineDownloadRequest* d);
    void giveUpSaving(BrowserPane* pane);
    void end(QWebEngineDownloadRequest* d, const QString& why);  // `why` is empty when all of it is here
    void over(BrowserPane* pane, bool saved);
    bool endAll(BrowserPane* pane, const QString& why);
    Pane& state(BrowserPane* pane);
    QHash<BrowserPane*, Pane> panes_;
    QHash<QWebEngineDownloadRequest*, Arriving> arriving_;
    QPointer<FileSaver> saver_;
    std::unique_ptr<QTemporaryDir> dir_;
    int serial_ = 0, forgetMs_ = 180000;
};

}  // namespace fugue::shell
