// Files the world gives the player: a "Save As" window for each of ftp() and run(), one at a time, as DreamSeeker shows.
// Before it a run() file that may be opened (shell/fileopener.h) gets a question, whether to save or to open it.
// The files of the world's pages (shell/pagefiles.h) wait in the same line, but have a share of their own of what may
// wait, so that a page cannot push out a file of the world.
//
// The window in which the player chooses a file for a page takes its turn with these: a file that arrives meanwhile
// waits, and while one of the others is up a page gets no such window.
#pragma once
#include <QByteArray>
#include <QDialog>
#include <QFileDialog>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <deque>
#include <functional>
#include "shell/fileopener.h"

class QUrl;
class QWidget;

namespace fugue::shell {

// What a file is called in the window: the last part of the world's name for it, without what a file name may not hold.
QString safeFileName(const QString& name);

// What a file window shows for the `accept` list of a page: the page's types, if it names any that are known, and all files.
QStringList acceptFilters(const QStringList& accept);

constexpr qsizetype kMaxPageFile = 64 << 20;  // the largest file a page may give, and the most of them that may wait

constexpr int kOpenDelayMs = 700;  // Open does not answer yet: the player may be typing or clicking in the game

class FileSaver : public QObject {
    Q_OBJECT
public:
    // `dir` is where the player saves, `copies` where the opened files are (OpenedFiles); empty for the usual places.
    explicit FileSaver(QWidget* anchor, QString dir = {}, QString copies = {}, QObject* parent = nullptr);
    ~FileSaver() override { endChoice(); }
    // `action` is what the world wants done with it: "ftp" or "run".
    void offer(const QString& name, const QByteArray& data, const QString& action = QStringLiteral("ftp"));
    // A file of a page. `done` is called when it has had its window, or gets none: did the player choose to save it?
    void offerPage(const QString& name, const QByteArray& data, std::function<void(bool saved)> done = {});
    // Tells the player that a file is not to be had. The first one is named; the world may refuse any number, so those of
    // the next seconds are told together.
    void lost(const QString& name, const QString& why);
    void lostPage(const QString& name, const QString& why);
    // Lets the player choose a file, or `several`, for a page, and returns when that window is gone. `accept` is what the
    // page wants to see: file extensions and MIME types. Empty when the player cancels, and at once when a window is up.
    QStringList choose(bool several, const QStringList& accept);
    void endChoice();  // takes that window away
    QFileDialog* choice() const { return choice_; }
    QFileDialog* current() const { return cur_; }
    QDialog* question() const { return ask_; }
    QString currentAction() const { return cur_ || ask_ ? files_.front().action : QString(); }
    // What opens a file; false if it cannot. QDesktopServices::openUrl unless set.
    void setOpener(std::function<bool(const QUrl&)> f) { opener_ = std::move(f); }
    void setQuietForTest(int ms) {
        for (Losses& l : losses_) l.quiet.setInterval(ms);
    }
signals:
    void failed(const QString& html);  // a line for the chat

private:
    struct File {
        QString name;  // as the world gave it
        QByteArray data;
        QString action;  // "page" for one of a page
        std::function<void(bool)> done;
    };
    // The lines about files that are not to be had, for the world's and for those of pages.
    struct Losses {
        QTimer quiet;  // runs after a line
        int untold = 0;
        QString last;
    };
    void add(File f);
    void tell(bool page, const QString& name, const QString& why);
    void showNext();
    void next(bool saved = false);  // the first file is done with
    void ask(const QString& kind);
    void saveAs();
    bool open(const File& f);
    QWidget* anchor_;
    QString dir_;  // where the player last saved or chose one
    std::deque<File> files_;
    bool busy_ = false;  // with the first file: its window is up, or what opens it runs; or with a choice
    QPointer<QFileDialog> cur_, choice_;
    QPointer<QDialog> ask_;
    OpenedFiles copies_;
    std::function<bool(const QUrl&)> opener_;
    Losses losses_[2];
};

}  // namespace fugue::shell
