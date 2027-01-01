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
#if FUGUE_HTML_WEBENGINE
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
#elif FUGUE_HTML_WEBVIEW
// FUGUE_HTML_BACKEND=androidwebview: native Android WebView wrapper (shell/browserpane_android.cpp + the Java helper
// packaging/android/src/io/github/toomykins/fugue/FugueWebViewController.java). It implements the same BrowserPage /
// BrowserPane surface as the WebEngine and none branches; the bridge is injected by LocalOrigin into served HTML.
#include <QColor>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <memory>

class QWebEngineProfile;
class QLineEdit;
class QResizeEvent;
class QShowEvent;
class QHideEvent;

namespace fugue::shell {

class LocalOrigin;
class BrowserPane;

void registerSchemes();

class BrowserPage : public QObject {
    Q_OBJECT
public:
    explicit BrowserPage(BrowserPane* owner);
    void setOrigin(LocalOrigin* o) { origin_ = o; }
    QColor backgroundColor() const { return background_; }
    void setBackgroundColor(const QColor& c);
    QString title() const { return title_; }
    QUrl url() const { return url_; }
    void runJavaScript(const QString& js, const std::function<void(const QVariant&)>& cb = {});
signals:
    void byondLink(const QUrl& url);
    void topicQuery(const QString& href);
    void documentChanging();
    void titleChanged(const QString& title);
    void urlChanged(const QUrl& url);

private:
    friend class BrowserPane;
    void setTitle(const QString& t);
    void setUrl(const QUrl& u);
    BrowserPane* owner_ = nullptr;
    LocalOrigin* origin_ = nullptr;
    QColor background_ = QColor(Qt::white);
    QString title_;
    QUrl url_;
};

class BrowserPane : public QWidget {
    Q_OBJECT
public:
    explicit BrowserPane(QWidget* parent = nullptr, QWebEngineProfile* profile = nullptr);
    ~BrowserPane() override;
    void showHtml(const QString& html);
    BrowserPage* page() const { return page_; }
    BrowserPage* bpage() const { return page_; }

    void attachOrigin(LocalOrigin* o, int paneId);
    int paneId() const { return paneId_; }
    void openFile(const QString& file);
    void setUrl(const QUrl& url);
    void clear();
    void callPage(const QString& fn, const QStringList& args);
    void evalWhenReady(const QString& js);
    void markReady();
    bool ready() const { return ready_; }
    quint64 document() const { return document_; }
    int callsRun() const { return callsRun_; }
    void setInputEnabled(bool enabled);
    QString name;

    std::function<bool()> findAllowed;
    // Android: the WebView's main frame failed to load (the page's file is gone from the origin, an HTTP error with no
    // body): called after logging, so the host can close the popup instead of leaving the system error page.
    std::function<void(int code, const QString& url)> mainFrameFailed;
    void openFind();
    void closeFind();
    void findNext(bool backward);
    bool findOpen() const { return false; }
    QLineEdit* findField() const { return nullptr; }
    QString findStatus() const { return {}; }

signals:
    void byondLink(const QUrl& url);
    void topicQuery(const QString& href);
    void becameReady();

protected:
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    friend class BrowserPage;
    friend struct AndroidWebCallbacks;
    struct Impl;
    void flush();
    void runJavaScript(const QString& js, const std::function<void(const QVariant&)>& cb);
    void applyBackgroundColor(const QColor& c);
    void loadToJava(const QString& url);
    void setInputEnabledJava(bool enabled);
    void nativeByondLink(const QString& url);
    void nativeLocalQuery(const QString& url);
    void nativeLocalNavigate(const QString& url);
    void nativeExternalLink(const QString& url, bool gesture);
    void nativeBlockedNavigation(const QString& url);
    void nativePageStarted(const QString& url);
    void nativePageFinished(const QString& url);
    void nativeReceivedError(int code, const QString& description, const QString& url);
    void nativeReceivedTitle(const QString& title);
    void nativeUrlChanged(const QString& url);
    void nativeConsoleMessage(const QString& message, const QString& source, int line);
    void nativeJsResult(long long requestId, const QString& json);
    void nativeFocusChanged(bool focused);
    QString safeUrl(const QUrl& url) const;

    std::unique_ptr<Impl> impl_;
    BrowserPage* page_ = nullptr;
    LocalOrigin* origin_ = nullptr;
    int paneId_ = 0, callsRun_ = 0;
    bool ready_ = false;
    quint64 document_ = 0;
    QStringList pending_;
    qsizetype pendingChars_ = 0;
};

}  // namespace fugue::shell
#else
// FUGUE_HTML_BACKEND=none: inert placeholder widget preserving the interface SkinWindow uses. No WebEngine headers
// or types are compiled; browse() pages are answered by BrowseHost's HeadlessAcks path (shell/browsehost_none.cpp).
#include <QColor>
#include <QStringList>
#include <QUrl>
#include <QWidget>
#include <functional>

class QWebEngineProfile;
class QLineEdit;

namespace fugue::shell {

class LocalOrigin;

void registerSchemes();

class BrowserPage : public QObject {
    Q_OBJECT
public:
    explicit BrowserPage(QObject* parent = nullptr);
    void setOrigin(LocalOrigin* o) { (void)o; }
    QColor backgroundColor() const { return background_; }
    void setBackgroundColor(const QColor& c) { background_ = c; }
signals:
    void byondLink(const QUrl& url);
    void topicQuery(const QString& href);
    void documentChanging();

private:
    QColor background_ = QColor(Qt::white);
};

class BrowserPane : public QWidget {
    Q_OBJECT
public:
    explicit BrowserPane(QWidget* parent = nullptr, QWebEngineProfile* profile = nullptr);
    void showHtml(const QString& html);
    BrowserPage* page() const { return page_; }
    BrowserPage* bpage() const { return page_; }

    void attachOrigin(LocalOrigin* o, int paneId);
    int paneId() const { return paneId_; }
    void openFile(const QString& file);
    void callPage(const QString& fn, const QStringList& args);
    void evalWhenReady(const QString& js);
    void markReady();
    bool ready() const { return ready_; }
    quint64 document() const { return document_; }
    int callsRun() const { return callsRun_; }
    QString name;

    std::function<bool()> findAllowed;
    void openFind();
    void closeFind();
    void findNext(bool backward);
    bool findOpen() const;
    QLineEdit* findField() const { return nullptr; }
    QString findStatus() const;

signals:
    void byondLink(const QUrl& url);
    void topicQuery(const QString& href);
    void becameReady();

private:
    BrowserPage* page_ = nullptr;
    LocalOrigin* origin_ = nullptr;
    int paneId_ = 0, callsRun_ = 0;
    bool ready_ = false;
    quint64 document_ = 0;
};

}  // namespace fugue::shell
#endif
