// The pager window, laid out like stock BYOND 516's pager: a dark theme, blue pill buttons, two columns.
//   LEFT : the Games list (saved servers, with a lock while one cannot be joined), "Filter:", "Open...", and a row for each
//          account (accountrow.h).
//   RIGHT: tabs Home | the selected game | Details, and the top-right buttons Open Location, Details and the gear menu.
// The Sign in window (signindialog.h) is a small modal dialog for the BYOND and the Space Station 14 account. There is no
// saved password: a BYOND account with a saved identity signs in with none. The identity is always kept; only Clear cache
// removes it. The server decides which account a join uses, and needsAccount() is the one question whether that is missing:
// for the lock, the reason, Join (which then asks: accountNeeded) and every other way into a server (accountcontrol.h).
// Mapping: the game list is the saved servers (pager.json); a click opens the game's tab (address, why it cannot be joined,
// Join); Open... and Open Location... add a server by address; Logout signs out and keeps the identity files; Preferences
// holds the account settings, the Details toggle and Clear cache (pager/cache.h). The technical detail (readiness checklist,
// key and identity chips, paths, client log) is on the Details tab.
// The window draws the model (model.h) and owns no logic: blockers and checklists come from model.h, and the plain sentences
// from model.h:plainBlocker and signin.h:plainSignInMessage. It touches no network and holds no password beyond its fields:
// sign-in is a signal, and the caller (accountcontrol.h) runs it off the UI thread.
#pragma once
#include <QSize>
#include <QWidget>
#include <functional>
#include <map>
#include <set>
#include <vector>
#include "account/store.h"
#include "pager/model.h"
#include "pager/ui/serverinfo.h"

class QAction;
class QCheckBox;
class QCloseEvent;
class QDialog;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QSystemTrayIcon;
class QTimer;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

namespace fugue::pager {

namespace look {
class ElidedLabel;
}
class AccountRow;
class SignInDialog;

class PagerWindow : public QWidget {
    Q_OBJECT
public:
    explicit PagerWindow(QWidget* parent = nullptr);

    // Replace the displayed state. Pure data in, widgets out: nothing is read from disk or the network here
    // (except the resource-cache size for the Setup line and Preferences).
    void setState(const account::Config& cfg, const Status& st);
    // The same settings with what the files say now (check()), which other programs can change. Does nothing when that is what
    // it shows, and leaves the list, its selection and whatever is being typed as they are.
    void updateState(const Status& st);
    // Convenience for the real app: load pager.json + gather status from $HOME.
    void reload(const CheckOptions& opt = {});

    // ---- the account row + the Sign in window ----
    enum Page {
        SignInPage = 0,
        ServersPage = 1
    };  // of the BYOND account. SignInPage = not signed in (and not a guest): its joins wait for the Sign in window
    Page page() const;
    // Opens the Sign in window (window-modal; does not block): on BYOND's page, or on that of kind with the reason.
    void showSignIn();
    void showSignIn(AccountKind kind, const QString& why = {});
    QDialog* signInDialog() const;
    bool signInVisible() const;
    // While a sign-in runs the window's fields are disabled; on failure the plain message shows in it; on success it closes.
    void setSigningIn(bool busy, AccountKind kind = AccountKind::Byond);
    bool signingIn() const;  // to either account
    // While a sign-out runs nothing can be done with that account, and a join that needs it waits (accountcontrol.h).
    void setSigningOut(bool busy, AccountKind kind);
    bool signingOut(AccountKind kind) const;
    void setSignInError(const QString& plain, AccountKind kind = AccountKind::Byond);
    void askForCode(const QString& plain, AccountKind kind);  // in place of both: the attempt lacked a second factor
    // The caller's sign-in succeeded (after setState): the window closes, a held BYOND account is released.
    void closeSignIn(AccountKind kind = AccountKind::Byond);
    void setGuestChosen(
        bool
            guest);  // "Play as guest" chosen (this run, or remembered: launch.h guestRemembered); else a signed-out pager opens on Sign in
    // Preferences / Sign in window "Sign in automatically when Fugue starts" (launch.h autoSignIn). The caller passes the stored
    // value in; a click emits autoSignInChanged. With it off, holdSignIn() makes a saved account wait for the player to confirm
    // it in the Sign in window (no password needed when this computer has its saved sign-in).
    void setAutoSignIn(bool on);
    bool autoSignInChecked() const;
    void holdSignIn();
    // At start-up: opens the Sign in window when the player has chosen nothing for any account, or to confirm a saved BYOND
    // one (holdSignIn), unless that was given for this run (accountGiven). A BYOND account whose saved sign-in is gone, as
    // after Clear cache, is no choice; an SS14 one that has run out is, since its row says so and a join asks.
    // forLink: the window opens for a clicked link, which has a question or a message of its own: nothing is asked here.
    void askAtStart(bool accountGiven, bool forLink = false);
    // The account srv needs is missing, though nothing else keeps it from being joined: nobody has signed in to it or chosen
    // to play as a guest, its sign-in has ended, a saved one waits to be confirmed, or a sign-in to it or out of it runs.
    bool needsAccount(const Status& st, const account::Server& srv) const;
    QString whySignIn(const Status& st, const account::Server& srv) const;  // then, for the Sign in window

    // ---- the game list (saved servers) ----
    void setFilter(const QString& text);  // the Filter box: case-insensitive substring of name or address
    int visibleGameCount() const;         // rows the filter leaves visible

    // ---- Details (the technical half) ----
    enum Tab { SetupTab = 0, LogTab = 1 };
    void showTab(Tab t);  // opens the Details tab on that page
    void setDetailsVisible(bool on);
    bool detailsVisible() const;

    // ---- the gear menu / Preferences ----
    QMenu* gearMenu() const;
    QAction* menuAction(
        const QString& objectName) const;  // "about", "openloc", "logout", "prefs", "resources", "ontop", "exit"
    void showPreferences();
    QDialog* preferencesDialog() const;  // null until first shown
    // The Clear cache confirmation: by default a QMessageBox; a hook can replace it (returns whether the player said yes).
    void setConfirmHook(std::function<bool(const QString& title, const QString& text)> hook);
    // Preferences > Clear cache: confirm (listing exactly what goes, with sizes), then emit clearCacheRequested.
    void requestClearCache();

    // Introspection hooks (tests and the shot tool).
    QString joinBlockerText() const;  // why the selected server is locked, or "" when it can be joined
    bool joinEnabled() const;         // the Join button for the selected server
    int bookmarkCount() const;
    void selectBookmark(int row);
    void joinRow(int row);     // = pressing Join with that row selected (or double-clicking it)
    void warmRow(int row);     // = pressing Download resources with that row selected (Cancel download while one runs)
    bool warmEnabled() const;  // the Download resources / Cancel download button
    QString gameNoteText() const;  // the game tab's note line (warm-up state / progress)
    QString checklistText() const;
    QString statusText() const;
    QString accountText(AccountKind kind = AccountKind::Byond) const;  // who plays, in that account's row
    QString signInErrorText() const;
    QString gameTabTitle() const;  // the selected game's tab, "" when closed
    // Opens the Sign in window and fills it. An empty password uses this computer's saved sign-in for that account, if any.
    void submitSignIn(const QString& user, const QString& password);
    // Type into "Open..." (add server) and press Add (tests). Returns the plain error shown, "" on success.
    QString submitAddServer(const QString& text);
    void showAddServer();  // = Open... / Open Location...
    // What an ss14:// server says of itself (serverinfo.h), for its page; it stays there until the next answer. asking: the
    // question runs.
    void setServerAsking(const QString& addr);
    void setServerInfo(const QString& addr, const ServerInfo& info);

    // The log pane: the joined client's merged stdout/stderr, streamed by the caller. `running` disables Join while a client is up.
    void appendLog(const QString& text);
    void setClientRunning(bool running, const QString& note = {});
    void setStatus(const QString& plain, bool error = false);
    void setAccountStatus(const QString& plain);  // an error that a sign-in, or the choice to play as a guest, settles
    void clearAccountStatus();                    // then: takes that one away, and no other
    // Over the accounts, whatever tab is open and whatever game starts: about one that is no longer shown there. "" = none.
    void setAccountNotice(const QString& plain);
    // A warm-up (Download resources) is running: the button becomes Cancel download (warmCancelRequested), Join stays usable
    // (the caller stops the download before it starts the game), and `progress` shows on the game tab and the status line.
    // setWarming(false, result) ends it; the caller has already stamped lastPrefetch on success (setState).
    void setWarming(bool on, const QString& progress = {}, bool error = false);

    QString logText() const;

    // ---- closing while a game runs (model.h closeAction) ----
    // While a game runs a tray icon offers Open Fugue and Exit; closing the window hides it there (a notice says so once).
    // When the game ends, or the tray goes away while the window is hidden, the window comes back. Exit, from the gear menu
    // or the tray, asks before it ends a running game, then emits quitRequested. A session ending is never refused.
    void requestQuit();
    void showPager();
    bool hiddenToTray() const;
    QSystemTrayIcon* trayIcon() const;                  // null until a game first runs with a tray available
    void setTrayHook(std::function<bool()> available);  // replaces QSystemTrayIcon::isSystemTrayAvailable (tests)
    void setNoticeHook(
        std::function<void(const QString& title, const QString& text)> hook);  // replaces the tray balloon (tests)

signals:
    // What depends on the files is about to be decided, or the launcher came to the front: answer with updateState.
    void stateWanted();
    void joinRequested(const QString& addr, bool hub, const QString& account);
    void accountNeeded(const QString& addr, bool hub, const QString& why);  // Join, but the account for it is missing
    void warmRequested(const QString& addr, bool hub, const QString& account);  // run the headless prefetch pass for it
    void warmCancelRequested();                                                 // stop it; what arrived is kept
    void signInRequested(const QString& user, const QString& password, const QString& code,
                         AccountKind kind);  // the caller must not keep the password
    void savedSignInChosen(
        const QString& account);      // Sign in with no password: this computer already holds that account's identity
    void autoSignInChanged(bool on);  // the caller stores it (launch.h setAutoSignIn)
    void guestRequested(AccountKind kind);
    void signOutRequested(AccountKind kind);
    void serverAdded(const QString& addr);  // already parsed (parseTarget); the caller remembers + saves
    void serverRemoved(const QString& addr);
    void serverOpened(const QString& addr);       // the player opened the page of an ss14:// server, or added one
    void accountApplied(const QString& account);  // Details > Setup: set an account name without signing in
    void clearCacheRequested();                   // confirmed by the player; the caller runs AccountControl::clearCache
    void quitRequested();                         // the caller quits (stopping a running game)

protected:
    void closeEvent(QCloseEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void showStatus();
    void rebuildServers();
    void rebuildRecent();
    void updateJoin();
    void updateGameTab();
    void updateMenu();
    void updatePrefs();
    QString prefsAccountText() const;
    void applyFilter();
    void choosePage();
    void updateAccounts();
    void updateLocks();
    void chooseGuest(AccountKind kind);
    void showGameAccount(const account::Server& s);
    void openGameTab();
    void gameTabOpened();
    void showServerInfo(const account::Server& s);
    bool trayAvailable() const;
    // An account with what the player chose for this run: BYOND's guest choice, and nobody while a saved one is held.
    AccountStatus accountNow(const Status& st, AccountKind kind) const;
    QString whyNot(const account::Server& s) const;  // why it cannot be joined as things are, or ""
    void updateTray();
    bool confirmQuit();
    account::Config cfg_;
    Status st_;
    std::vector<account::Server> sorted_;

    // the accounts
    QVBoxLayout* accounts_;
    QLabel* accountNotice_;
    std::map<AccountKind, AccountRow*> accountRows_;
    Page page_ = SignInPage;
    QLabel *status_, *recent_;
    QString accountStatus_;
    // the Sign in window
    SignInDialog* signIn_;
    std::set<AccountKind> signingOut_;
    // left column
    QPushButton* openBtn_;
    QLineEdit* filter_;
    QListWidget* marks_;
    QWidget* addRow_;
    QLineEdit* addEdit_;
    QPushButton *addOk_, *addCancel_;
    QLabel* addMsg_;
    // right pane
    QTabWidget* right_;
    QWidget *home_, *game_;
    QLabel *gameIcon_, *gameAddr_, *gameWhy_, *gameNote_;
    look::ElidedLabel *gameName_, *gameAccount_;
    QPlainTextEdit* gameInfo_;
    std::map<QString, ServerInfo> infos_;  // by address
    QPushButton *gameJoin_, *gameWarm_, *gameRemove_;
    QToolButton *openTool_, *detailsTool_, *gearTool_;
    QMenu* gear_;
    QDialog* prefs_ = nullptr;
    QCheckBox* prefsDetails_ = nullptr;
    QCheckBox* prefsAuto_ = nullptr;
    QLabel* prefsAccount_ = nullptr;
    QLabel* prefsCache_ = nullptr;
    QPushButton* prefsClear_ = nullptr;
    std::function<bool(const QString&, const QString&)> confirm_;
    // details
    QWidget* details_;
    QLabel *keyChip_, *identChip_, *clientChip_, *joinNote_, *cacheLabel_, *cfgPathLabel_;
    QPushButton* apply_;
    QTabWidget* tabs_;
    QLineEdit* acctEdit_;
    QPlainTextEdit* checklist_;
    QPlainTextEdit* log_;
    // guest_, busy_ and held_ are about the BYOND account
    bool running_ = false, guest_ = false, busy_ = false, haveState_ = false, warming_ = false;
    QString warmNote_;
    bool autoSignIn_ = true, held_ = false;  // held_: holdSignIn() -- a saved account waits for the Sign in window
    QString runNote_;
    QSystemTrayIcon* tray_ = nullptr;
    QTimer* trayWatch_ = nullptr;
    std::function<bool()> trayHook_;
    std::function<void(const QString&, const QString&)> notice_;
    bool parked_ = false, trayNoticed_ = false, quitting_ = false;  // parked_: closed while a game runs
};

}  // namespace fugue::pager
