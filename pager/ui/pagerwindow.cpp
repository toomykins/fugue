#include "pager/ui/pagerwindow.h"
#include "pager/opendream.h"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QSystemTrayIcon>
#include <QTabBar>
#include <QTabWidget>
#include <QTextDocument>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include "fugue_version.h"
#include "pager/cache.h"
#include "pager/launch.h"
#include "pager/target.h"
#include "pager/ui/accountrow.h"
#include "pager/ui/icons.h"
#include "pager/ui/look.h"
#include "pager/ui/signindialog.h"

namespace fugue::pager {
namespace {
QString Q(const std::string& s) { return QString::fromStdString(s); }
using namespace look;

// parseTarget's sentences name protocol details; the add-server field says it plainly.
QString plainTargetError(const std::string& err) {
    if (err.find("hub WORLD reference") != std::string::npos)
        return "That needs a port number, like example.com:1234. (BYOND hub links like Name.World cannot be opened "
               "here yet.)";
    if (err.find("no server address") != std::string::npos) return "Type the server's address first.";
    return "That doesn't look like a server address. Type it like example.com:1234 or byond://example.com:1234.";
}

QFrame* sep(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setObjectName("sep");
    return f;
}
// List rows: data roles the delegate draws. Rows are PAINTED (no per-row widgets), like BYOND's list.
enum Role { kAddr = Qt::UserRole + 1, kPlayers, kBlocked, kPlaceholder };

class GameRowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex&) const override {
        return QSize(opt.rect.width(), 22);
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& ix) const override {
        p->save();
        const QRect r = opt.rect;
        QColor bg = (ix.row() % 2) ? QColor("#1e1e1e") : QColor("#000000");
        if (opt.state & QStyle::State_Selected)
            bg = QColor("#2d4f95");
        else if (opt.state & QStyle::State_MouseOver)
            bg = QColor("#303030");
        p->fillRect(r, bg);
        QFont f = opt.font;
        if (ix.data(kPlaceholder).toBool()) {
            f.setItalic(true);
            p->setFont(f);
            p->setPen(QColor(kDim));
            p->drawText(r.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                        opt.fontMetrics.elidedText(ix.data().toString(), Qt::ElideRight, r.width() - 16));
            p->restore();
            return;
        }
        int x = r.left() + 4;
        const QPixmap ic = ix.data(Qt::DecorationRole).value<QPixmap>();
        if (!ic.isNull()) p->drawPixmap(x, r.top() + (r.height() - 16) / 2, 16, 16, ic);
        x += 22;
        int rx = r.right() - 4;
        if (ix.data(kBlocked).toBool()) {
            p->drawPixmap(rx - 13, r.top() + (r.height() - 14) / 2, icons::lock(14));
            rx -= 18;
        }
        const int players = ix.data(kPlayers).isValid() ? ix.data(kPlayers).toInt() : -1;
        f.setBold(true);
        p->setFont(f);
        QFontMetrics fm(f);
        if (players >= 0) {
            p->drawPixmap(rx - 13, r.top() + (r.height() - 14) / 2, icons::people(14));
            rx -= 17;
            QString n = QString::number(players);
            int w = fm.horizontalAdvance(n);
            p->setPen(Qt::white);
            p->drawText(QRect(rx - w, r.top(), w, r.height()), Qt::AlignVCenter | Qt::AlignRight, n);
            rx -= w + 6;
        }
        p->setPen(Qt::white);
        p->drawText(QRect(x, r.top(), qMax(0, rx - x), r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                    fm.elidedText(ix.data().toString(), Qt::ElideRight, qMax(0, rx - x)));
        p->restore();
    }
};

// Remove a closable right-pane tab. QTabWidget would make a neighbour current, so go back to Home explicitly.
void closeTab(QTabWidget* tw, QWidget* page, QWidget* home) {
    const int ix = tw->indexOf(page);
    if (ix < 0) return;
    const bool wasCurrent = tw->currentWidget() == page;
    tw->removeTab(ix);
    if (wasCurrent) tw->setCurrentWidget(home);
}

QListWidget* gameList(QWidget* parent, const char* name) {
    auto* l = new QListWidget(parent);
    l->setObjectName(name);
    l->setItemDelegate(new GameRowDelegate(l));
    l->setMouseTracking(true);
    l->setUniformItemSizes(true);
    l->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    l->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);  // always show the scrollbar
    return l;
}
}  // namespace

PagerWindow::PagerWindow(QWidget* parent) : QWidget(parent) {
    setObjectName("pager");
    qApp->installEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState is) {
        if (is == Qt::ApplicationActive) emit stateWanted();
    });
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(kStyle);
    setWindowTitle("Fugue");
    resize(940, 540);
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(8);

    // ================= LEFT: Games =================
    auto* leftTabs = new QTabWidget(this);
    leftTabs->setObjectName("lefttabs");
    leftTabs->setFixedWidth(312);
    leftTabs->setDocumentMode(false);
    root->addWidget(leftTabs);
    auto* gp = new QWidget;
    auto* gl = new QVBoxLayout(gp);
    gl->setContentsMargins(0, 0, 0, 0);
    gl->setSpacing(0);
    leftTabs->addTab(gp, icons::games(), "Games");

    auto* bar = new QWidget(gp);
    bar->setObjectName("bar");
    bar->setAttribute(Qt::WA_StyledBackground, true);
    auto* bl = new QVBoxLayout(bar);
    bl->setContentsMargins(6, 6, 6, 6);
    bl->setSpacing(6);
    auto* r2 = new QHBoxLayout;
    r2->setSpacing(6);
    auto* fl = new QLabel("Filter:", bar);
    fl->setStyleSheet("font-weight:bold;");
    filter_ = new QLineEdit(bar);
    filter_->setObjectName("filter");
    filter_->setClearButtonEnabled(true);
    openBtn_ = pill("Open...", bar, "open");
    openBtn_->setToolTip("Add a server by its address");
    openBtn_->setMinimumWidth(openBtn_->sizeHint().width());  // never elide the pill
    r2->addWidget(fl);
    r2->addWidget(filter_, 1);
    r2->addWidget(openBtn_);
    bl->addLayout(r2);
    connect(filter_, &QLineEdit::textChanged, this, [this] { applyFilter(); });

    // Open... : add a server by address (BYOND's Open Location)
    addRow_ = new QWidget(bar);
    auto* ar = new QVBoxLayout(addRow_);
    ar->setContentsMargins(0, 0, 0, 0);
    ar->setSpacing(4);
    auto* arl = new QLabel("Server address:", addRow_);
    arl->setStyleSheet("font-weight:bold;");
    ar->addWidget(arl);
    addEdit_ = new QLineEdit(addRow_);
    addEdit_->setObjectName("addaddr");
    addEdit_->setPlaceholderText("example.com:1234 or byond://example.com:1234");
    ar->addWidget(addEdit_);
    auto* arh = new QHBoxLayout;
    addOk_ = pill("Add", addRow_, "addok");
    addCancel_ = pill("Cancel", addRow_, "addcancel");
    arh->addStretch(1);
    arh->addWidget(addOk_);
    arh->addWidget(addCancel_);
    ar->addLayout(arh);
    addMsg_ = new QLabel(addRow_);
    addMsg_->setWordWrap(true);
    addMsg_->setStyleSheet(QString("color:%1;").arg(kBad));
    addMsg_->hide();
    ar->addWidget(addMsg_);
    addRow_->hide();
    bl->addWidget(addRow_);
    gl->addWidget(bar);
    connect(openBtn_, &QPushButton::clicked, this, &PagerWindow::showAddServer);
    connect(addCancel_, &QPushButton::clicked, this, [this] {
        addEdit_->clear();
        addMsg_->hide();
        addRow_->hide();
    });
    connect(addOk_, &QPushButton::clicked, this, [this] { submitAddServer(addEdit_->text()); });
    connect(addEdit_, &QLineEdit::returnPressed, this, [this] { submitAddServer(addEdit_->text()); });

    marks_ = gameList(gp, "servers");
    marks_->setContextMenuPolicy(Qt::CustomContextMenu);
    gl->addWidget(marks_, 1);
    // The accounts under the list, where BYOND's pager kept its status bar: the left pane is on screen whatever tab the right
    // one shows. updateAccounts fills it. Signing in itself happens in the Sign in window, as in stock BYOND.
    auto* acctBar = new QWidget(gp);
    acctBar->setObjectName("bar");
    acctBar->setAttribute(Qt::WA_StyledBackground, true);
    accounts_ = new QVBoxLayout(acctBar);
    accounts_->setContentsMargins(6, 4, 6, 4);
    accounts_->setSpacing(6);
    accountNotice_ = new QLabel(acctBar);
    accountNotice_->setObjectName("accountnotice");
    accountNotice_->setWordWrap(true);
    accountNotice_->setTextFormat(Qt::PlainText);
    accountNotice_->setStyleSheet(QString("color:%1;").arg(kBad));
    accountNotice_->hide();
    accounts_->addWidget(accountNotice_);
    gl->addWidget(acctBar);
    connect(marks_, &QListWidget::currentRowChanged, this, [this] {
        updateJoin();
        updateGameTab();
        gameTabOpened();
    });
    connect(marks_, &QListWidget::itemClicked, this, [this] { openGameTab(); });
    connect(marks_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* it) { joinRow(marks_->row(it)); });
    connect(marks_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        int r = marks_->row(marks_->itemAt(pos));
        if (r < 0 || r >= int(sorted_.size())) return;
        emit stateWanted();
        QMenu m(this);
        QAction* jn = m.addAction("Join");
        const auto& srv = sorted_[size_t(r)];
        const bool need = needsAccount(st_, srv), ready = !running_ && !need && !blocker(st_, srv);
        jn->setEnabled(ready || (need && !running_));
        QAction* wm = m.addAction(warming_ ? "Cancel download" : "Download resources");
        wm->setEnabled(warming_ || (ready && !isOpenDream(srv.addr)));
        QAction* rm = m.addAction("Remove server");
        QAction* got = m.exec(marks_->viewport()->mapToGlobal(pos));
        if (got == rm)
            emit serverRemoved(Q(sorted_[size_t(r)].addr));
        else if (got == jn)
            joinRow(r);
        else if (got == wm)
            warmRow(r);
    });

    // ================= RIGHT: Home | <game> | Details =================
    right_ = new QTabWidget(this);
    right_->setObjectName("right");
    right_->setTabsClosable(true);
    right_->setMovable(false);
    root->addWidget(right_, 1);
    auto* corner = new QWidget(right_);
    auto* ch = new QHBoxLayout(corner);
    ch->setContentsMargins(0, 0, 2, 2);
    ch->setSpacing(3);
    auto tool = [corner](const QIcon& ic, const QString& tip, const char* name) {
        auto* t = new QToolButton(corner);
        t->setProperty("iconbtn", true);
        t->setObjectName(name);
        t->setIcon(ic);
        t->setIconSize(QSize(14, 14));
        t->setFixedSize(20, 20);
        t->setToolTip(tip);
        t->setCursor(Qt::PointingHandCursor);
        return t;
    };
    openTool_ = tool(icons::plus(), "Open Location... (add a server by its address)", "opentool");
    detailsTool_ = tool(icons::details(), "Details: setup checklist, client log", "details");
    detailsTool_->setCheckable(true);
    gearTool_ = tool(icons::gear(), "Menu", "gear");
    gearTool_->setPopupMode(QToolButton::InstantPopup);
    ch->addWidget(openTool_);
    ch->addWidget(detailsTool_);
    ch->addWidget(gearTool_);
    right_->setCornerWidget(corner, Qt::TopRightCorner);
    connect(openTool_, &QToolButton::clicked, this, &PagerWindow::showAddServer);
    connect(detailsTool_, &QToolButton::toggled, this, [this](bool on) { setDetailsVisible(on); });

    // ---- Home ----
    home_ = new QWidget;
    home_->setObjectName("homepane");
    home_->setAttribute(Qt::WA_StyledBackground, true);
    auto* hv = new QVBoxLayout(home_);
    hv->setContentsMargins(0, 0, 0, 0);
    hv->setSpacing(0);
    auto row = [this](const QPixmap& icon, QWidget* body) {
        auto* w = new QWidget(home_);
        auto* h = new QHBoxLayout(w);
        h->setContentsMargins(8, 8, 8, 8);
        h->setSpacing(10);
        auto* il = new QLabel(w);
        il->setPixmap(icon);
        il->setFixedSize(icon.size());
        h->addWidget(il, 0, Qt::AlignTop);
        h->addWidget(body, 1);
        return w;
    };
    auto* findBody = new QLabel(home_);
    findBody->setTextFormat(Qt::RichText);
    findBody->setText("Find games to play!<br>" + anchor("saved", "Saved servers") + " | " +
                      anchor("open", "Open location\xe2\x80\xa6"));
    connect(findBody, &QLabel::linkActivated, this, [this](const QString& href) {
        if (href == "saved")
            marks_->setFocus();
        else if (href == "open")
            showAddServer();
    });
    hv->addWidget(row(icons::find(32), findBody));
    hv->addWidget(sep(home_));
    recent_ = new QLabel(home_);
    recent_->setObjectName("recent");
    recent_->setTextFormat(Qt::RichText);
    connect(recent_, &QLabel::linkActivated, this, [this](const QString& href) {
        const bool replay = href.startsWith("replay:");
        const QString addr = href.mid(href.indexOf(':') + 1);
        for (int i = 0; i < int(sorted_.size()); i++) {
            if (Q(sorted_[size_t(i)].addr) != addr) continue;
            marks_->setCurrentRow(i);
            if (replay)
                joinRow(i);
            else
                openGameTab();
            return;
        }
    });
    hv->addWidget(row(icons::recent(32), recent_));
    hv->addWidget(sep(home_));
    status_ = new QLabel(home_);
    status_->setObjectName("status");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->setContentsMargins(10, 8, 10, 8);
    status_->hide();
    hv->addWidget(status_);
    hv->addStretch(1);
    right_->addTab(home_, icons::home(), "Home");
    for (auto side : {QTabBar::LeftSide, QTabBar::RightSide})
        if (QWidget* b = right_->tabBar()->tabButton(0, side)) {
            b->hide();
            right_->tabBar()->setTabButton(0, side, nullptr);
        }

    // ---- the selected game's tab (opened by a click; closable) ----
    game_ = new QWidget(this);
    game_->setObjectName("gamepane");
    game_->setAttribute(Qt::WA_StyledBackground, true);
    auto* gv = new QVBoxLayout(game_);
    gv->setContentsMargins(14, 14, 14, 14);
    gv->setSpacing(8);
    auto* gh = new QHBoxLayout;
    gameIcon_ = new QLabel(game_);
    gameIcon_->setFixedSize(48, 48);
    auto* gnv = new QVBoxLayout;
    gameName_ = new ElidedLabel(game_);
    gameName_->setObjectName("gamename");
    gameName_->setStyleSheet("font-size:18px; font-weight:bold;");
    gameAddr_ = new QLabel(game_);
    gameAddr_->setObjectName("gameaddr");
    gameAddr_->setTextFormat(Qt::PlainText);
    gameAddr_->setWordWrap(true);
    gameAddr_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    gameAddr_->setStyleSheet(QString("color:%1;").arg(kDim));
    gnv->addWidget(gameName_);
    gnv->addWidget(gameAddr_);
    gh->addWidget(gameIcon_, 0, Qt::AlignTop);
    gh->addLayout(gnv, 1);
    gv->addLayout(gh);
    gameWhy_ = new QLabel(game_);
    gameWhy_->setObjectName("gamewhy");
    gameWhy_->setWordWrap(true);
    gameWhy_->setTextFormat(Qt::PlainText);
    gameWhy_->setStyleSheet(QString("color:%1;").arg(kBad));
    gv->addWidget(gameWhy_);
    gameNote_ = new QLabel(game_);
    gameNote_->setWordWrap(true);
    gameNote_->setTextFormat(Qt::PlainText);
    gameNote_->setStyleSheet(QString("color:%1;").arg(kDim));
    gv->addWidget(gameNote_);
    gameAccount_ = new ElidedLabel(game_);
    gameAccount_->setObjectName("gameaccount");
    gv->addWidget(gameAccount_);
    auto* gb = new QHBoxLayout;
    gameJoin_ = pill("Join", game_, "join");
    gameJoin_->setMinimumWidth(100);
    // Download resources: fetch the whole resource list into the shared cache without joining (the client's --prefetch
    // pass, which never enters the world; see net/session.h holdEntry).
    gameWarm_ = pill("Download resources", game_, "warm");
    gameWarm_->setToolTip(
        "Download this game's files now, so the first join starts complete. You do not join the game.");
    gameRemove_ = link("Remove server", game_, "remove");
    gb->addWidget(gameJoin_);
    gb->addSpacing(8);
    gb->addWidget(gameWarm_);
    gb->addSpacing(12);
    gb->addWidget(gameRemove_);
    gb->addStretch(1);
    gv->addLayout(gb);
    gameInfo_ = new QPlainTextEdit(game_);  // a widget that knows no markup
    gameInfo_->setObjectName("gameinfo");
    gameInfo_->setReadOnly(true);
    gameInfo_->setFrameShape(QFrame::NoFrame);
    gameInfo_->setStyleSheet("background:transparent; border:none;");
    gameInfo_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    gameInfo_->setMinimumHeight(60);
    gameInfo_->document()->setDocumentMargin(0);
    gameInfo_->hide();
    gv->addWidget(gameInfo_, 1);
    gv->addStretch(0);
    game_->hide();
    connect(gameJoin_, &QPushButton::clicked, this, [this] { joinRow(marks_->currentRow()); });
    connect(gameWarm_, &QPushButton::clicked, this, [this] { warmRow(marks_->currentRow()); });
    connect(gameRemove_, &QPushButton::clicked, this, [this] {
        int r = marks_->currentRow();
        if (r >= 0 && r < int(sorted_.size())) emit serverRemoved(Q(sorted_[size_t(r)].addr));
    });
    connect(right_, &QTabWidget::currentChanged, this, [this] { gameTabOpened(); });
    connect(right_, &QTabWidget::tabCloseRequested, this, [this](int i) {
        QWidget* w = right_->widget(i);
        if (w == details_)
            setDetailsVisible(false);
        else if (w == game_)
            closeTab(right_, game_, home_);
    });

    // ---- the gear menu: the BYOND items Fugue does ----
    gear_ = new QMenu(this);
    gear_->setObjectName("gearmenu");
    auto act = [this](const QString& text, const char* name, const QKeySequence& ks = {}, bool enabled = true) {
        QAction* x = gear_->addAction(text);
        x->setObjectName(name);
        if (!ks.isEmpty()) {
            x->setShortcut(ks);
            x->setShortcutContext(Qt::WindowShortcut);
        }
        x->setEnabled(enabled);
        addAction(x);  // shortcuts work with the menu closed
        return x;
    };
    connect(act("About Fugue...", "about"), &QAction::triggered, this, [this] {
        QMessageBox::about(this, "About Fugue",
                           QString("Fugue %1 \xe2\x80\x94 a native client and pager for BYOND games.\n"
                                   "Not made by or affiliated with BYOND.")
                               .arg(fugue::kVersion));
    });
    gear_->addSeparator();
    connect(act("Open Location...", "openloc", QKeySequence("Ctrl+O")), &QAction::triggered, this,
            &PagerWindow::showAddServer);
    connect(act("Logout", "logout", QKeySequence("Ctrl+L")), &QAction::triggered, this, [this] {
        // A guest's item reads "Sign in...": it opens the Sign in window and changes nothing until that succeeds. Signed in, Logout
        // goes through the caller (it also forgets a remembered guest choice), which then shows the Sign in window.
        if (cfg_.account.empty()) {
            showSignIn();
            return;
        }
        guest_ = false;
        emit signOutRequested(AccountKind::Byond);
    });
    gear_->addSeparator();
    connect(act("Preferences...", "prefs", QKeySequence("Ctrl+P")), &QAction::triggered, this,
            &PagerWindow::showPreferences);
    connect(act("Show Resources", "resources"), &QAction::triggered, this, [this] { showTab(SetupTab); });
    QAction* top = act("Stay on Top", "ontop");
    top->setCheckable(true);
    connect(top, &QAction::toggled, this, [this](bool on) {
        const bool vis = isVisible();
        setWindowFlag(Qt::WindowStaysOnTopHint, on);
        if (vis) show();
    });
    gear_->addSeparator();
    connect(act("Exit", "exit", QKeySequence("Ctrl+Q")), &QAction::triggered, this, &PagerWindow::requestQuit);
    gearTool_->setMenu(gear_);

    // ================= Details (the technical half; a right-pane tab, closed by default) =================
    details_ = new QWidget(this);
    auto* dl = new QVBoxLayout(details_);
    dl->setContentsMargins(4, 4, 4, 4);
    tabs_ = new QTabWidget(details_);
    dl->addWidget(tabs_);
    details_->hide();

    // ---- Setup: chips, account name, config, cache, checklist, the selected server's technical blocker ----
    auto* sw = new QWidget;
    auto* sl = new QVBoxLayout(sw);
    auto* chips = new QHBoxLayout;
    keyChip_ = new QLabel(sw);
    identChip_ = new QLabel(sw);
    clientChip_ = new QLabel(sw);
    chips->addWidget(keyChip_);
    chips->addWidget(identChip_);
    chips->addWidget(clientChip_);
    chips->addStretch(1);
    sl->addLayout(chips);
    auto* sf = new QFormLayout;
    acctEdit_ = new QLineEdit(sw);
    acctEdit_->setPlaceholderText("BYOND key (empty = play as a guest)");
    apply_ = pill("Apply", sw);
    auto* acr = new QHBoxLayout;
    acr->addWidget(acctEdit_, 1);
    acr->addWidget(apply_);
    sf->addRow("Account", acr);
    cfgPathLabel_ = new QLabel(sw);
    cfgPathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cfgPathLabel_->setWordWrap(true);
    sf->addRow("Config", cfgPathLabel_);
    cacheLabel_ = new QLabel(sw);
    cacheLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cacheLabel_->setWordWrap(true);
    sf->addRow("Resources", cacheLabel_);
    sl->addLayout(sf);
    joinNote_ = new QLabel(sw);
    joinNote_->setWordWrap(true);
    joinNote_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sl->addWidget(joinNote_);
    sl->addWidget(new QLabel("Readiness checklist", sw));
    checklist_ = new QPlainTextEdit(sw);
    checklist_->setObjectName("checklist");
    checklist_->setReadOnly(true);
    checklist_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    checklist_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    sl->addWidget(checklist_, 1);
    tabs_->addTab(sw, "Setup");
    connect(apply_, &QPushButton::clicked, this, [this] { emit accountApplied(acctEdit_->text().trimmed()); });

    // ---- Log ----
    log_ = new QPlainTextEdit;
    log_->setObjectName("log");
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(2000);
    log_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    tabs_->addTab(log_, "Log");

    signIn_ = new SignInDialog(this);
    connect(signIn_, &SignInDialog::signInRequested, this, &PagerWindow::signInRequested);
    connect(signIn_, &SignInDialog::savedSignInChosen, this, [this](const QString& name) {
        held_ = false;
        guest_ = false;
        emit savedSignInChosen(name);
        choosePage();
    });
    connect(signIn_, &SignInDialog::guestRequested, this, &PagerWindow::chooseGuest);
    connect(signIn_, &SignInDialog::autoSignInChanged, this, [this](bool on) {
        setAutoSignIn(on);
        emit autoSignInChanged(on);
    });
    rebuildRecent();
    choosePage();
}

// ---------------------------------------------------------------- state

void PagerWindow::setState(const account::Config& cfg, const Status& st) {
    cfg_ = cfg;
    st_ = st;
    haveState_ = true;
    sorted_ = cfg.sorted();
    if (!cfg.account.empty()) guest_ = false;
    showStatus();
    acctEdit_->setText(Q(cfg.account));
    std::string e;
    cfgPathLabel_->setText(Q(account::configPath(&e)));
    CacheStats cs = scanRscCache(rscDir());
    cacheLabel_->setText(
        QString("%1  (%2 files, %3 MiB)").arg(Q(rscDir())).arg(cs.files).arg(double(cs.bytes) / (1 << 20), 0, 'f', 1));
    rebuildServers();
    rebuildRecent();
    choosePage();
    updatePrefs();
}

void PagerWindow::updateState(const Status& st) {
    if (!haveState_ || st == st_) return;
    st_ = st;
    showStatus();
    choosePage();
}

void PagerWindow::showStatus() {
    auto chip = [](QLabel* l, const QString& text, const char* color) {
        l->setText(text);
        l->setStyleSheet(QString("color:%1; font-weight:600;").arg(color));
    };
    if (st_.keyTxtErr)
        chip(keyChip_, "key.txt: missing", kBad);
    else if (cfg_.account.empty())
        chip(keyChip_, "key.txt: not needed", kDim);
    else if (st_.hasKey())
        chip(keyChip_, "key.txt: ok", kOk);
    else
        chip(keyChip_, "key.txt: no block", kBad);
    if (cfg_.account.empty())
        chip(identChip_, "identity: not needed", kDim);
    else if (st_.hasIdentity)
        chip(identChip_, "identity: ok", kOk);
    else
        chip(identChip_, "identity: none", kBad);
    if (st_.clientErr)
        chip(clientChip_, "client: missing", kBad);
    else
        chip(clientChip_, "client: ok", kOk);
    std::string text;
    for (auto& l : windowChecklist(st_)) text += l + "\n";
    checklist_->setPlainText(Q(text));
    signIn_->setState(cfg_, st_);
}

void PagerWindow::choosePage() {
    const AccountState is = accountNow(st_, AccountKind::Byond).state;
    page_ =
        haveState_ && !busy_ && (is == AccountState::SignedIn || is == AccountState::Guest) ? ServersPage : SignInPage;
    updateAccounts();
    updateLocks();
    updateMenu();
    updateJoin();
    updateGameTab();
    updatePrefs();
}

PagerWindow::Page PagerWindow::page() const { return page_; }

// A row for every kind of account this Fugue can use.
void PagerWindow::updateAccounts() {
    for (const AccountType* t : accountTypes()) {
        const AccountKind kind = t->kind;
        AccountRow*& row = accountRows_[kind];
        if (!st_.of(kind)) {
            if (row) row->hide();
            continue;
        }
        if (!row) {
            row = new AccountRow(*t, this);
            accounts_->addWidget(row);
            connect(row, &AccountRow::signInPressed, this, [this, kind] {
                if (kind == AccountKind::Byond)
                    showSignIn();  // a guest stays a guest unless the Sign in window succeeds
                else
                    showSignIn(kind);
            });
            connect(row, &AccountRow::signOutPressed, this, [this, kind] { emit signOutRequested(kind); });
            connect(row, &AccountRow::guestPressed, this, [this, kind] { chooseGuest(kind); });
        }
        row->show();
        row->set(accountNow(st_, kind), signIn_->busy(kind), signingOut(kind), st_.accounts.size() == 1);
    }
}

void PagerWindow::chooseGuest(AccountKind kind) {
    if (kind == AccountKind::Byond) {
        guest_ = true;
        held_ = false;
    }
    emit guestRequested(kind);
    choosePage();
}

// ---------------------------------------------------------------- the Sign in window

void PagerWindow::showSignIn() {
    right_->setCurrentWidget(home_);
    showSignIn(AccountKind::Byond);
}
void PagerWindow::showSignIn(AccountKind kind, const QString& why) { signIn_->ask(kind, why); }
QDialog* PagerWindow::signInDialog() const { return signIn_; }
bool PagerWindow::signInVisible() const { return signIn_->isVisible(); }

void PagerWindow::setGuestChosen(bool guest) {
    guest_ = guest;
    choosePage();
}

void PagerWindow::setAutoSignIn(bool on) {
    autoSignIn_ = on;
    signIn_->setAutoSignIn(on);
    if (!prefsAuto_) return;
    const QSignalBlocker hold(prefsAuto_);
    prefsAuto_->setChecked(on);
}
bool PagerWindow::autoSignInChecked() const { return autoSignIn_; }

void PagerWindow::askAtStart(bool accountGiven, bool forLink) {
    const bool confirm = choiceAtStart(cfg_.account, accountGiven, guest_, autoSignIn_).held;
    if (confirm && !forLink) return holdSignIn();
    held_ = held_ || confirm;
    if (forLink) return choosePage();
    const bool chosen = std::ranges::any_of(st_.accounts, [this](const AccountStatus& a) {
        const AccountStatus is = accountNow(st_, a.kind);
        const bool gone = is.state == AccountState::Ended && !is.until;
        return is.handedOver || (is.state != AccountState::None && !gone);
    });
    if (!chosen) showSignIn();
}

void PagerWindow::holdSignIn() {
    held_ = true;
    choosePage();
    showSignIn();
}

void PagerWindow::setSigningIn(bool busy, AccountKind kind) {
    signIn_->setBusy(kind, busy);
    if (kind == AccountKind::Byond) busy_ = busy;
    choosePage();
}
bool PagerWindow::signingIn() const { return signIn_->busy(); }

void PagerWindow::setSigningOut(bool busy, AccountKind kind) {
    if (busy)
        signingOut_.insert(kind);
    else
        signingOut_.erase(kind);
    choosePage();
}
bool PagerWindow::signingOut(AccountKind kind) const { return signingOut_.contains(kind); }

void PagerWindow::closeSignIn(AccountKind kind) {
    if (kind == AccountKind::Byond) held_ = false;
    signIn_->setError(kind, {});
    signIn_->accept();
    choosePage();
}

void PagerWindow::setSignInError(const QString& plain, AccountKind kind) { signIn_->setError(kind, plain); }

void PagerWindow::askForCode(const QString& plain, AccountKind kind) {
    signIn_->askForCode(kind, plain);
    choosePage();
}

void PagerWindow::submitSignIn(const QString& user, const QString& password) {
    signIn_->submit(AccountKind::Byond, user, password);
}

// ---------------------------------------------------------------- the game list

void PagerWindow::rebuildServers() {
    int keep = marks_->currentRow();
    const QString was = keep >= 0 ? marks_->item(keep)->data(kAddr).toString() : QString();
    const QSignalBlocker hold(marks_);
    marks_->clear();
    for (int i = 0; i < int(sorted_.size()); i++) {
        const auto& s = sorted_[size_t(i)];
        auto* it = new QListWidgetItem(Q(s.name),
                                       marks_);  // ONE label per row: the name (an added server's name is its address)
        it->setData(kAddr, Q(s.addr));
        it->setData(Qt::DecorationRole, icons::gameIcon(Q(s.name), 16));
    }
    if (!sorted_.empty()) marks_->setCurrentRow(keep >= 0 && keep < int(sorted_.size()) ? keep : 0);
    applyFilter();
    updateLocks();
    updateJoin();
    updateGameTab();
    if (const auto* now = marks_->currentItem(); now && now->data(kAddr).toString() != was) gameTabOpened();
}

// A lock on every server that cannot be joined as things are, with the reason.
void PagerWindow::updateLocks() {
    for (int i = 0; i < marks_->count() && i < int(sorted_.size()); i++) {
        const QString why = whyNot(sorted_[size_t(i)]);
        QListWidgetItem* it = marks_->item(i);
        it->setData(kBlocked, !why.isEmpty());
        it->setToolTip(Q(sorted_[size_t(i)].addr) + (why.isEmpty() ? "" : "\n" + why));
    }
}

void PagerWindow::rebuildRecent() {
    std::vector<const account::Server*> played;
    for (auto& s : sorted_)
        if (!s.lastPlayed.isZero()) played.push_back(&s);
    std::stable_sort(played.begin(), played.end(),
                     [](auto* x, auto* y) { return x->lastPlayed.sec > y->lastPlayed.sec; });
    if (played.size() > 3) played.resize(3);
    QString t;
    for (auto* s : played) {
        if (!t.isEmpty()) t += "<br>";
        t += anchor("open:" + Q(s->addr), Q(s->name)) + " | " + anchor("replay:" + Q(s->addr), "Replay");
    }
    if (t.isEmpty()) t = QString("<span style=\"color:%1;\">Games you play show up here.</span>").arg(kDim);
    recent_->setText(t);
}

void PagerWindow::setFilter(const QString& text) {
    filter_->setText(text);
    applyFilter();
}
void PagerWindow::applyFilter() {
    const QString f = filter_->text().trimmed();
    for (int i = 0; i < marks_->count(); i++) {
        QListWidgetItem* it = marks_->item(i);
        const bool match = f.isEmpty() || it->text().contains(f, Qt::CaseInsensitive) ||
                           it->data(kAddr).toString().contains(f, Qt::CaseInsensitive);
        it->setHidden(!match);
    }
}
int PagerWindow::visibleGameCount() const {
    int n = 0;
    for (int i = 0; i < marks_->count(); i++) n += !marks_->item(i)->isHidden();
    return n;
}

void PagerWindow::warmRow(int r) {
    if (warming_) {
        emit warmCancelRequested();
        return;
    }  // the button reads "Cancel download" while one runs
    emit stateWanted();
    if (r < 0 || r >= int(sorted_.size()) || running_ || blocker(st_, sorted_[size_t(r)])) return;
    if (needsAccount(st_, sorted_[size_t(r)])) {
        setAccountStatus("Sign in, or choose Play as guest, to download a game's resources.");
        return;
    }
    marks_->setCurrentRow(r);
    emit warmRequested(Q(sorted_[size_t(r)].addr), sorted_[size_t(r)].hub, Q(cfg_.account));
}
bool PagerWindow::warmEnabled() const { return gameWarm_->isEnabled(); }
QString PagerWindow::gameNoteText() const { return gameNote_->isHidden() ? QString() : gameNote_->text(); }

void PagerWindow::setWarming(bool on, const QString& progress, bool error) {
    warming_ = on;
    warmNote_ = progress;
    setStatus(progress, error);
    updateJoin();
    updateGameTab();
    updatePrefs();
}

// Join stays usable during a download: the caller stops the download first (what arrived is kept), and the game's own join
// fetches the rest, what it draws first.
void PagerWindow::joinRow(int r) {
    if (r < 0 || r >= int(sorted_.size()) || running_) return;
    emit stateWanted();
    const account::Server s = sorted_[size_t(r)];
    const bool need = needsAccount(st_, s);
    if (!need && blocker(st_, s)) return;
    marks_->setCurrentRow(r);
    if (!need) {
        emit joinRequested(Q(s.addr), s.hub, Q(cfg_.account));
        return;
    }
    if (!signingOut(accountFor(s.addr))) setAccountStatus("Sign in, or choose Play as guest, to join a game.");
    emit accountNeeded(Q(s.addr), s.hub, whySignIn(st_, s));
}

AccountStatus PagerWindow::accountNow(const Status& st, AccountKind kind) const {
    return pager::accountNow(st, kind, {guest_, held_});
}

bool PagerWindow::needsAccount(const Status& st, const account::Server& s) const {
    const AccountKind kind = accountFor(s.addr);
    // A join that comes while a sign-in to that account runs is for the account; one during a sign-out is not.
    const bool changing = signIn_->busy(kind) || signingOut(kind);
    return pager::needsAccount(st, s, changing ? AccountState::None : accountNow(st, kind).state);
}

QString PagerWindow::whySignIn(const Status& st, const account::Server& s) const { return Q(pager::whySignIn(st, s)); }

QString PagerWindow::whyNot(const account::Server& s) const {
    if (const auto b = plainBlocker(st_, s)) return Q(*b);
    if (!needsAccount(st_, s)) return {};
    const AccountKind kind = accountFor(s.addr);
    return QString(signingOut(kind)      ? "Signing out of %1\xe2\x80\xa6"
                   : signIn_->busy(kind) ? "Signing in to %1\xe2\x80\xa6"
                                         : "Sign in to %1, or choose Play as guest, to join.")
        .arg(accountType(kind).name);
}

// Which account plays on s; nothing where this Fugue has none for it.
void PagerWindow::showGameAccount(const account::Server& s) {
    const AccountKind kind = accountFor(s.addr);
    gameAccount_->setVisible(st_.of(kind));
    if (!st_.of(kind)) return gameAccount_->say({});
    const QString whose = QString("%1 account: ").arg(accountType(kind).name);
    const AccountStatus is = accountNow(st_, kind);
    if (is.handedOver) return gameAccount_->say(whose + kHandedOverAccount);
    const bool ended = is.state == AccountState::Ended && is.until;
    if (is.state == AccountState::SignedIn || ended)
        gameAccount_->say(whose, Q(is.name), ended ? ", sign-in ended" : "");
    else
        gameAccount_->say(whose + (is.state == AccountState::Guest ? "playing as a guest" : "not signed in"));
}

void PagerWindow::showAddServer() {
    addRow_->show();
    addEdit_->setFocus();
}

QString PagerWindow::submitAddServer(const QString& text) {
    std::string err;
    auto ad = parseServer(text.toStdString(), &err);
    if (!ad) {
        addRow_->show();
        addMsg_->setText(plainTargetError(err));
        addMsg_->show();
        return addMsg_->text();
    }
    addEdit_->clear();
    addMsg_->hide();
    addRow_->hide();
    emit serverAdded(Q(*ad));
    if (isOpenDream(*ad)) emit serverOpened(Q(*ad));
    for (int i = 0; i < int(sorted_.size()); i++)
        if (QString::fromStdString(sorted_[size_t(i)].addr).compare(Q(*ad), Qt::CaseInsensitive) == 0)
            marks_->setCurrentRow(i);
    return {};
}

void PagerWindow::updateJoin() {
    const int r = marks_->currentRow();
    const bool valid = r >= 0 && r < int(sorted_.size());
    const bool need = valid && needsAccount(st_, sorted_[size_t(r)]);
    const bool ready = valid && !running_ && !need && !blocker(st_, sorted_[size_t(r)]);
    gameJoin_->setEnabled(ready || (need && !running_));
    gameWarm_->setText(warming_ ? "Cancel download" : "Download resources");
    gameWarm_->setToolTip(
        warming_ ? "Stop the download. What arrived is kept, and Join still works."
                 : "Download this game's files now, so the first join starts complete. You do not join the game.");
    gameWarm_->setEnabled(warming_ || ready);
    if (!valid) {
        joinNote_->setText(sorted_.empty() ? "No saved servers." : "Select a server.");
        joinNote_->setStyleSheet(QString("color:%1;").arg(kDim));
        if (sorted_.empty() && !running_) setStatus("Add a server to play: press Open... and type its address.");
        return;
    }
    if (auto b = blocker(st_, sorted_[size_t(r)])) {
        joinNote_->setText("\xe2\x9a\xa0 " + Q(windowWording(*b)));
        joinNote_->setStyleSheet(QString("color:%1;").arg(kBad));
    } else if (need) {
        joinNote_->setText(whyNot(sorted_[size_t(r)]));
        joinNote_->setStyleSheet(QString("color:%1;").arg(kDim));
    } else {
        const auto& srv = sorted_[size_t(r)];
        const AccountStatus as = accountNow(st_, accountFor(srv.addr));
        joinNote_->setText("Ready to join " + Q(srv.addr) +
                           (as.handedOver                        ? QString(".")
                            : as.state == AccountState::SignedIn ? " as " + Q(as.name) + "."
                            : as.state == AccountState::Guest    ? QString(" as a guest.")
                                                                 : QString(".")));
        joinNote_->setStyleSheet(QString("color:%1;").arg(kOk));
    }
    if (status_->text().startsWith("Add a server to play")) setStatus({});
}

void PagerWindow::updateGameTab() {
    const int r = marks_->currentRow();
    if (r < 0 || r >= int(sorted_.size())) {
        closeTab(right_, game_, home_);
        return;
    }
    const auto& s = sorted_[size_t(r)];
    const QString title = Q(s.name);
    gameIcon_->setPixmap(icons::gameIcon(title, 48));
    gameName_->say({}, title);
    gameAddr_->setText(Q(s.addr));
    gameWarm_->setVisible(!isOpenDream(s.addr));
    showGameAccount(s);
    showServerInfo(s);
    const auto b = plainBlocker(st_, s);
    QString note;
    if (running_)
        note = runNote_.isEmpty() ? QString("The game is running.") : runNote_;
    else if (warming_)
        note = warmNote_;
    else if (!b && needsAccount(st_, s))
        note = whyNot(s);
    else if (isOpenDream(s.addr))
        note = "An OpenDream server.";
    else if (!b)
        note = Q(plainWarmState(s));
    gameNote_->setText(note);
    gameNote_->setStyleSheet(QString("color:%1;").arg(kDim));
    gameNote_->setVisible(!note.isEmpty());
    const int ix = right_->indexOf(game_);
    if (ix >= 0) {
        right_->setTabText(ix, title.size() > 28 ? title.left(27) + "\xe2\x80\xa6" : title);
        right_->setTabIcon(ix, QIcon(icons::gameIcon(title, 16)));
    }
}

void PagerWindow::openGameTab() {
    int ix = right_->indexOf(game_);
    if (ix < 0) ix = right_->insertTab(1, game_, QString());
    updateGameTab();
    if (right_->indexOf(game_) >= 0) right_->setCurrentWidget(game_);
    gameTabOpened();
}
void PagerWindow::gameTabOpened() {
    const int r = marks_->currentRow();
    if (right_->currentWidget() != game_ || r < 0 || r >= int(sorted_.size())) return;
    if (isOpenDream(sorted_[size_t(r)].addr)) emit serverOpened(Q(sorted_[size_t(r)].addr));
}

void PagerWindow::setServerAsking(const QString& addr) {
    if (infos_[addr].text.isEmpty()) setServerInfo(addr, {"Asking the server\xe2\x80\xa6", {}});
}
void PagerWindow::setServerInfo(const QString& addr, const ServerInfo& info) {
    infos_[addr] = info;
    const int r = marks_->currentRow();
    if (r >= 0 && r < int(sorted_.size()) && Q(sorted_[size_t(r)].addr) == addr) showServerInfo(sorted_[size_t(r)]);
}
void PagerWindow::showServerInfo(const account::Server& s) {
    const auto said = infos_.find(Q(s.addr));
    const ServerInfo info = said == infos_.end() ? ServerInfo{} : said->second;
    if (gameInfo_->toPlainText() != info.text) gameInfo_->setPlainText(info.text);
    gameInfo_->setVisible(!info.text.isEmpty());
    const auto b = plainBlocker(st_, s);
    gameWhy_->setText(b ? Q(*b) : info.problem);
    gameWhy_->setVisible(!gameWhy_->text().isEmpty());
}
QString PagerWindow::gameTabTitle() const {
    const int ix = right_->indexOf(game_);
    return ix < 0 ? QString() : right_->tabText(ix);
}

void PagerWindow::setStatus(const QString& plain, bool error) {
    status_->setText(plain);
    status_->setStyleSheet(QString("color:%1;").arg(error ? kBad : kDim));
    status_->setVisible(!plain.isEmpty());
    if (error && !plain.isEmpty()) {  // where the player pressed Join, too; until the page is next drawn
        gameNote_->setText(plain);
        gameNote_->setStyleSheet(status_->styleSheet());
        gameNote_->show();
    }
}

void PagerWindow::setAccountStatus(const QString& plain) {
    setStatus(plain, true);
    accountStatus_ = plain;
}
void PagerWindow::clearAccountStatus() {
    if (!accountStatus_.isEmpty() && status_->text() == accountStatus_) setStatus({});
    accountStatus_.clear();
}

void PagerWindow::setAccountNotice(const QString& plain) {
    accountNotice_->setText(plain);
    accountNotice_->setVisible(!plain.isEmpty());
}

void PagerWindow::reload(const CheckOptions& opt) {
    std::string e;
    auto cfg = account::loadConfig(&e);
    if (!cfg) {
        cfg = account::Config{};
        cfg->servers = account::defaultServers();
    }
    setState(*cfg, check(*cfg, opt));
}

// ---------------------------------------------------------------- menu / preferences / clear cache

void PagerWindow::updateMenu() {
    QAction* lo = menuAction("logout");
    if (!lo) return;
    lo->setText(cfg_.account.empty() ? "Sign in..." : "Logout");
}
QMenu* PagerWindow::gearMenu() const { return gear_; }
QAction* PagerWindow::menuAction(const QString& name) const {
    for (QAction* x : gear_->actions())
        if (x->objectName() == name) return x;
    return nullptr;
}

void PagerWindow::showPreferences() {
    if (!prefs_) {
        prefs_ = new QDialog(this);
        prefs_->setObjectName("preferences");
        prefs_->setWindowTitle("Preferences");
        auto* v = new QVBoxLayout(prefs_);
        v->setSpacing(10);
        auto* h0 = new QLabel("Account", prefs_);
        h0->setStyleSheet("font-weight:bold;");
        v->addWidget(h0);
        prefsAccount_ = new QLabel(prefs_);
        prefsAccount_->setObjectName("prefsaccount");
        prefsAccount_->setWordWrap(true);
        prefsAccount_->setTextFormat(Qt::PlainText);
        v->addWidget(prefsAccount_);
        prefsAuto_ = checkBox("Sign in automatically when Fugue starts", prefs_, "prefsautosignin");
        prefsAuto_->setChecked(autoSignIn_);
        v->addWidget(prefsAuto_);
        connect(prefsAuto_, &QCheckBox::toggled, this, [this](bool on) {
            if (on == autoSignIn_) return;
            setAutoSignIn(on);
            emit autoSignInChanged(on);
        });
        v->addWidget(sep(prefs_));
        auto* h1 = new QLabel("Window", prefs_);
        h1->setStyleSheet("font-weight:bold;");
        v->addWidget(h1);
        prefsDetails_ = checkBox("Show technical details (setup checklist, client log)", prefs_, "prefsdetails");
        v->addWidget(prefsDetails_);
        connect(prefsDetails_, &QCheckBox::toggled, this, [this](bool on) { setDetailsVisible(on); });
        v->addWidget(sep(prefs_));
        auto* h2 = new QLabel("Cache", prefs_);
        h2->setStyleSheet("font-weight:bold;");
        v->addWidget(h2);
        prefsCache_ = new QLabel(prefs_);
        prefsCache_->setObjectName("prefscache");
        prefsCache_->setWordWrap(true);
        v->addWidget(prefsCache_);
        auto* ch = new QHBoxLayout;
        prefsClear_ = pill("Clear cache...", prefs_, "clearcache");
        ch->addWidget(prefsClear_);
        ch->addStretch(1);
        v->addLayout(ch);
        connect(prefsClear_, &QPushButton::clicked, this, &PagerWindow::requestClearCache);
        v->addStretch(1);
        auto* bh = new QHBoxLayout;
        bh->addStretch(1);
        auto* close = pill("Close", prefs_, "prefsclose");
        bh->addWidget(close);
        v->addLayout(bh);
        connect(close, &QPushButton::clicked, prefs_, &QDialog::close);
        prefs_->resize(480, 380);
    }
    updatePrefs();
    prefs_->show();
    prefs_->raise();
}
QDialog* PagerWindow::preferencesDialog() const { return prefs_; }

// What is remembered of the accounts, and what takes that away again.
QString PagerWindow::prefsAccountText() const {
    // Fugue never keeps the password: the identity is the sign-in, and it does not expire on its own.
    QString byond;
    if (!cfg_.account.empty() && st_.hasIdentity)
        byond = "Signed in as " + Q(cfg_.account) + ". This computer keeps a sign-in for " + Q(cfg_.account) +
                ", so you sign in only once here. Fugue never saves your password. Logout keeps the sign-in; Clear "
                "cache removes it.";
    else if (!cfg_.account.empty())
        byond = "Not signed in on this computer as " + Q(cfg_.account) +
                ". Sign in once and Fugue keeps a sign-in for this computer; it never saves your password.";
    else
        byond = QString(guest_ ? "Playing as a guest." : "Not signed in.") +
                " Sign in once and Fugue keeps a sign-in for this computer; it never saves your password.";
    const AccountStatus* a = st_.of(AccountKind::Ss14);
    if (!a) return byond;
    QString ss14 = Q(describeAccount(*a)) + ".";
    if (a->handedOver)
        ss14 = QString(kHandedOverAccount) + ". Fugue does not save it and never signs out of it.";
    else if (a->state == AccountState::SignedIn)
        ss14 += " Sign out and Clear cache remove this sign-in and end it at the account service, too.";
    else if (a->state == AccountState::Ended)
        ss14 += " Sign in again to use it. Clear cache removes what is left of it.";
    else if (a->state == AccountState::Guest)
        ss14 = "playing as a guest. Sign in to change that. Clear cache forgets the choice.";
    return "BYOND: " + byond + "\n\nSpace Station 14: " + ss14;
}

void PagerWindow::updatePrefs() {
    if (!prefs_) return;
    {
        const QSignalBlocker hold(prefsDetails_);
        prefsDetails_->setChecked(detailsVisible());
    }
    prefsAccount_->setText(prefsAccountText());
    prefsAuto_->setText(st_.of(AccountKind::Ss14) ? "Sign in to BYOND automatically when Fugue starts"
                                                  : "Sign in automatically when Fugue starts");
    CachePlan p = planClearCache();
    const auto signIns = std::ranges::count_if(p.items, [](const CacheItem& i) { return i.signIn.has_value(); });
    uint64_t rsc = 0, rscFiles = 0;
    for (auto& i : p.items) {
        if (i.path == rscDir()) {
            rsc = i.bytes;
            rscFiles = i.files;
        }
    }
    QString t =
        p.empty()
            ? QString("Nothing is cached.")
            : QString(
                  "Cached: %1 saved sign-in%2, %3 of game resources (%4 file%5). Your servers and settings are kept.")
                  .arg(signIns)
                  .arg(signIns == 1 ? "" : "s")
                  .arg(Q(humanBytes(rsc)))
                  .arg(rscFiles)
                  .arg(rscFiles == 1 ? "" : "s");
    prefsCache_->setText(t);
    prefsClear_->setEnabled(!running_ && !warming_ && signingOut_.empty() && !p.empty());
    prefsClear_->setToolTip(running_               ? "Close the game first."
                            : warming_             ? "Wait for the download to finish."
                            : !signingOut_.empty() ? "Wait for the sign-out to finish."
                                                   : QString());
    prefs_->ensurePolished();
    if (const int h = prefs_->layout()->totalHeightForWidth(prefs_->width()); h > prefs_->height())
        prefs_->resize(prefs_->width(), h);
}

void PagerWindow::setConfirmHook(std::function<bool(const QString&, const QString&)> hook) {
    confirm_ = std::move(hook);
}

void PagerWindow::requestClearCache() {
    if (running_) {
        setStatus("Close the game before clearing the cache.", true);
        return;
    }
    if (warming_) {
        setStatus("Wait for the resource download to finish before clearing the cache.", true);
        return;
    }
    if (!signingOut_.empty()) return;
    CachePlan p = planClearCache();
    const QString title = "Clear cache";
    const QString text = "This removes:\n\n" + Q(describeClearCache(p));
    bool yes;
    if (confirm_)
        yes = confirm_(title, text);
    else {
        QMessageBox box(QMessageBox::Warning, title,
                        p.empty() ? "There is nothing cached to remove." : "Remove these cached files?",
                        p.empty() ? QMessageBox::Ok : (QMessageBox::Yes | QMessageBox::No), this);
        box.setInformativeText(text);
        if (!p.empty()) box.setDefaultButton(QMessageBox::No);
        yes = box.exec() == QMessageBox::Yes;
    }
    if (yes && !p.empty()) emit clearCacheRequested();
    updatePrefs();
}

// ---------------------------------------------------------------- log / details

void PagerWindow::appendLog(const QString& text) {
    QString t = text;
    if (t.endsWith('\n')) t.chop(1);
    log_->appendPlainText(t);
}
QString PagerWindow::logText() const { return log_->toPlainText(); }
void PagerWindow::setClientRunning(bool running, const QString& note) {
    running_ = running;
    runNote_ = note;
    if (running) setStatus(note.isEmpty() ? QString("The game is running.") : note);
    updateJoin();
    updateGameTab();
    updatePrefs();
    if (!running && parked_) showPager();
    updateTray();
}

bool PagerWindow::trayAvailable() const { return trayHook_ ? trayHook_() : QSystemTrayIcon::isSystemTrayAvailable(); }
void PagerWindow::setTrayHook(std::function<bool()> available) { trayHook_ = std::move(available); }
void PagerWindow::setNoticeHook(std::function<void(const QString&, const QString&)> hook) { notice_ = std::move(hook); }
QSystemTrayIcon* PagerWindow::trayIcon() const { return tray_; }
bool PagerWindow::hiddenToTray() const { return parked_ && isHidden(); }

void PagerWindow::updateTray() {
    if (!running_ || !trayAvailable()) {
        if (tray_) tray_->hide();
        return;
    }
    if (!tray_) {
        tray_ = new QSystemTrayIcon(windowIcon(), this);
        auto* m = new QMenu(this);
        m->setObjectName("traymenu");
        QAction* open = m->addAction("Open Fugue");
        open->setObjectName("trayopen");
        connect(open, &QAction::triggered, this, &PagerWindow::showPager);
        m->addSeparator();
        QAction* exit = m->addAction("Exit");
        exit->setObjectName("trayexit");
        connect(exit, &QAction::triggered, this, &PagerWindow::requestQuit);
        tray_->setContextMenu(m);
        connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
            if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) showPager();
        });
        trayWatch_ = new QTimer(this);
        trayWatch_->setInterval(2000);
        connect(trayWatch_, &QTimer::timeout, this, [this] {
            if (hiddenToTray() && !trayAvailable())
                showPager();  // the panel went away: nothing would bring the window back
        });
    }
    tray_->setToolTip("Fugue: a game is running");
    tray_->show();
}

void PagerWindow::showPager() {
    // A Wayland client cannot un-minimize its window; mapping it again brings it back.
    if (parked_ && QGuiApplication::platformName().startsWith("wayland")) hide();
    parked_ = false;
    if (trayWatch_) trayWatch_->stop();
    if (isMinimized())
        showNormal();
    else
        show();
    raise();
    activateWindow();
}

void PagerWindow::closeEvent(QCloseEvent* e) {
    if (quitting_ || qApp->isSavingSession()) {
        e->accept();
        return;
    }
    switch (closeAction(running_, trayAvailable())) {
        case CloseAction::Quit:
            e->accept();
            requestQuit();
            return;
        case CloseAction::HideToTray:
            e->ignore();
            parked_ = true;
            updateTray();
            hide();
            trayWatch_->start();
            if (!trayNoticed_) {
                trayNoticed_ = true;
                const QString title = "Fugue is still running";
                const QString text = "The game keeps running. Click the Fugue icon to open the pager again.";
                if (notice_)
                    notice_(title, text);
                else
                    tray_->showMessage(title, text);
            }
            return;
        case CloseAction::Minimize:
            e->ignore();
            parked_ = true;
            showMinimized();
            return;
    }
}

bool PagerWindow::confirmQuit() {
    if (!running_) return true;
    const QString title = "Exit Fugue";
    const QString text = "A game is still running. Exiting Fugue closes the game.";
    if (confirm_) return confirm_(title, text);
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::No, this);
    box.setInformativeText("Exit anyway?");
    box.setDefaultButton(QMessageBox::No);
    return box.exec() == QMessageBox::Yes;
}

void PagerWindow::requestQuit() {
    if (!confirmQuit()) return;
    quitting_ = true;
    emit quitRequested();
}

// Every quit reaches the application as QEvent::Quit, which closes the windows. One this window did not ask for comes from
// the platform: on macOS, Cmd+Q or the Dock's Quit, which ask like Exit; elsewhere the session ending, which nothing may veto.
bool PagerWindow::eventFilter(QObject* o, QEvent* e) {
    if (o != qApp || e->type() != QEvent::Quit) return QWidget::eventFilter(o, e);
#ifdef Q_OS_MACOS
    if (!quitting_ && !confirmQuit()) {
        e->ignore();
        return true;
    }
#endif
    quitting_ = true;
    QTimer::singleShot(0, this, [this] { quitting_ = false; });  // still running: another window refused the quit
    return false;
}

void PagerWindow::setDetailsVisible(bool on) {
    const int ix = right_->indexOf(details_);
    if (on && ix < 0) right_->addTab(details_, icons::details(), "Details");
    if (on) right_->setCurrentWidget(details_);
    if (!on && ix >= 0) closeTab(right_, details_, home_);
    {
        const QSignalBlocker hold(detailsTool_);
        detailsTool_->setChecked(on);
    }
    updatePrefs();
}
bool PagerWindow::detailsVisible() const { return right_->indexOf(details_) >= 0; }
void PagerWindow::showTab(Tab t) {
    setDetailsVisible(true);
    tabs_->setCurrentIndex(int(t));
}

QString PagerWindow::joinBlockerText() const {
    int r = marks_->currentRow();
    if (r < 0 || r >= int(sorted_.size())) return {};
    return whyNot(sorted_[size_t(r)]);
}
bool PagerWindow::joinEnabled() const { return gameJoin_->isEnabled(); }
int PagerWindow::bookmarkCount() const { return marks_->count(); }
void PagerWindow::selectBookmark(int row) { marks_->setCurrentRow(row); }
QString PagerWindow::checklistText() const { return checklist_->toPlainText(); }
QString PagerWindow::statusText() const { return status_->text(); }
QString PagerWindow::accountText(AccountKind kind) const {
    const auto it = accountRows_.find(kind);
    return it == accountRows_.end() ? QString() : it->second->text();
}
QString PagerWindow::signInErrorText() const { return signIn_->messageText(AccountKind::Byond); }

}  // namespace fugue::pager
