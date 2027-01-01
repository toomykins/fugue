#include "shell/pagefiles.h"
#include <QFile>
#include <QKeyEvent>
#include <QWebEngineDownloadRequest>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <algorithm>
#include "shell/browserpane.h"
#include "shell/pagecall.h"

namespace fugue::shell {

namespace {
constexpr int kPauseMs = 3000, kMaxPauseMs = 300000;
constexpr int kClickMs = 10000;  // how long a click allows a file: a page may need a while to make one
}  // namespace

PageFiles::PageFiles(QWebEngineProfile* profile, QObject* parent) : QObject(parent) {
    connect(profile, &QWebEngineProfile::downloadRequested, this, &PageFiles::take);
}

PageFiles::~PageFiles() {
    endChoice();
    saver_.clear();
    for (QWebEngineDownloadRequest* d : arriving_.keys()) end(d, tr("the game window closed"));
}

PageFiles::Pane& PageFiles::state(BrowserPane* pane) {
    if (!panes_.contains(pane)) {
        connect(pane, &QObject::destroyed, this, [this, pane] {
            panes_.remove(pane);
            endAll(pane, tr("its window was closed"));
        });
        // The new page is not to wait because of what the old one left unfinished.
        connect(pane, &BrowserPane::pageReplaced, this, [this, pane] {
            const Pane before = panes_[pane];
            if (endAll(pane, tr("its page was replaced"))) {
                panes_[pane] = before;
                panes_[pane].busy = false;
            }
        });
        for (QObject* o : pane->findChildren<QWidget*>()) o->installEventFilter(this);
        pane->installEventFilter(this);
    }
    return panes_[pane];
}

bool PageFiles::endAll(BrowserPane* pane, const QString& why) {
    bool any = false;
    for (QWebEngineDownloadRequest* d : arriving_.keys())
        if (arriving_[d].of == pane) {
            end(d, why);
            any = true;
        }
    return any;
}

// The player's own clicks and keys in a pane, as Qt delivers them; the page has no part in this.
bool PageFiles::eventFilter(QObject* o, QEvent* e) {
    bool click = false, enter = false;  // a click or key; one that a page takes for a click
    switch (e->type()) {
        case QEvent::ChildPolished:
            if (QObject* child = static_cast<QChildEvent*>(e)->child(); child->isWidgetType())
                child->installEventFilter(this);
            break;
        case QEvent::KeyPress: {
            const auto* k = static_cast<QKeyEvent*>(e);
            click = !k->isAutoRepeat();
            enter = click && (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter || k->key() == Qt::Key_Space);
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::TouchBegin: click = true; break;
        case QEvent::MouseButtonRelease: click = enter = true; break;
        default: break;
    }
    if (!click) return false;
    for (; o; o = o->parent())
        if (auto* pane = qobject_cast<BrowserPane*>(o); pane && panes_.contains(pane)) {
            panes_[pane].cancelled = false;
            if (enter) panes_[pane].clicked.setRemainingTime(kClickMs);
        }
    return false;
}

QStringList PageFiles::choose(BrowserPane* pane, bool several, const QStringList& accept) {
    if (!saver_ || !PageCall::allowed(pane) || state(pane).cancelled) return {};
    const QPointer<PageFiles> self(this);
    const QPointer<BrowserPane> asking(pane);
    const QPointer<FileSaver> saver(saver_);
    PageCall call(pane, [saver] {
        if (saver) saver->endChoice();
    });
    QStringList files = saver->choose(several, accept);
    if (call.gone()) files.clear();
    if (self && asking && files.isEmpty()) state(pane).cancelled = true;
    return files;
}

void PageFiles::refuse(BrowserPane* pane, const QString& name, const QString& why) {
    if (!saver_) return;
    if (!pane || seen(pane)) return saver_->lostPage(name, why);
    if (!std::exchange(state(pane).toldUnseen, true)) saver_->lostPage(name, tr("its page is not shown"));
}

void PageFiles::refuseTooLarge(BrowserPane* pane, const QString& name) {
    refuse(pane, name, tr("it is larger than %1 MB").arg(kMaxPageFile >> 20));
}

// Chromium drops a download that nobody accepts here.
void PageFiles::take(QWebEngineDownloadRequest* d) {
    auto* pane = d->page() ? qobject_cast<BrowserPane*>(d->page()->parent()) : nullptr;
    if (!pane) return;
    pane->becameDownload(d->url());
    if (!saver_) return;
    const QString name = d->downloadFileName();
    if (!seen(pane)) return refuse(pane, name, {});
    Pane& s = state(pane);
    if (d->isSavePageDownload()) giveUpSaving(pane);
    if (s.busy) return refuse(pane, name, tr("another file of that page is waiting"));
    if (!s.pause.hasExpired() && s.clicked.hasExpired())
        return refuse(pane, name, tr("the last file of that page was not saved a moment ago"));
    if (d->totalBytes() > kMaxPageFile) return refuseTooLarge(pane, name);
    if (!dir_) dir_ = std::make_unique<QTemporaryDir>();  // readable by its owner only
    if (!dir_->isValid()) {
        dir_.reset();
        return refuse(pane, name, tr("there is no folder to keep it in"));
    }
    s.busy = true;
    s.clicked = {};
    QString file = QString::number(++serial_);
    if (d->isSavePageDownload()) {  // the menu's "Save page": in one file, not one with a folder beside it
        d->setSavePageFormat(QWebEngineDownloadRequest::MimeHtmlSaveFormat);
        file += ".mhtml";
    }
    arriving_[d] = {pane, pane, name, dir_->filePath(file)};
    d->setDownloadDirectory(dir_->path());
    d->setDownloadFileName(file);
    connect(d, &QWebEngineDownloadRequest::receivedBytesChanged, this, [this, d] {
        if (d->receivedBytes() > kMaxPageFile) end(d, tr("it is larger than %1 MB").arg(kMaxPageFile >> 20));
    });
    connect(d, &QWebEngineDownloadRequest::stateChanged, this, [this, d](QWebEngineDownloadRequest::DownloadState st) {
        if (st == QWebEngineDownloadRequest::DownloadCompleted)
            end(d, {});
        else if (st != QWebEngineDownloadRequest::DownloadInProgress)
            end(d, tr("it did not arrive completely"));
    });
    d->accept();
}

// The browser never finishes saving a page when it is asked for the same again meanwhile.
void PageFiles::giveUpSaving(BrowserPane* pane) {
    for (QWebEngineDownloadRequest* d : arriving_.keys()) {
        if (arriving_[d].of != pane || !d->isSavePageDownload()) continue;
        const Arriving a = arriving_.take(d);
        d->disconnect(this);
        d->deleteLater();
        d->cancel();
        QFile::remove(a.path);
        panes_[pane].busy = false;
    }
}

void PageFiles::end(QWebEngineDownloadRequest* d, const QString& why) {
    if (!arriving_.contains(d)) return;
    const Arriving a = arriving_.take(d);
    d->disconnect(this);
    d->deleteLater();
    QString lost = why;
    QByteArray data;
    if (lost.isEmpty()) {
        QFile f(a.path);
        const bool open = f.open(QIODevice::ReadOnly);
        if (f.size() > kMaxPageFile)
            lost = tr("it is larger than %1 MB").arg(kMaxPageFile >> 20);
        else if (!open || (data = f.readAll()).size() != f.size())
            lost = tr("it could not be read");
    } else if (!d->isFinished()) {
        d->cancel();
    }
    QFile::remove(a.path);
    QFile::remove(a.path + ".download");  // what Chromium calls it until it is complete
    if (!lost.isEmpty()) {
        over(a.pane, false);
        if (saver_) saver_->lostPage(a.name, lost);
        return;
    }
    if (!saver_) return over(a.pane, false);
    const QPointer<PageFiles> self(this);
    saver_->offerPage(a.name, data, [self, pane = a.pane](bool saved) {
        if (self) self->over(pane, saved);
    });
}

void PageFiles::over(BrowserPane* pane, bool saved) {
    const auto it = panes_.find(pane);
    if (it == panes_.end()) return;
    it->busy = false;
    it->clicked = {};
    const bool longAgo = QDeadlineTimer::current().deadline() - it->pause.deadline() > forgetMs_;
    if (saved || longAgo) it->unsaved = 0;
    if (saved) return;
    it->unsaved = std::min(it->unsaved + 1, 10);
    it->pause.setRemainingTime(std::min(kPauseMs << (it->unsaved - 1), kMaxPauseMs));
}

}  // namespace fugue::shell
