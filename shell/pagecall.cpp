#include "shell/pagecall.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWebEngineProfile>
#include <memory>
#include <utility>
#include "shell/browserpane.h"
#include "shell/fugueicon.h"
#include "shell/paste.h"

namespace fugue::shell {

namespace {
QList<PageCall*> calls;
constexpr int kMaxMessage = 20000;

QDialog* makeBox(QWidget* parent, PageQuestion kind, const QString& message, const QString& value) {
    auto* d = new QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
    d->setObjectName("pageBox");
    d->setProperty("fugueZone", "other");  // the world's macros do not fire in it
    d->setWindowIcon(fugueIcon());
    d->setWindowModality(Qt::NonModal);
    d->setWindowTitle(kind == PageQuestion::Alert ? QObject::tr("A page of the game says")
                                                  : QObject::tr("A page of the game asks"));
    auto* lay = new QVBoxLayout(d);
    auto* text = new QLabel(message.left(kMaxMessage));
    text->setObjectName("pageMessage");
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->setMinimumWidth(280);
    if (message.size() > 800 || message.count('\n') > 15) {
        auto* area = new QScrollArea;
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        area->setMinimumSize(480, 280);
        text->setAlignment(Qt::AlignTop);
        area->setWidget(text);
        lay->addWidget(area);
    } else {
        lay->addWidget(text);
    }
    if (kind == PageQuestion::Prompt) {
        auto* field = wirePaste(new QLineEdit(value));
        field->setObjectName("pageField");
        field->selectAll();
        lay->addWidget(field);
        field->setFocus();
    }
    auto* buttons =
        new QDialogButtonBox(kind == PageQuestion::Alert ? QDialogButtonBox::StandardButtons(QDialogButtonBox::Ok)
                                                         : QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setDefault(true);
    QObject::connect(buttons, &QDialogButtonBox::accepted, d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    lay->addWidget(buttons);
    return d;
}
}  // namespace

bool seen(const BrowserPane* pane) { return pane->isVisible() && pane->width() > 1 && pane->height() > 1; }

bool PageCall::allowed(const BrowserPane* pane) {
    return pane && seen(pane) && !pane->window()->isMinimized() && !pane->leaving();
}

PageCall::PageCall(BrowserPane* pane, std::function<void()> gone) : page_(pane->bpage()), gone_(std::move(gone)) {
    page_->calls_++;
    page_->asked_ = true;
    calls << this;
    pane->installEventFilter(this);
    pane->window()->installEventFilter(this);
    connect(pane, &QObject::destroyed, this, &PageCall::end);
    connect(pane, &BrowserPane::pageReplaced, this, &PageCall::end);
    connect(page_, &QWebEnginePage::renderProcessTerminated, this, &PageCall::end);
    // Another document: a new address, or the same one loaded again. The first load may still be going on.
    if (!page_->isLoading())
        connect(pane, &QWebEngineView::loadFinished, this, [this](bool ok) {
            if (ok) end();
        });
    connect(pane, &QWebEngineView::urlChanged, this, [this, was = pane->url()](const QUrl& now) {
        if (now.adjusted(QUrl::RemoveFragment) != was.adjusted(QUrl::RemoveFragment)) end();
    });
}

PageCall::~PageCall() {
    calls.removeOne(this);
    if (page_ && !--page_->calls_ && !page_->parent()) page_->deleteLater();
}

void PageCall::end() {
    if (const auto gone = std::exchange(gone_, nullptr)) gone();
}

void PageCall::endAll() {
    for (PageCall* c : QList<PageCall*>(calls))
        if (calls.contains(c)) c->end();
}

void PageCall::keepProfile(QWebEngineProfile* profile) {
    QList<BrowserPage*> pages;
    for (const PageCall* c : std::as_const(calls))
        if (c->page_ && c->page_->profile() == profile && !pages.contains(c->page_)) pages << c->page_;
    if (pages.isEmpty()) return;
    profile->setParent(nullptr);
    const auto left = std::make_shared<qsizetype>(pages.size());
    for (BrowserPage* p : pages)
        connect(p, &QObject::destroyed, profile, [profile, left] {
            if (!--*left) profile->deleteLater();
        });
}

// A spontaneous Hide, as of a covered window, does not count.
bool PageCall::eventFilter(QObject* o, QEvent* e) {
    if ((e->type() == QEvent::Hide && !e->spontaneous()) ||
        (e->type() == QEvent::WindowStateChange && static_cast<QWidget*>(o)->isMinimized()))
        end();
    return false;
}

std::optional<QString> askForPage(BrowserPane* pane, PageQuestion kind, const QString& message, const QString& value) {
    if (!PageCall::allowed(pane)) return {};
    QEventLoop loop;
    bool over = false, ok = false;
    const QPointer<QDialog> d = makeBox(pane->window(), kind, message, value);
    const auto end = [&](bool accepted) {
        ok = accepted;
        over = true;
        loop.quit();
    };
    QObject::connect(d, &QDialog::finished, &loop, [&](int result) { end(result == QDialog::Accepted); });
    QObject::connect(d, &QObject::destroyed, &loop, [&] { end(false); });
    PageCall call(pane, [d] {
        if (d) d->reject();
    });
    d->show();
    d->raise();
    d->activateWindow();
    if (!over) loop.exec();
    std::optional<QString> answer;
    if (d && ok && !call.gone()) {
        const auto* field = d->findChild<QLineEdit*>("pageField");
        answer = field ? field->text() : QString("");
    }
    if (d) d->disconnect(&loop);
    delete d;
    return answer;
}

}  // namespace fugue::shell
