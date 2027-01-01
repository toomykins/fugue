// BrowserPane: a QWebEngineView for a skin BROWSER control or a browse() window.
//
// Navigation policy (acceptNavigationRequest), where a page talks to the client:
//   * byond://...        a Topic, winset, winget or command. Registered before QApplication; see registerSchemes().
//                        Cancelled and emitted.
//   * origin URL + ?query  a main-frame navigation to a published page with a query is a Topic: cancelled and
//                        emitted, and the page stays where it is.
//   * other http(s)/mailto  a clicked link opens in the desktop browser; any other main-frame navigation is refused.
//   * subframes          allowed (byond:// excepted).
// The page gets `window.cef_to_byond` and `window.hubStorage` from an injected user script; the User-Agent is untouched.
//
// Server-to-page calls (output(msg, "win.ctl:fn")) go through callPage(): queued until the page reports READY (its
// DOM-ready handlers have run), then flushed in order.
//
// Ctrl+F (find bar) works only when the world enables it: browser-options `find` (bit 2). Stock DreamSeeker keeps
// the WebView2 accelerators off by default and re-enables them per browser-options bit, so Ctrl+F reaches the page
// unless the world set that bit. findAllowed() gates an app-level Ctrl+F filter; when allowed, the key opens this
// pane's find bar and is consumed, so neither the page nor a world macro sees it. A macro never fires from a
// browser pane (shell/focusfilter.h), and the bar is a `fugueZone=other` widget for the same reason.
#pragma once
#include <QStringList>
#include <functional>
#include <QWebEnginePage>
#include <QWebEngineView>

class QWebEngineNewWindowRequest;
class QWebEngineProfile;
class QLabel;
class QTimer;
class QLineEdit;
class QWebEngineFindTextResult;

namespace fugue::shell {

class BrowserPane;
class LocalOrigin;

// Also turns off the browser's own showOpenFilePicker, showSaveFilePicker and showDirectoryPicker, in every frame: they
// end the process when their page is hidden or goes while their window is up. bridgeScript has others.
// MUST be called before the QApplication is constructed (otherwise Chromium drops byond:// silently). It is NOT
// sufficient from an http/data page: every BrowserPane also installs a stub handler for the scheme on its profile
// (see ensureByondHandler in browserpane.cpp) or the navigation is blocked before acceptNavigationRequest runs.
void registerSchemes();

class BrowserPage : public QWebEnginePage {
    Q_OBJECT
public:
    using QWebEnginePage::QWebEnginePage;
    void setOrigin(LocalOrigin* o) { origin_ = o; }
signals:
    void byondLink(const QUrl& url);       // a byond:// navigation was intercepted
    void topicQuery(const QString& href);  // an origin-page navigation with a query: "?..." Topic
    // A navigation to one of our documents was accepted: the old READY is void.
    void documentChanging(const QUrl& url);

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool isMainFrame) override;
    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString& msg, int line,
                                  const QString& src) override;
    // Only <input type=file> gets here, as the browser's own file pickers are off (registerSchemes); a choice of a file
    // to save or of a folder is refused all the same.
    QStringList chooseFiles(FileSelectionMode mode, const QStringList& oldFiles, const QStringList& mimeTypes) override;
    // Windows of our own (shell/pagecall.h). A page that the player does not see gets the answer of a cancel.
    void javaScriptAlert(const QUrl& origin, const QString& message) override;
    bool javaScriptConfirm(const QUrl& origin, const QString& message) override;
    bool javaScriptPrompt(const QUrl& origin, const QString& message, const QString& value, QString* result) override;

private:
    BrowserPane* pane() const;
    LocalOrigin* origin_ = nullptr;
    int calls_ = 0;       // PageCall: the page must not be deleted
    bool asked_ = false;  // there was a PageCall
    friend class BrowserPane;
    friend class PageCall;
};

class BrowserPane : public QWebEngineView {
    Q_OBJECT
public:
    // profile == nullptr: the default profile. The host passes its own no-cache profile so a re-minted asset is never served stale.
    explicit BrowserPane(QWidget* parent = nullptr, QWebEngineProfile* profile = nullptr);
    ~BrowserPane() override;
    void showHtml(const QString& html);
    BrowserPage* bpage() const { return page_; }

    // Wire this pane to a LocalOrigin: its bridge id and the injected cef_to_byond / hubStorage / READY script.
    void attachOrigin(LocalOrigin* o, int paneId);
    int paneId() const { return paneId_; }
    void openFile(const QString& file);        // load origin->urlFor(file); READY is cleared
    void clearPage();                          // the world takes the page away
    bool leaving() const { return leaving_; }  // the world gave another page, and the old one still runs
    // Call window.fn(args...) in the page (JSON-quoted string arguments); queued until READY.
    void callPage(const QString& fn, const QStringList& args);
    void evalWhenReady(const QString& js);
    void markReady();
    // The navigation to this URL was a file and not a document: the page stays.
    void becameDownload(const QUrl& url);
    bool ready() const { return ready_; }
    quint64 document() const { return document_; }
    int callsRun() const { return callsRun_; }
    QString name;  // the browse window / control name this pane shows

    // Lets the player choose files for the page (PageFiles::choose); without it a page gets none.
    std::function<QStringList(bool several, const QStringList& accept)> choose;

    // Ctrl+F (see the file comment). findAllowed unset means the key always belongs to the page.
    std::function<bool()> findAllowed;
    void openFind();   // show the bar, focus and select its text
    void closeFind();  // hide it, clear the highlight, give the page its focus back
    void findNext(bool backward);
    bool findOpen() const;
    QLineEdit* findField() const { return findEdit_; }
    QString findStatus() const;  // "2/5", "No results", or "" (nothing searched)

signals:
    void byondLink(const QUrl& url);
    void topicQuery(const QString& href);
    void becameReady();
    void opensWindow(QWebEngineNewWindowRequest& request);  // window.open() or a link to a new window
    void pageReplaced();  // the world gives the pane another page, or takes its page away

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    void newPage(QWebEngineProfile* profile);
    void dropPage();
    void leave();
    void installBridge();
    quint64 document_ = 0;
    void flush();
    void ensureFindBar();
    void placeFindBar();
    void findResult(const QWebEngineFindTextResult& r);
    QWidget* findBar_ = nullptr;
    QLineEdit* findEdit_ = nullptr;
    QLabel* findCount_ = nullptr;
    QTimer* findTimer_ = nullptr;  // the pause after typing before the page is searched
    BrowserPage* page_;
    LocalOrigin* origin_ = nullptr;
    int paneId_ = 0, callsRun_ = 0;
    bool ready_ = false, leaving_ = false;
    QUrl leftFor_;  // the document that voided READY; empty if the page was not ready then
    QStringList pending_;
    qsizetype pendingChars_ = 0;
};

}  // namespace fugue::shell
