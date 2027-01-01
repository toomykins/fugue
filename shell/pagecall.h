// Calls of a page that wait for the player: a choice of files (shell/pagefiles.h), alert(), confirm() and prompt().
//
// QtWebEngine wants the answer when its call returns, so an event loop runs inside the call, and everything may go
// meanwhile: the window, the pane, the host, the client. Deleting the page in there would end the process. A PageCall
// keeps the page, without its pane, until the calls have returned, and tells when nobody waits for the answer any more.
//
// Calls nest: a page can ask while the window of another is up. The one below then returns after the one above.
#pragma once
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <optional>

class QWebEngineProfile;

namespace fugue::shell {

class BrowserPage;
class BrowserPane;

// Some skins keep a machine's page in a control of one pixel.
bool seen(const BrowserPane* pane);

class PageCall : public QObject {
public:
    // `gone` is called once, when the player no longer sees the pane, when its page goes, is replaced, reloads, leaves or
    // loses its renderer, or when the session ends.
    PageCall(BrowserPane* pane, std::function<void()> gone);
    ~PageCall() override;
    bool gone() const { return !gone_; }
    static bool allowed(const BrowserPane* pane);  // may the pane ask the player?
    static void endAll();                          // the session is over
    // For a host that goes: the profile then stays until the pages in a call are gone.
    static void keepProfile(QWebEngineProfile* profile);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void end();
    QPointer<BrowserPage> page_;
    std::function<void()> gone_;
};

// The window of alert(), confirm() and prompt(), one that locks no other. Does not return while it is up. The text of the
// field, empty without one; nothing when the player cancels, and at once for a pane that may not ask.
enum class PageQuestion { Alert, Confirm, Prompt };
std::optional<QString> askForPage(BrowserPane* pane, PageQuestion kind, const QString& message,
                                  const QString& value = {});

}  // namespace fugue::shell
