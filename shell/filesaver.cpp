#include "shell/filesaver.h"
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <utility>
#include "shell/fugueicon.h"

namespace fugue::shell {

namespace {
// What may wait for the player; a world may offer as many as it likes.
constexpr size_t kMaxWaiting = 16;
constexpr qsizetype kMaxWaitingBytes = 256 << 20;
constexpr size_t kMaxWaitingPages = 4;
constexpr int kQuietMs = 10000;

// Save, open or cancel. Not a QMessageBox, whose buttons answer to a plain letter. The result is one of these:
enum Answer { Cancel = QDialog::Rejected, Save = QDialog::Accepted, Open };
class OpenQuestion : public QDialog {
public:
    OpenQuestion(QWidget* parent, const QString& name, const QString& kind, qsizetype size) : QDialog(parent) {
        setObjectName("openQuestion");
        setWindowTitle(FileSaver::tr("File from the game"));
        setWindowIcon(fugueIcon());
        auto* lay = new QVBoxLayout(this);
        const auto line = [&](const QString& text) {
            auto* l = new QLabel(text, this);
            l->setTextFormat(Qt::PlainText);
            lay->addWidget(l);
            return l;
        };
        line(FileSaver::tr("The game server sent a file and asks to open it on this computer."));
        QLabel* n = line({});
        n->setObjectName("openQuestionName");
        QFont bold = n->font();
        bold.setBold(true);
        n->setFont(bold);
        n->setText(QFontMetrics(bold).elidedText(name, Qt::ElideMiddle, 460));
        line(FileSaver::tr("%1, %2").arg(kind, QLocale().formattedDataSize(size)))->setObjectName("openQuestionKind");
        line(FileSaver::tr("Open it only if you expected it."));
        auto* box = new QDialogButtonBox(this);
        QPushButton* save = box->addButton(FileSaver::tr("Save..."), QDialogButtonBox::AcceptRole);
        open_ = box->addButton(FileSaver::tr("Open"), QDialogButtonBox::ActionRole);
        QPushButton* cancel = box->addButton(FileSaver::tr("Cancel"), QDialogButtonBox::RejectRole);
        save->setObjectName("openQuestionSave");
        open_->setObjectName("openQuestionOpen");
        cancel->setObjectName("openQuestionCancel");
        lay->addWidget(box);
        connect(save, &QPushButton::clicked, this, [this] { done(Save); });
        connect(open_, &QPushButton::clicked, this, [this] { done(Open); });
        connect(cancel, &QPushButton::clicked, this, [this] { done(Cancel); });
        open_->setAutoDefault(false);  // Enter is Save's wherever the focus is
        cancel->setAutoDefault(false);
        save->setDefault(true);
        save->setFocus();
        open_->setEnabled(false);
        delay_.setSingleShot(true);
        delay_.setInterval(kOpenDelayMs);
        connect(&delay_, &QTimer::timeout, this, [this] { open_->setEnabled(true); });
        for (QObject* o : {static_cast<QObject*>(this), static_cast<QObject*>(save), static_cast<QObject*>(open_),
                           static_cast<QObject*>(cancel)})
            o->installEventFilter(this);
    }

protected:
    void showEvent(QShowEvent* e) override {
        QDialog::showEvent(e);
        if (!open_->isEnabled()) delay_.start();
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        const bool key = e->type() == QEvent::KeyPress;
        // Whoever is still typing or clicking has not read the question.
        if ((key || e->type() == QEvent::MouseButtonPress) && delay_.isActive()) delay_.start();
        if (key) {
            const int k = static_cast<QKeyEvent*>(e)->key();
            if (static_cast<QKeyEvent*>(e)->isAutoRepeat()) return true;  // a key held since the last window
            // The arrows walk in the game; here they would move the focus to Open.
            if (k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down) return true;
        }
        return QDialog::eventFilter(o, e);
    }

private:
    QPushButton* open_;
    QTimer delay_;
};
}  // namespace

QString safeFileName(const QString& name) {
    static const QString bad = QStringLiteral(":*?\"<>|");
    QString n;
    for (QChar c : name.mid(std::max(name.lastIndexOf('/'), name.lastIndexOf('\\')) + 1))
        if (!bad.contains(c) && c.isPrint()) n += c;
    n = n.left(200).trimmed();
    while (!n.isEmpty() && (n[0] == '.' || n[0].isSpace())) n.remove(0, 1);
    return n.isEmpty() ? QStringLiteral("file") : n;
}

QStringList acceptFilters(const QStringList& accept) {
    static const QRegularExpression extension("^\\.[A-Za-z0-9_+-][A-Za-z0-9._+-]{0,31}$");
    const QMimeDatabase db;
    QStringList patterns;
    for (const QString& entry : accept.mid(0, 64)) {
        const QString a = entry.trimmed().toLower();
        if (extension.match(a).hasMatch())
            patterns << '*' + a;
        else if (a.endsWith("/*")) {
            for (const QMimeType& t : db.allMimeTypes())
                if (t.name().startsWith(a.chopped(1))) patterns << t.globPatterns();
        } else if (const QMimeType t = db.mimeTypeForName(a); t.isValid() && !t.isDefault())
            patterns << t.globPatterns();
    }
    patterns.removeDuplicates();
    QStringList filters;
    if (!patterns.isEmpty()) filters << FileSaver::tr("Files that the page asks for (%1)").arg(patterns.join(' '));
    return filters << FileSaver::tr("All files (*)");
}

FileSaver::FileSaver(QWidget* anchor, QString dir, QString copies, QObject* parent)
    : QObject(parent), anchor_(anchor), dir_(std::move(dir)), copies_(std::move(copies)), opener_([](const QUrl& u) {
          return QDesktopServices::openUrl(u);
      }) {
    if (dir_.isEmpty()) dir_ = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    for (const bool page : {false, true}) {
        Losses& l = losses_[page];
        l.quiet.setSingleShot(true);
        l.quiet.setInterval(kQuietMs);
        connect(&l.quiet, &QTimer::timeout, this, [this, &l, page] {
            const int n = std::exchange(l.untold, 0);
            if (!n) return;
            l.quiet.start();
            emit failed(n == 1 ? l.last
                               : (page ? tr("%1 more files from pages of the game were not kept.")
                                       : tr("%1 more files from the game were not kept."))
                                     .arg(n));
        });
    }
}

void FileSaver::lost(const QString& name, const QString& why) { tell(false, name, why); }
void FileSaver::lostPage(const QString& name, const QString& why) { tell(true, name, why); }

void FileSaver::tell(bool page, const QString& name, const QString& why) {
    Losses& l = losses_[page];
    const QString line = (page ? tr("The file %1 from a page of the game was not kept: %2.")
                               : tr("The file %1 from the game was not kept: %2."))
                             .arg(safeFileName(name).toHtmlEscaped(), why.toHtmlEscaped());
    if (l.quiet.isActive()) {
        l.untold++;
        l.last = line;
        return;
    }
    l.quiet.start();
    emit failed(line);
}

void FileSaver::offer(const QString& name, const QByteArray& data, const QString& action) {
    add({name, data, action, {}});
}

void FileSaver::offerPage(const QString& name, const QByteArray& data, std::function<void(bool)> done) {
    add({name, data, QStringLiteral("page"), std::move(done)});
}

void FileSaver::add(File f) {
    const bool page = f.action == "page";
    qsizetype held = f.data.size();
    size_t n = 0;
    for (const File& other : files_)
        if ((other.action == "page") == page) {
            held += other.data.size();
            n++;
        }
    if (n >= (page ? kMaxWaitingPages : kMaxWaiting) || held > (page ? kMaxPageFile : kMaxWaitingBytes)) {
        tell(page, f.name, tr("too many files are waiting"));
        if (f.done) f.done(false);
        return;
    }
    files_.push_back(std::move(f));
    showNext();
}

void FileSaver::showNext() {
    if (busy_ || files_.empty()) return;
    busy_ = true;
#ifdef Q_OS_ANDROID
    // The copy is not under the FileProvider's paths, so no app could open it: a file is only saved.
    const QString kind;
#else
    const File& f = files_.front();
    const QString kind = f.action == "run" ? openableKind(f.name, f.data) : QString();
#endif
    if (kind.isEmpty())
        saveAs();
    else
        ask(kind);
}

void FileSaver::next(bool saved) {
    const auto done = std::move(files_.front().done);
    files_.pop_front();
    busy_ = false;
    if (done) done(saved);
    showNext();
}

void FileSaver::ask(const QString& kind) {
    const File& f = files_.front();
    auto* d = new OpenQuestion(anchor_, openableName(f.name), kind, f.data.size());
    ask_ = d;
    connect(d, &QDialog::finished, this, [this, d](int answer) {
        ask_.clear();
        d->deleteLater();
        if (answer == Cancel) return next();
        if (answer == Open) {
            if (open(files_.front())) return next();
            emit failed(tr("Could not open %1. It can be saved instead.")
                            .arg(safeFileName(files_.front().name).toHtmlEscaped()));
        }
        saveAs();
    });
    d->open();
}

bool FileSaver::open(const File& f) {
    const QString copy = copies_.add(openableName(f.name), f.data);
    return !copy.isEmpty() && opener_(QUrl::fromLocalFile(copy));
}

void FileSaver::saveAs() {
    auto* d = new QFileDialog(anchor_, tr("Save As"), dir_, tr("All files (*)"));
    cur_ = d;
    d->setObjectName("saveFile");
    d->setAcceptMode(QFileDialog::AcceptSave);
    d->setFileMode(QFileDialog::AnyFile);
    d->selectFile(safeFileName(files_.front().name));
    connect(d, &QDialog::finished, this, [this, d](int result) {
        cur_.clear();
        const QByteArray data = files_.front().data;
        const QStringList paths = d->selectedFiles();
        const bool save = result == QDialog::Accepted && !paths.isEmpty();
        if (save) {
#ifdef Q_OS_ANDROID
            // The picker answers with a content:// URI: it names no folder to remember, and QSaveFile cannot rename onto it.
            QFile out(paths[0]);
            const bool written = out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(data) == data.size();
            out.close();
            if (!written || out.error() != QFileDevice::NoError)
                emit failed(
                    tr("Could not save %1: %2").arg(paths[0].toHtmlEscaped(), out.errorString().toHtmlEscaped()));
#else
            dir_ = QFileInfo(paths[0]).absolutePath();
            QSaveFile out(paths[0]);
            if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
                emit failed(
                    tr("Could not save %1: %2").arg(paths[0].toHtmlEscaped(), out.errorString().toHtmlEscaped()));
            else
                markFromInternet(paths[0]);  // some disks hold no marks; the file is saved all the same
#endif
        }
        d->deleteLater();
        next(save);
    });
    d->open();
}

QStringList FileSaver::choose(bool several, const QStringList& accept) {
    if (busy_) return {};
    busy_ = true;
    const QPointer<QFileDialog> d = new QFileDialog(
        anchor_, several ? tr("A page of the game asks for files") : tr("A page of the game asks for a file"), dir_);
    choice_ = d;
    d->setObjectName("chooseFile");
    d->setAcceptMode(QFileDialog::AcceptOpen);
    d->setFileMode(several ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
    const QStringList filters = acceptFilters(accept);
    d->setNameFilters(filters);
    if (filters[0].size() > 100) d->setOption(QFileDialog::HideNameFilterDetails);
    // The answer has to be returned, so the client runs on in here, and anything may go meanwhile: the window, the page
    // that asked, this object.
    QEventLoop loop;
    bool over = false, taken = false;
    const auto end = [&](bool accepted) {
        taken = accepted;
        over = true;
        loop.quit();
    };
    connect(d, &QDialog::finished, &loop, [&](int result) { end(result == QDialog::Accepted); });
    connect(d, &QObject::destroyed, &loop, [&] { end(false); });
    const QPointer<FileSaver> self(this);
    d->open();
    if (!over) loop.exec();
    QStringList files;
    if (d && taken) files = d->selectedFiles();
    if (d) d->disconnect(&loop);
    delete d;
    if (!self) return {};
    if (!files.isEmpty()) dir_ = QFileInfo(files[0]).absolutePath();
    busy_ = false;
    QTimer::singleShot(0, this, &FileSaver::showNext);  // the page gets its answer first
    return files;
}

void FileSaver::endChoice() {
    if (choice_) choice_->reject();
}

}  // namespace fugue::shell
