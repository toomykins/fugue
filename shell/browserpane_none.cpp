// FUGUE_HTML_BACKEND=none: inert placeholder implementation of BrowserPane/BrowserPage.
// No Qt WebEngine headers or types are compiled; SkinWindow still builds BROWSER controls as ordinary widgets.
#include "shell/browserpane.h"
#include <QPalette>
#include <QSizePolicy>

namespace fugue::shell {

void registerSchemes() {}

BrowserPage::BrowserPage(QObject* parent) : QObject(parent) {}

BrowserPane::BrowserPane(QWidget* parent, QWebEngineProfile*) : QWidget(parent), page_(new BrowserPage(this)) {
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, Qt::white);
    setPalette(p);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(page_, &BrowserPage::byondLink, this, &BrowserPane::byondLink);
    connect(page_, &BrowserPage::topicQuery, this, &BrowserPane::topicQuery);
}

void BrowserPane::showHtml(const QString&) {}

void BrowserPane::attachOrigin(LocalOrigin* o, int paneId) {
    origin_ = o;
    paneId_ = paneId;
}

void BrowserPane::openFile(const QString&) {
    ready_ = false;
    ++document_;
}

void BrowserPane::callPage(const QString&, const QStringList&) {}

void BrowserPane::evalWhenReady(const QString&) {}

void BrowserPane::markReady() {
    if (ready_) return;
    ready_ = true;
    emit becameReady();
}

void BrowserPane::openFind() {}
void BrowserPane::closeFind() {}
void BrowserPane::findNext(bool) {}
bool BrowserPane::findOpen() const { return false; }
QString BrowserPane::findStatus() const { return {}; }

}  // namespace fugue::shell
