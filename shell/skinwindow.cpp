#include "shell/skinwindow.h"
#include "skin/compactlayout.h"
#include "shell/compactdiag.h"
#include "shell/compactmode.h"
#include "shell/compactpopup.h"
#include "shell/compacticons.h"
#include "shell/macrodialog.h"
#include "shell/mapmenu.h"
#include "shell/mapwidget.h"
#include "shell/popupgeometry.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <QRegularExpression>
#include <QCloseEvent>
#include <QCursor>
#include <cstdlib>
#include <QAction>
#include <QApplication>
#include <QActionGroup>
#include <QKeyEvent>
#include <QLabel>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QMetaObject>
#include <QTimer>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QMoveEvent>
#include <QResizeEvent>
#include <QShowEvent>
#include <QScreen>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QWindow>
#include "model/browsing.h"
#include "shell/browserpane.h"
#include "shell/fugueicon.h"
#include "shell/paste.h"
#include "shell/skinfont.h"
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace fugue::shell {

namespace {
// An OUTPUT control's document. Server HTML and client.script CSS reach it, and Qt would read any local path an <img> or
// a url() names: a declined resource falls through to the document's own file loader and then to the image handler's.
// Chat icons are inline data: images (shell/chaticons.h), so anything else is answered with a blank image, which stops
// both fallbacks.
class OutputDocument : public QTextDocument {
public:
    using QTextDocument::QTextDocument;

protected:
    QVariant loadResource(int type, const QUrl& name) override {
        if (name.scheme().compare("data", Qt::CaseInsensitive) == 0) return QTextDocument::loadResource(type, name);
        if (type != QTextDocument::ImageResource) return QVariant();
        QImage none(1, 1, QImage::Format_ARGB32);
        none.fill(Qt::transparent);
        return none;
    }
};

// A space typed at the end of the command bar asks the completer (`say` becomes `say "`). Anywhere else, or when
// the completer declines, the space types normally.
class SpaceCompleterFilter : public QObject {
public:
    SpaceCompleterFilter(QLineEdit* le, const SkinWindow::SpaceCompleter* c) : QObject(le), le_(le), c_(c) {}
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() != QEvent::KeyPress || !*c_) return QObject::eventFilter(o, e);
        auto* k = static_cast<QKeyEvent*>(e);
        if (k->key() != Qt::Key_Space || (k->modifiers() & ~Qt::KeypadModifier) || le_->hasSelectedText() ||
            le_->cursorPosition() != le_->text().size())
            return QObject::eventFilter(o, e);
        QString out;
        if (!(*c_)(le_->text(), out)) return QObject::eventFilter(o, e);
        le_->setText(out);
        le_->setCursorPosition(out.size());
        return true;
    }

private:
    QLineEdit* le_;
    const SkinWindow::SpaceCompleter* c_;
};

// The verb menu takes no notice of the middle button: a middle press off it neither closes it nor reaches the map, and
// one on it picks nothing (stock 516.1689, tests/data/hover-world round3 mmidother).
class MenuIgnoresMiddle : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if ((e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonRelease ||
             e->type() == QEvent::MouseButtonDblClick) &&
            static_cast<QMouseEvent*>(e)->button() == Qt::MiddleButton)
            return true;
        return QObject::eventFilter(o, e);
    }
};

// A winset colour: "#rrggbb" or a name. "none", "" and anything unreadable give an invalid colour (the default look).
QColor skinColor(const std::string& v) {
    std::string t = skin::lowerAscii(skin::trimSpace(v));
    return t.empty() || t == "none" ? QColor() : QColor(QString::fromStdString(t));
}

// One CHILD's divider, as a widget the player can drag. Stock DreamSeeker behaves as follows:
//   - the grab area is the 4 px bar itself;
//   - the pointer shows the split cursor;
//   - show-splitter = false leaves nothing to grab; lock = left does not stop a drag;
//   - the panes do not move while the button is held; the layout changes on release only;
//   - on release the bar's left (top) edge lands on the pointer, with no grab offset kept, and the value is
//     (x - box.x0) / (box width - 4) * 100. Dragged past the window edge, it stops at 0 or 100.
// While the button is held this widget follows the pointer as the only feedback. The value then goes through
// LiveSkin::setSplitter, which uses the full [0,100]% range, as does winset (skin/layout.cpp clampFrac).
class SplitterHandle : public QWidget {
public:
    using Drop = std::function<void(const std::string& path, double pct)>;
    SplitterHandle(QWidget* parent, std::string path, Drop drop)
        : QWidget(parent), path_(std::move(path)), drop_(std::move(drop)) {
        setObjectName(QString::fromStdString("splitter:" + path_));
    }
    // sp is in client coordinates; top is the client area's offset in the parent (the menu bar).
    void place(const skin::Splitter& sp, int top) {
        sp_ = sp;
        top_ = top;
        setCursor(sp.vert ? Qt::SplitHCursor : Qt::SplitVCursor);
        // The 4 px bar is a mouse target; a finger needs more. On Android the widget is wider than the bar by kTouchPad
        // on each side along the split axis (an invisible grab area); everything else treats the bar as before.
        if (!dragging_)
            setGeometry(sp.rect.x0 - (sp.vert ? kTouchPad : 0), sp.rect.y0 + top - (sp.vert ? 0 : kTouchPad),
                        sp.rect.dx() + (sp.vert ? 2 * kTouchPad : 0), sp.rect.dy() + (sp.vert ? 0 : 2 * kTouchPad));
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
        dragging_ = true;
        raise();
        update();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!dragging_) return;
        int edge = edgeAt(e);
        if (sp_.vert)
            move(std::clamp(edge, sp_.box.x0, std::max(sp_.box.x0, sp_.box.x1 - sp_.rect.dx())) - kTouchPad, y());
        else
            move(x(), std::clamp(edge, sp_.box.y0, std::max(sp_.box.y0, sp_.box.y1 - sp_.rect.dy())) + top_ - kTouchPad);
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!dragging_ || e->button() != Qt::LeftButton) return QWidget::mouseReleaseEvent(e);
        dragging_ = false;
        update();
        int bar = sp_.vert ? sp_.rect.dx() : sp_.rect.dy();
        int avail = (sp_.vert ? sp_.box.dx() : sp_.box.dy()) - bar;
        if (avail <= 0) return;
        int from = sp_.vert ? sp_.box.x0 : sp_.box.y0;
        double pct = std::clamp(double(edgeAt(e) - from) / avail * 100, 0.0, 100.0);
        place(sp_, top_);              // back to rest; the relayout below moves it if the value was taken
        if (drop_) drop_(path_, pct);  // the relayout re-places this widget
    }
    void paintEvent(QPaintEvent*) override {
        if (!dragging_) return;  // at rest the window background shows through the 4 px gap
        const QRect bar = sp_.vert ? rect().adjusted(kTouchPad, 0, -kTouchPad, 0) : rect().adjusted(0, kTouchPad, 0, -kTouchPad);
        QPainter(this).fillRect(bar, palette().color(QPalette::Dark));
    }

private:
#ifdef Q_OS_ANDROID
    static constexpr int kTouchPad = 14;
#else
    static constexpr int kTouchPad = 0;
#endif
    // The pointer position on the split axis, in client coordinates.
    int edgeAt(QMouseEvent* e) const {
        QPoint p = mapToParent(e->position().toPoint());
        return sp_.vert ? p.x() : p.y() - top_;
    }
    std::string path_;
    Drop drop_;
    skin::Splitter sp_;
    int top_ = 0;
    bool dragging_ = false;
};

// A floating skin window. The close box hides it, as stock does; the owner is told so it can record is-visible=false.
class FloatWindow : public QWidget {
public:
    FloatWindow(QWidget* parent, Qt::WindowFlags f, std::function<void()> closed)
        : QWidget(parent, f), closed_(std::move(closed)) {}

protected:
    void closeEvent(QCloseEvent* e) override {
        e->ignore();
        hide();
        if (closed_) closed_();
    }

private:
    std::function<void()> closed_;
};
}  // namespace

// The status strip sits below the client area. Stock DreamSeeker shows it unless the skin sets statusbar = false; it is
// the system's status bar, 19 px at 96 dpi and 25 px at 144 dpi (516.1689, tests/data/winset-size-world): it follows
// the system font rather than scaling in proportion. This client's is 19 logical pixels at every scale, so it equals
// stock's at 96 dpi and is 28.5 device pixels to stock's 25 at 144 dpi. Without the strip the input bar would sit
// flush on the window's bottom edge.
constexpr int kStatusBarH = 19;

// The compact layout's status pane selector (logical px): the tab button, its hide button beside it, and the room a top
// row must keep for both next to the menu bar.
constexpr int kStatusSelectorW = 112;
constexpr int kStatusSelectorTopRowW = 120;
constexpr int kStatusHideButtonW = 44;  // also the minimum touch target height of a top row button
constexpr int kStatusRowGap = 5;         // between the menu bar and the selector
constexpr int kStatusHideGap = 4;        // between the selector and its hide button
constexpr int kStatusSelectorIconPad = 28;  // button chrome around the label with the tab's icon
constexpr int kStatusSelectorTextPad = 24;  // the same, without the icon
constexpr int kStatusSelectorMinW = 88;
constexpr int kSharedTopRowSpan = kStatusRowGap + kStatusSelectorTopRowW + kStatusHideGap + kStatusHideButtonW;

SkinWindow::SkinWindow(QWidget* parent) : QWidget(parent), live_(std::make_shared<skin::LiveSkin>()) {
    setObjectName("skinwindow");
    setAutoFillBackground(true);
    setWindowIcon(fugueIcon());  // until the world names an icon (setSkinIcon)
    clientMenu_ = new QMenu(this);
    clientMenu_->setObjectName("clientMenu");
    clientMenu_->setFont(skinMenuFont());
    addSystemMenuItems(
        clientMenu_, [this](const QString& c) { emit menuCommand(c); },
        [this](bool visible) { setMapMetricsVisible(visible); }, mapMetricsVisible_);
    if (compact::available()) {  // Android (or FUGUE_COMPACT): the compact mobile layout, on by default, off here
        clientMenu_->addSeparator();
        QAction* a = clientMenu_->addAction("Compact mobile layout");
        a->setObjectName("compactLayoutAction");
        a->setCheckable(true);
        a->setChecked(compact::setting() != compact::Setting::Off);
        connect(a, &QAction::toggled, this, [this](bool on) {
            compact::setSetting(on ? compact::Setting::Auto : compact::Setting::Off);
            refreshCompact();
            if (live_->loaded()) syncFromLive();
        });
    }
    host_ = new BrowseHost(this);
    host_->setLiveSkin(live_);
    host_->setDeclaredPredicate([this](const QString& n) { return declaresBrowser(n); });
    host_->setHiddenWindowPredicate([this](const QString& n) { return hiddenWindowBrowser(n); });
    host_->setChatBacklog([this] { return chat_; });
    connect(host_, &BrowseHost::byondLink, this, &SkinWindow::byondLink);
    connect(host_, &BrowseHost::compactCommand, this, [this](const QString& op) {
        if (op == QLatin1String("toggle-status")) toggleStatusPane();
        else if (op == QLatin1String("panel-collapsed")) compact::setPageStatCollapsed(true);  // the tgui panel page's own stat part
        else if (op == QLatin1String("panel-shown")) compact::setPageStatCollapsed(false);
        else if (op == QLatin1String("list-open")) compact::setPageListOpen(true);
        else if (op == QLatin1String("list-closed")) compact::setPageListOpen(false);
        else if (op.startsWith(QLatin1String("diag ")) && compactActive())  // classes only: what compact mode matched
            compactdiag::set(op.mid(5));                                  // Logs -> Copy shows it as its own section
    });
    connect(host_, &BrowseHost::compactStatusLabel, this,
            [this](BrowserPane* source, quint64 document, const QString& label) {
                if (!source || source->document() != document || nativeStatusOwnerKey_.empty()) return;
                const auto owner = widgets_.find(nativeStatusOwnerKey_);
                if (owner == widgets_.end() || owner->second != source) return;
                statusTabLabel_ = label;
                if (statusShow_ && nativeStatusToolbar_ && !statusApplied_) {
                    const int textWidth = std::max(0, statusShow_->width() - kStatusSelectorIconPad);
                    statusShow_->setText(statusShow_->fontMetrics().elidedText(statusTabLabel_, Qt::ElideRight, textWidth));
                }
            });
    connect(host_, &BrowseHost::worldLink, this, &SkinWindow::worldLink);
    connect(host_, &BrowseHost::commandRequested, this, &SkinWindow::commandEntered);
    connect(host_, &BrowseHost::onCloseCommand, this,
            [this](const QString&, const QString& cmd) { emit worldCommand(cmd); });
    // The live skin is mutated from the session thread, so this window syncs on the GUI thread, coalescing a burst
    // of changes into one sync.
    live_->setOnChange([this] {
        QMetaObject::invokeMethod(
            this,
            [this] {
                syncQueued_ = false;
                syncFromLive();
            },
            Qt::QueuedConnection);
    });
    // winget(null, "focus") follows the real keyboard focus, on a focus move and on a window activation. A fresh popup
    // has no focus widget yet, and stock answers "<popup>.browser" for it shortly after browse().
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (now) publishFocus(now);
    });
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this](QWindow* w) {
        if (!w) return;  // focus left the application: keep the last answer
        QWidget* fw = QApplication::focusWidget();
        publishFocus(fw && fw->window() == QApplication::activeWindow() ? fw : QApplication::activeWindow());
    });
}

// The system-menu corner button. QMenuBar::sizeHint uses a corner widget's sizeHint, and a plain QToolButton's hint
// is a few pixels taller than a menu item, which would grow the bar. This one reports the size it is given.
struct BarCornerButton : QToolButton {
    using QToolButton::QToolButton;
    QSize hint;
    QSize sizeHint() const override { return hint.isValid() ? hint : QToolButton::sizeHint(); }
};

void SkinWindow::publishFocus(QWidget* now) {
    if (!now) return;
    // Check popups first: a popup is a top-level child of this widget, so the parent walk would reach `this` through it.
    QString id = host_->focusIdFor(now);  // a popup's page, "<popup>.browser"
    if (!id.isEmpty()) {
        live_->setGuiFocus(id.toStdString());
        return;
    }
    for (QWidget* w = now; w; w = w->parentWidget()) {
        for (const auto& [key, cw] : widgets_)
            if (cw == w) {
                live_->setGuiFocus(key);
                return;
            }
        if (w == this) {
            live_->setGuiFocus("");
            return;
        }  // the main window itself
        if (w->isWindow()) return;  // another top-level, such as a dialog: not a skin control
    }
}
SkinWindow::~SkinWindow() {
    live_->setOnChange({});
    clearWidgets();  // the panes first: the host's profile must outlive every page
    delete host_;
}

void SkinWindow::clearWidgets() {
    if (mapMenu_) mapMenu_->close();
    if (host_)
        for (auto* bp : browsers_) {
            if (bp->property("runtimeIdentity").toULongLong()) host_->close(bp->name);
            host_->releaseControl(bp);
        }
    const auto retired = std::exchange(widgets_, {});
    for (auto& [k, w] : retired) {
        w->hide();
        delete w;
    }
    for (auto& [k, h] : handles_) delete h;
    handles_.clear();
    unfoldButtons();
    statusApplied_ = statusKnown_ = statusPending_ = false;  // a new skin lays its split out afresh
    if (statusShow_) statusShow_->hide();
    widgets_.clear();
    types_.clear();
    outputs_.clear();
    inputs_.clear();
    infos_.clear();
    browsers_.clear();
    map_ = nullptr;
    for (auto& [k, f] : floats_) delete f;
    floats_.clear();
    floatPos_.clear();
}

int SkinWindow::menuBarHeight() const { return bar_ && !bar_->isHidden() ? bar_->height() : 0; }
void SkinWindow::setHoverName(const QString& name) {
    hoverName_ = name;
    if (status_) status_->setText(name);
}
int SkinWindow::statusBarHeight() const { return status_ && !status_->isHidden() ? kStatusBarH : 0; }

void SkinWindow::setBottomInset(int px) {
    px = std::max(0, px);
    if (px == bottomInset()) return;
    bottomInset_ = px;
    if (status_ && !status_->isHidden())  // the status strip rides above the keyboard, with the client it belongs to
        status_->setGeometry(0, std::max(0, height() - px - kStatusBarH), width(), kStatusBarH);
    if (!live_ || !live_->loaded()) return;
    live_->setClient(width(), clientHeight());
    syncFromLive();
#ifdef Q_OS_ANDROID
    if (host_) host_->layoutPopups();
#endif
}

skin::Rect SkinWindow::clientRect() const { return {0, 0, width(), clientHeight()}; }

namespace {
// The main window's `statusbar` setting comes from the skin file, whose default is true. Nothing at runtime reads a winset of it.
bool wantsStatusBar(const skin::SkinSnapshot& s) {
    if (s.file)
        if (const skin::Block* mw = skin::findMainWindow(*s.file))
            if (const skin::Elem* m = mw->main()) return m->boolv("statusbar", true);
    return true;
}

bool controlOnSplitSide(const skin::Splitter& split, bool first, const skin::Rect& rect) {
    if (rect.empty()) return false;
    const int cx = (rect.x0 + rect.x1) / 2, cy = (rect.y0 + rect.y1) / 2;
    if (split.vert)
        return (first ? cx >= split.box.x0 && cx < split.rect.x0 : cx >= split.rect.x1 && cx < split.box.x1) &&
               cy >= split.box.y0 && cy < split.box.y1;
    return (first ? cy >= split.box.y0 && cy < split.rect.y0 : cy >= split.rect.y1 && cy < split.box.y1) &&
           cx >= split.box.x0 && cx < split.box.x1;
}
}  // namespace

void SkinWindow::syncStatusBar(const skin::SkinSnapshot& s) {
    if (!wantsStatusBar(s)) {
        if (status_) status_->hide();
        live_->setStatusStrip(0);
        return;
    }
    if (!status_) {
        status_ = new QLabel(this);
        status_->setObjectName("statusbar");
        status_->setFrameShape(QFrame::Panel);
        status_->setFrameShadow(QFrame::Sunken);
        status_->setAutoFillBackground(true);
        status_->setBackgroundRole(QPalette::Button);  // OS chrome, not the skin's background colour
        status_->setTextFormat(Qt::PlainText);         // an atom's name is data, not markup
        status_->setFont(skinMenuFont());
        status_->setText(hoverName_);
    }
    status_->setGeometry(0, std::max(0, height() - bottomInset() - kStatusBarH), width(), kStatusBarH);  // above the keyboard
    status_->show();
    live_->setStatusStrip(kStatusBarH);  // a zero `size` fills over it (liveskin.cpp applyGeometryLocked)
}

QSize SkinWindow::designSize() const {
    int bar = 0;
    if (!snap_.menu.empty()) {
        if (bar_)
            bar = bar_->sizeHint().height();
        else
            bar = 22;
    }
    int status = wantsStatusBar(snap_) ? kStatusBarH : 0;
    const QSize client = requestedClient_.isValid() ? requestedClient_ : design_;
    return QSize(client.width(), client.height() + bar + status);
}

QString SkinWindow::loadSkin(const std::string& dmf) {
    std::string err = live_->load(dmf);
    mapAutoFit_.skinLoadResult(err.empty());
    if (!err.empty()) return QString::fromStdString(err);
    mapAutoFitPath_.clear();
    ++mapAutoFitEpoch_;
    ++mapAutoFitToken_;
    mapAutoFitQueued_ = false;
    mapAutoFitCacheValid_ = false;
    // Size the client from the window (or the design size before the first resize), then build from one snapshot.
    skin::SkinSnapshot s = live_->snapshot();
    int w = width() > 1 ? width() : 0, h = height() > 1 ? height() : 0;
    if (!w || !h) {
        w = 640;
        h = 480;
        if (s.file)
            if (const skin::Block* mw = skin::findMainWindow(*s.file))
                if (const skin::Elem* m = mw->main()) {
                    int64_t dw, dh;
                    if (m->size("size", dw, dh) && dw > 0 && dh > 0) {
                        w = int(dw);
                        h = int(dh);
                    }
                }
    }
    live_->setClient(w, std::max(0, h - chromeHeight()));
    syncFromLive();
    return {};
}

void SkinWindow::showMapMenu(const MapMenu& menu) {
    if (mapMenu_) mapMenu_->close();
    if (menu.items.isEmpty()) return;
    auto* popup = new QMenu(this);
    popup->setObjectName("mapContextMenu");
    mapMenu_ = popup;
    // The system's menu font, for the atoms' entries and the verbs alike: stock's verbs are plain Windows menu items,
    // and it draws the atoms' names in the same font (stock 516.1689, tests/data/menu-world). Not the menu bar's.
    auto* ignoreMiddle = new MenuIgnoresMiddle(popup);
    popup->installEventFilter(ignoreMiddle);
    connect(popup, &QMenu::aboutToHide, popup, &QObject::deleteLater);
    connect(popup, &QMenu::aboutToHide, this, [this] {
        for (const auto& [key, widget] : widgets_)
            if (auto* map = dynamic_cast<MapWidget*>(widget)) map->popupClosing();
    });
    // Queued: the popup is still the active one while it hides.
    connect(
        popup, &QMenu::aboutToHide, this,
        [this] {
            for (const auto& [key, widget] : widgets_)
                if (auto* map = dynamic_cast<MapWidget*>(widget)) map->popupClosed();
        },
        Qt::QueuedConnection);
    QMenu* group = nullptr;
    int groupId = -1;
    for (qsizetype i = 0; i < menu.items.size(); ++i) {
        const auto& item = menu.items[i];
        if (!group || groupId != item.group) {
            groupId = item.group;
            group =
                popup->addMenu(mapMenuEntryIcon(item.icon, devicePixelRatioF()), QString(item.atom).replace("&", "&&"));
            group->installEventFilter(ignoreMiddle);
        }
        auto* action = group->addAction(QString(item.label).replace("&", "&&"));
        connect(action, &QAction::triggered, this,
                [this, token = menu.token, index = int(i)] { emit mapMenuPicked(token, index); });
    }
    popup->popup(menu.global);
}
void SkinWindow::mapFrameAvailable() {
    hasMapFrame_ = true;
    markMapShown();
    mapMailbox_->acknowledge();
    for (const auto& route : mapRoutes_->snapshot()) route.mailbox->acknowledge();
    for (const auto& [key, widget] : widgets_)
        if (auto* map = dynamic_cast<MapWidget*>(widget)) map->requestMapFrame();
}
void SkinWindow::toggleClientMenu() {
    if (clientMenu_->isVisible())
        clientMenu_->close();
    else
        clientMenu_->popup(mapToGlobal(QPoint(0, menuBarHeight())));
}

void SkinWindow::setMapMetricsVisible(bool visible) {
    mapMetricsVisible_ = visible;
    // The overlay measures the default map's frames; secondary maps (camera consoles) never show it.
    for (const auto& [key, widget] : widgets_)
        if (auto* map = dynamic_cast<MapWidget*>(widget))
            map->setMetricsVisible(visible && key == live_->defaultMapId());
    if (auto* action = findChild<QAction*>("mapPerformanceAction")) action->setChecked(visible);
}

void SkinWindow::setMapViewSize(int columns, int rows) {
    mapViewSize_ = QSize(columns, rows);
    for (const auto& [key, widget] : widgets_)
        if (auto* map = dynamic_cast<MapWidget*>(widget); map && key == live_->defaultMapId())
            map->setViewSize(mapViewSize_);
    publishMapSizes();
}
void SkinWindow::publishMapSizes() {
    for (const auto& [key, widget] : widgets_)
        if (auto* map = dynamic_cast<MapWidget*>(widget)) {
            const auto size = map->presentedViewSize();
            live_->setMapViewSize(key, size.width(), size.height());
        }
}

QWidget* SkinWindow::makeWidget(const skin::Control& c) {
    QWidget* w = nullptr;
    if (c.type == "MAP") {
        // Reparent only after QRhiWidget has initialized its RHI configuration.
        // A MAP loaded into an already-visible raster window otherwise misses
        // Qt's switch to RHI composition ("QRhiWidget: No QRhi").
        auto* grid = new MapWidget;
        grid->setParent(this);
        const bool defaultMap = c.window + "." + c.name == live_->defaultMapId();
        auto mailbox = defaultMap ? mapMailbox_ : mapRoutes_->subscribe(QString::fromStdString(c.name));
        if (mailbox) grid->setMetrics(mailbox->metrics());
        grid->setMailbox(std::move(mailbox));
        grid->setInputHandler(QString::fromStdString(c.window + "." + c.name),
                              c.window + "." + c.name == live_->defaultMapId(),
                              [this](const MapPointer& p) { emit mapPointer(p); });
        grid->setMetricsVisible(mapMetricsVisible_ && defaultMap);
        grid->setViewSize(defaultMap ? mapViewSize_ : QSize(1, 1));
        grid->presentationChanged = [this] {
            publishMapSizes();
            scheduleMapAutoFit();
        };
        grid->notice = [this](const QString& text, bool error) {
            appendChat({QStringLiteral("<span style=\"color:%1\">%2</span>")
                            .arg(error ? "#ff6060" : "#c8c8c8", text.toHtmlEscaped())});
        };
        w = grid;
        w->setProperty("fugueZone", "map");
        w->setFocusPolicy(Qt::StrongFocus);
        if (!map_ && c.window + "." + c.name == live_->defaultMapId()) map_ = w;
    } else if (c.type == "INFO") {
        auto* sp = new StatPanelWidget(this);
        sp->setControlId(QString::fromStdString(c.window + "." + c.name));
        infos_.append(sp);
        sp->setView(statView_);
        connect(sp, &StatPanelWidget::tabRequested, this, &SkinWindow::statTabRequested);
        connect(sp, &StatPanelWidget::statusToggleRequested, this, &SkinWindow::toggleStatusPane);
        connect(sp, &StatPanelWidget::rowClicked, this, &SkinWindow::statRowClicked);
        connect(sp, &StatPanelWidget::verbClicked, this, &SkinWindow::statVerbClicked);
        connect(sp, &StatPanelWidget::rowHovered, this, &SkinWindow::statRowHovered);
        connect(sp, &StatPanelWidget::hoverLeft, this, &SkinWindow::statHoverLeft);
        sp->setCompact(compact_);
        w = sp;
    } else if (c.type == "OUTPUT") {
        auto* tb = new QTextBrowser(this);
        tb->setDocument(new OutputDocument(tb));
        tb->setOpenLinks(false);
        tb->setProperty("fugueZone", "output");
        outputs_.append(tb);
        tb->document()->setDefaultStyleSheet(outputCss_);
        tb->setHtml(chatLog());
        tb->verticalScrollBar()->setValue(tb->verticalScrollBar()->maximum());
        w = tb;
    } else if (c.type == "INPUT") {
        auto* le = wirePaste(new QLineEdit(this));
        inputs_.append(le);
        // The INPUT's `command` (kept in "fugueInputCommand" by applyProps). A `!text` command is a sticky default
        // that the bar returns to after every send. A bare `text` is put in front of what the player typed. With a
        // `!say "` default in force, Enter on `say "hello` sends say("hello") and the bar goes back to `say "`.
        connect(le, &QLineEdit::returnPressed, this, [this, le] {
            QString cmd = le->property("fugueInputCommand").toString();
            QString line = le->text();
            if (!cmd.isEmpty() && !cmd.startsWith('!') && !line.isEmpty()) line = cmd + line;
            emit commandEntered(line);
            le->setText(cmd.startsWith('!') ? cmd.mid(1) : QString());
        });
        le->installEventFilter(new SpaceCompleterFilter(le, &spaceCompleter_));
        connect(le, &QLineEdit::textChanged, this, [this, path = c.window + "." + c.name](const QString& t) {
            live_->setInputText(path, t.toStdString());
        });
        w = le;
    } else if (c.type == "BROWSER") {
        BrowserPane* bp = host_->takeHidden(QString::fromStdString(c.window), QString::fromStdString(c.name));
        if (!bp) {
            bp = new BrowserPane(this, host_->profile());
            // A browse() or output() naming the window reaches a .dmf control, never one a winset made in it.
            host_->adoptControl(QString::fromStdString(c.window), QString::fromStdString(c.name), bp,
                                !c.runtimeIdentity);  // shows a page sent before the control existed
        }
        browsers_.insert(QString::fromStdString(c.name), bp);
        w = bp;
    } else if (c.type == "BUTTON") {
        auto* b = new SkinButton(QString::fromStdString(c.name), this);
        QString cmd = QString::fromStdString(c.elem ? c.elem->str("command", "") : "");
        // A `button-type = pushbox` or `checkbox` button sets its own is-checked before its command runs (a grouped one
        // is a radio member and only ever goes true). The command must see the new state, since vg's commands test it.
        std::string bt = c.elem ? skin::lowerAscii(c.elem->str("button-type", "")) : "";
        bool pushbox = bt == "pushbox" || bt == "checkbox";
        std::string path = c.window + "." + c.name, group = c.elem ? c.elem->str("group", "") : "";
        if (!cmd.isEmpty() || pushbox)
            connect(b, &QPushButton::clicked, this, [this, cmd, pushbox, path, group] {
                if (pushbox) {
                    std::string cur;
                    bool now =
                        group.empty() ? !(live_->winget(path, "is-checked", cur) && skin::winsetBool(cur)) : true;
                    live_->winset("", path + ".is-checked=" + (now ? "true" : "false"));
                    syncFromLive();
                }
                if (!cmd.isEmpty()) emit buttonCommand(cmd);
            });
        w = b;
    } else if (c.type == "LABEL") {
        w = new SkinLabel(this);
    } else {
        auto* f = new QFrame(this);  // placeholder for a control type this client does not model
        f->setFrameShape(QFrame::StyledPanel);
        w = f;
    }
    return w;
}

void SkinWindow::rebuild(const skin::SkinSnapshot& s) {
    clearWidgets();
    mapPaneShown_ = infoPaneShown_ = false;  // a new skin shows its panes afresh (setPaneShown)
    builtFileId_ = s.fileId;
    requestedClient_ = QSize();
    lastGen_ = ~0ull;
    design_ = QSize(640, 480);
    if (s.file)
        if (const skin::Block* mw = skin::findMainWindow(*s.file))
            if (const skin::Elem* m = mw->main()) {
                int64_t w, h;
                if (m->size("size", w, h) && w > 0 && h > 0) design_ = QSize(int(w), int(h));
                skinTitle_ = QString::fromStdString(m->str("title", ""));
                uint8_t c[4];
                if (m->color("background-color", c)) {
                    QPalette pal = palette();
                    pal.setColor(QPalette::Window, QColor(c[0], c[1], c[2]));
                    setPalette(pal);
                }
            }
    updateTitle();
    menuSigValid_ = false;  // an empty menu is a valid signature, not an invalid cache
}

// Per-control live properties: the overlay on top of the skin file.
void SkinWindow::applyProps(const skin::Control& c, QWidget* w, const skin::SkinSnapshot& s) {
    auto prop = [&](const char* key, std::string& out) {
        if (s.props.controlProp(c.window, c.name, key, out)) return true;
        if (c.elem)
            if (const std::string* v = c.elem->get(key)) {
                out = *v;
                return true;
            }
        return false;
    };
    std::string v;
    if (auto* map = dynamic_cast<MapWidget*>(w)) {
        MapPresentationSettings settings;
        std::string zoom, icon;
        const bool zoomOverride = s.props.controlProp(c.window, c.name, "zoom", zoom);
        const bool iconOverride = s.props.controlProp(c.window, c.name, "icon-size", icon);
        // A runtime writer of either size property supersedes BOTH skin defaults.
        if (!zoomOverride && !iconOverride) {
            prop("zoom", zoom);
            // The skin file's icon-size counts for a map in the main window only: in a pane stock fits the map to it
            // whatever the file says, until a winset sets icon-size (stock 516.1689, scratch skins: pane16,
            // pane32, main640-16, and a winset of icon-size or zoom on the pane's map).
            if (c.window == s.mainWindow) prop("icon-size", icon);
        }
        auto positive = [](const std::string& text) {
            const double value = QString::fromStdString(text).toDouble();
            return std::isfinite(value) && value > 0 ? value : 0.0;
        };
        settings.zoom = positive(zoom);
        settings.iconSize = positive(icon);
        if (prop("zoom-mode", v)) {
            const auto mode = skin::lowerAscii(v);
            if (mode == "distort")
                settings.mode = MapPresentationSettings::Distort;
            else if (mode == "blur")
                settings.mode = MapPresentationSettings::Blur;
        }
        if (prop("letterbox", v)) settings.letterbox = skin::winsetBool(v);
        map->setPresentationSettings(settings);
    }
    if (auto* browser = qobject_cast<BrowserPane*>(w)) {
        // CSS transparency exposes the page's backing color, not the MAP, unless
        // the WebEngine surface itself has alpha. Keep ordinary browsers opaque.
        QColor background(Qt::white);
        if (prop("inner-background-color", v)) {
            if (skin::lowerAscii(skin::trimSpace(v)) == "transparent") {
                background = Qt::transparent;
            } else {
                skin::Elem color;
                color.rows.push_back({"inner-background-color", v, 0});
                color.idx["inner-background-color"] = 0;
                uint8_t rgba[4];
                // Chromium accepts only opaque or fully transparent backing
                // colors. Partial-alpha backing colors remain unsupported.
                if (color.color("inner-background-color", rgba) && rgba[3] == 255)
                    background = QColor(rgba[0], rgba[1], rgba[2]);
            }
        }
        if (browser->page()->backgroundColor() != background) browser->page()->setBackgroundColor(background);
    }
    if (c.type == "BROWSER") {
        // Disabled embedded browsers still run scripts and paint. They do not
        // participate in hit testing or take focus from the MAP beneath them.
        w->setAttribute(Qt::WA_TransparentForMouseEvents, c.disabled);
        w->setFocusPolicy(c.disabled ? Qt::NoFocus : Qt::StrongFocus);
#if FUGUE_HTML_WEBVIEW
        if (auto* browser = qobject_cast<BrowserPane*>(w)) browser->setInputEnabled(!c.disabled);
#endif
    }
    w->setEnabled(!c.disabled || c.type == "BROWSER");
    if (auto* b = qobject_cast<QPushButton*>(w)) {
        if (prop("text", v)) b->setText(QString::fromStdString(v));
        std::string chk, bt = c.elem ? skin::lowerAscii(c.elem->str("button-type", "")) : "";
        bool pushbox = bt == "pushbox" || bt == "checkbox";
        if (s.props.controlProp(c.window, c.name, "is-checked", chk) || (c.elem && c.elem->get("is-checked")) ||
            pushbox) {
            if (!(s.props.controlProp(c.window, c.name, "is-checked", chk))) chk = c.elem->str("is-checked", "false");
            b->setCheckable(true);
            b->setChecked(skin::winsetBool(chk));
        }
    } else if (auto* le = qobject_cast<QLineEdit*>(w); le && c.type == "INPUT") {
        // `command` goes to the bar. A new `!` default replaces the text only while the bar still shows the old default
        // unedited. Otherwise the player's text is left alone.
        std::string cmd, text;
        if (s.props.controlProp(c.window, c.name, "text", text) && le->text().toStdString() != text)
            le->setText(QString::fromStdString(text));
        prop("command", cmd);
        QString now = QString::fromStdString(cmd), was = le->property("fugueInputCommand").toString();
        if (now != was || !le->property("fugueInputCommand").isValid()) {
            auto shown = [](const QString& c) { return c.startsWith('!') ? c.mid(1) : QString(); };
            if (le->text() == shown(was)) {
                le->setText(shown(now));
                le->setCursorPosition(le->text().size());
            }
            le->setProperty("fugueInputCommand", now);
        }
    } else if (auto* l = qobject_cast<QLabel*>(w)) {
        if (prop("text", v)) l->setText(QString::fromStdString(v));
    }
    // A live winset wins over the file's colour; "none" in either is the default look.
    auto col = [&](const char* key) {
        std::string x;
        return prop(key, x) ? skinColor(x) : QColor();
    };
    QString css, rules;
    QColor bg = col("background-color");
    std::string bgv;
    // An INPUT, OUTPUT or INFO set to "none" takes the control face colour; with no colour at all it is white.
    if (!bg.isValid() && (c.type == "INPUT" || c.type == "OUTPUT" || c.type == "INFO") &&
        prop("background-color", bgv) && skin::lowerAscii(skin::trimSpace(bgv)) == "none")
        bg = QColor(0xf4, 0xf4, 0xf4);
    if (bg.isValid()) css += QString("background-color:%1;").arg(bg.name());
    if (QColor fg = col("text-color"); fg.isValid()) css += QString("color:%1;").arg(fg.name());
    if (auto* sp = qobject_cast<StatPanelWidget*>(w)) {
        QColor tb = col("tab-background-color"), tt = col("tab-text-color"), pc = col("prefix-color"),
               sc = col("suffix-color");
        sp->setTextColors(pc, sc);
        sp->tabBar()->setDrawBase(
            !(tb.isValid() || tt.isValid()));  // the base line is the style's, not the tab text colour
        if (tb.isValid() || tt.isValid()) {
            QString tab = "padding:2px 6px;";
            if (tb.isValid()) tab += QString("background-color:%1;").arg(tb.name());
            if (tt.isValid()) tab += QString("color:%1;border:1px solid %1;").arg(tt.name());
            rules += "QTabBar::tab{" + tab + "}";
            if (tb.isValid()) rules += QString("QTabBar{background-color:%1;}").arg(tb.name());
            if (QColor edge = pc.isValid() ? pc : tt; edge.isValid())
                rules += QString("QTableWidget{border:1px solid %1;}").arg(edge.name());
        }
    }
    if (!rules.isEmpty())
        css = (css.isEmpty() ? QString() : "*{" + css + "}") +
              rules;  // declarations ahead of rules are not parsed as the widget's own
    if (css != w->property("fugueCss").toString()) {
        w->setProperty("fugueCss", css);
        w->setStyleSheet(css);
        w->setProperty("fugueFont",
                       QVariant());  // a style sheet change drops the font set before it: set it again below
    }
    if (c.type == "BUTTON" || c.type == "LABEL" || c.type == "INPUT" || c.type == "INFO") {
        std::string fam, size, style;
        prop("font-family", fam);
        prop("font-size", size);
        prop("font-style", style);
        QString key = QString::fromStdString(fam + '\n' + size + '\n' + style);
        if (!w->property("fugueFont").isValid() || key != w->property("fugueFont").toString()) {
            w->setProperty("fugueFont", key);
            const SkinFont sf = skinControlFont(fam, size, style);
            if (auto* b = dynamic_cast<SkinButton*>(w))
                b->setSkinFont(sf);
            else if (auto* l = dynamic_cast<SkinLabel*>(w))
                l->setSkinFont(sf);
            else if (auto* sp = qobject_cast<StatPanelWidget*>(w))
                sp->setPanelFont(sf.font);
            else
                w->setFont(sf.font);
        }
    }
    if (auto* l = dynamic_cast<SkinLabel*>(w)) {
        std::string al;
        prop("align", al);
        l->setAlignment(skinLabelAlign(al));
    }
}

void SkinWindow::paintEvent(QPaintEvent* e) {
    QWidget::paintEvent(e);
    QPainter p(this);
    for (const auto& [r, c] : fills_) p.fillRect(r, c);
}

void SkinWindow::apply(const skin::SkinSnapshot& s) {
    std::string mainKey;
    // Create what is now visible and placed; show or hide and place everything.
    std::set<std::string> placed;
    fills_.clear();
    std::set<std::string> filled;
    auto addFill = [&](const skin::Rect& r, const std::string& color) {
        if (QColor col = skinColor(color); col.isValid())
            fills_.emplace_back(QRect(r.x0, r.y0 + menuBarHeight(), r.dx(), r.dy()), col);
    };
    // Removal is not hiding: retire the document and its bridge before deleting
    // the widget. A recreated name has a new identity, even within one GUI tick.
    for (auto it = widgets_.begin(); it != widgets_.end();) {
        const auto identity = it->second->property("runtimeIdentity").toULongLong();
        const auto* c = s.tree.byName(it->first);
        if (identity && (!c || c->runtimeIdentity != identity)) {
            auto* bp = qobject_cast<BrowserPane*>(it->second);
            if (bp) {
                host_->close(bp->name);
                host_->releaseControl(bp);
                browsers_.remove(QString::fromStdString(it->first.substr(it->first.find('.') + 1)));
            }
            auto* retired = it->second;
            types_.erase(it->first);
            it = widgets_.erase(it);
            delete retired;
        } else
            ++it;
    }
    foldButtons(s);
    for (const skin::Control& c : s.tree.controls) {
        std::string bg;
        if (c.top.empty() && c.visible && !c.offPane && filled.insert(c.window).second &&
            s.props.get(c.window, "background-color", bg))
            addFill(c.box, bg);  // the window's own background, over the box it was laid out in
        if (c.type == "CHILD" || c.type == "MAIN") {
            if (c.visible && !c.offPane && s.props.controlProp(c.window, c.name, "background-color", bg))
                addFill(c.rect, bg);
            continue;
        }
        std::string key = c.window + "." + c.name;
        const skin::Floating* fl = c.top.empty() ? nullptr : s.tree.floating(c.top);
        bool show = c.visible && !c.offPane && (!fl || fl->visible) && !folded_.count(key);  // a folded button lives in the menu
        QWidget* popupParent = nullptr;
        if (c.runtimeIdentity && c.type == "MAP" && !s.file->window(c.window)) {
            popupParent = host_->paneFor(QString::fromStdString(c.window));
            if (!popupParent) show = false;
        }
        auto it = widgets_.find(key);
        if (it == widgets_.end()) {
            if (!show && !(c.runtimeIdentity && c.type == "BROWSER")) continue;
            QWidget* w = makeWidget(c);
            if (!w) continue;
            if (auto* browser = qobject_cast<BrowserPane*>(w))
                connect(browser, &BrowserPane::becameReady, this, [this] { placeStatusShowButton(); });
#if FUGUE_HTML_WEBENGINE
            if (auto* browser = qobject_cast<BrowserPane*>(w))
                connect(browser, &QWebEngineView::loadFinished, this, [this](bool) { placeStatusShowButton(); });
#endif
            w->setProperty("runtimeIdentity", QVariant::fromValue<qulonglong>(c.runtimeIdentity));
            w->setObjectName(QString::fromStdString(key));
            w->setProperty("fugueControl", QString::fromStdString(key));
            widgets_[key] = w;
            types_[key] = c.type;
            if (c.type == "MAP" && c.runtimeIdentity) {
                // A popup can destroy its child MAP before a skin notification.
                // Remove only this widget, not a newer control with the same name.
                connect(w, &QObject::destroyed, this, [this, key, w] {
                    const auto found = widgets_.find(key);
                    if (found != widgets_.end() && found->second == w) {
                        widgets_.erase(found);
                        types_.erase(key);
                    }
                });
            }
            it = widgets_.find(key);
        }
        QWidget* w = it->second;
        placed.insert(key);
        applyProps(c, w, s);
        QWidget* parent = popupParent ? popupParent : this;
        if (!c.top.empty()) parent = floatWindow(c.top, s);
        if (w->parentWidget() != parent) w->setParent(parent);
        int top = parent == this ? menuBarHeight() : 0;
        const auto& geometry = c.type == "BUTTON" ? c.full : c.rect;
        QRect next(geometry.x0, geometry.y0 + top, geometry.dx(), geometry.dy());
        // A top-row Menu and Status button share the compact toolbar. Keep the chat
        // immediately below that toolbar instead of adding another restore-only row.
        if (compact_ && statusApplied_ && c.top.empty() && !statusSplit_.vert &&
            skin::nameHas(c.name, {"chat", "output"}) && c.type == "BROWSER") {
            QWidget* topMenu = nullptr;
            for (const auto& [key, row] : folds_) {
                Q_UNUSED(key);
                if (row.button && row.button->y() <= menuBarHeight() + 4) {
                    topMenu = row.button;
                    break;
                }
            }
            const bool sharedTopRow = topMenu && (!statusInfoKey_.empty() || !statusBrowserKey_.empty()) &&
                statusSplit_.box.x1 >= topMenu->geometry().right() + 1 + kSharedTopRowSpan;
            if (sharedTopRow) {
                const int rowHeight = nativeToolbarRowHeight_ > 0 ? nativeToolbarRowHeight_ : topMenu->height();
                const int rowBottom = topMenu->geometry().y() + rowHeight;
                const int shift = rowBottom - next.y();
                next.setY(rowBottom);
                next.setHeight(std::max(0, next.height() - shift));
            } else {
                const skin::Rect chat = skin::reserveStatusRestoreRow(
                    {next.x(), next.y(), next.x() + next.width(), next.y() + next.height()});
                next.setY(chat.y0);
                next.setHeight(chat.dy());
            }
        }
        w->setGeometry(next);
        if (c.type == "BUTTON") {
            // Widgets are flattened under SkinWindow rather than native pane parents.
            // Preserve the button's full size, but clip paint and hit testing to its pane.
            const QRect pane(c.rect.x0, c.rect.y0 + top, c.rect.dx(), c.rect.dy());
            if (pane.contains(next))
                w->clearMask();
            else if (show)
                w->setMask(QRegion(pane.intersected(next).translated(-next.topLeft())));
        }
        w->setVisible(show);
        if (c.runtimeIdentity && (c.type == "BROWSER" || c.type == "MAP") && show) w->raise();
    }
    syncFloats(s);
    update();
    publishMapSizes();
    // A control that left the layout is hidden, not destroyed, so its content survives.
    for (auto& [key, w] : widgets_)
        if (!placed.count(key)) w->hide();

    // The CHILD dividers the layout placed (none for show-splitter=false or a cleared side).
    std::set<std::string> dividers;
    for (const skin::Splitter& sp : s.tree.splitters) {
        if (sp.rect.empty() || !sp.top.empty()) continue;
        QWidget*& h = handles_[sp.path];
        if (!h)
            h = new SplitterHandle(this, sp.path, [this](const std::string& path, double pct) {
                if (mapAutoFit_.enabled(compact_) && path == mapAutoFitPath_) mapAutoFit_.userDragged();
                live_->setSplitter(path, pct);
                syncFromLive();
            });
        static_cast<SplitterHandle*>(h)->place(sp, menuBarHeight());
        h->show();
        h->raise();
        dividers.insert(sp.path);
    }
    for (auto& [path, h] : handles_)
        if (!dividers.count(path)) h->hide();
    // Compact skin: which divider separates the status pane from the chat (the toggle button and the menu entry act on it).
    // A collapsed pane has no rect, so the split found while it was shown stays known until the skin is replaced.
    bool statusSeen = false;
    if (compact_) {
        std::vector<skin::PaneControl> panes;
        for (const skin::Control& c : s.tree.controls) panes.push_back({c.rect, c.type, c.name, c.top});
        const skin::StatusSplit found = skin::statusSplitter(s.tree.splitters, panes);
        if (found.found) {
            statusSeen = statusKnown_ = true;
            statusPath_ = found.path;
            statusFirst_ = found.firstIsStatus;
            statusBrowserKey_.clear();
            statusInfoKey_.clear();
            nativeToolbarRowHeight_ = 0;
            for (const skin::Splitter& sp : s.tree.splitters)
                if (sp.path == found.path) statusSplit_ = sp;
            const size_t splitDot = found.path.rfind('.');
            const std::string toolbarWindow =
                splitDot == std::string::npos ? std::string() : found.path.substr(0, splitDot);
            for (const skin::Control& c : s.tree.controls)
                if (c.top.empty() && controlOnSplitSide(statusSplit_, statusFirst_, c.rect)) {
                    if (c.type == "INFO")
                        statusInfoKey_ = c.window + "." + c.name;
                    else if (c.type == "BROWSER" && skin::nameHas(c.name, {"stat", "info"}))
                        statusBrowserKey_ = c.window + "." + c.name;
                }
            for (const skin::Control& c : s.tree.controls)
                if (c.type == "BUTTON" && c.window == toolbarWindow && c.top.empty() && c.visible && !c.offPane &&
                    !c.full.empty() && c.full.y0 <= 4)
                    nativeToolbarRowHeight_ = std::max(nativeToolbarRowHeight_, c.full.dy());
        } else if (statusKnown_ && !statusPath_.empty()) {
            // The pane is collapsed, so the control search finds nothing; the divider itself still has a box in the CURRENT
            // layout (rotation, resize), and the restore button is placed from that, never from the box last seen.
            for (const skin::Splitter& sp : s.tree.splitters)
                if (sp.path == statusPath_ && !sp.box.empty()) statusSplit_ = sp;
        }
    } else {
        statusKnown_ = false;
        statusBrowserKey_.clear();
        statusInfoKey_.clear();
        nativeToolbarRowHeight_ = 0;
    }
    // Remembered across sessions: a status pane left collapsed comes back collapsed; leaving compact mode restores it.
    // The pane showing again while the split is collapsed means the player dragged the divider out: that is a restore.
    if (statusSeen && statusApplied_ && !statusPending_) {
        statusApplied_ = false;
        compact::setStatusCollapsed(false);
    }
    if (statusKnown_ && compact::statusCollapsed() && !statusApplied_) {
        statusApplied_ = statusPending_ = true;
        const std::string path = statusPath_;
        const double pct = skin::collapsedPct({path, statusFirst_, statusSplit_.vert, true});
        QMetaObject::invokeMethod(
            this,
            [this, path, pct] {
                live_->setSplitter(path, pct);
                syncFromLive();
                statusPending_ = false;
            },
            Qt::QueuedConnection);
    } else if (!compact_ && statusApplied_ && !statusPath_.empty()) {
        statusApplied_ = false;
        const std::string path = statusPath_;
        const double pct = compact::statusRestorePct();
        QMetaObject::invokeMethod(
            this,
            [this, path, pct] {
                live_->setSplitter(path, pct);
                syncFromLive();
            },
            Qt::QueuedConnection);
    }
    placeStatusShowButton();
    if (nativeStatusToolbar_ && statusShow_) {
        const int rowBottom = statusShow_->geometry().bottom() + 1;
        // Align the actual native top-row buttons (such as Text and Info in the
        // vg skin) with the compact Menu and Status controls.
        const size_t splitDot = statusPath_.rfind('.');
        const std::string toolbarWindow =
            splitDot == std::string::npos ? std::string() : statusPath_.substr(0, splitDot);
        int toolbarY = menuBarHeight();
        for (const auto& [key, row] : folds_) {
            Q_UNUSED(key);
            if (row.button && row.button->y() <= menuBarHeight() + 4) {
                toolbarY = row.button->y();
                break;
            }
        }
        const int toolbarHeight = nativeToolbarRowHeight_ > 0 ? nativeToolbarRowHeight_
                                                               : skin::kStatusRestoreRow;
        for (const skin::Control& c : s.tree.controls) {
            if (c.type != "BUTTON" || c.window != toolbarWindow || c.top.size() || !c.visible || c.offPane ||
                c.rect.empty() || c.rect.y0 > 4 || folded_.count(c.window + "." + c.name))
                continue;
            const auto it = widgets_.find(c.window + "." + c.name);
            if (it == widgets_.end()) continue;
            QRect button = it->second->geometry();
            button.setY(toolbarY);
            button.setHeight(toolbarHeight);
            it->second->setGeometry(button);
            it->second->clearMask();
        }
        for (const skin::Control& c : s.tree.controls) {
            const std::string controlKey = c.window + "." + c.name;
            if ((controlKey != statusBrowserKey_ && controlKey != statusInfoKey_) ||
                (c.type != "BROWSER" && c.type != "INFO") || c.rect.empty())
                continue;
            const auto it = widgets_.find(controlKey);
            if (it == widgets_.end()) continue;
            QRect panel = it->second->geometry();
            if (panel.y() < rowBottom) {
                const int shift = rowBottom - panel.y();
                panel.setY(rowBottom);
                panel.setHeight(std::max(0, panel.height() - shift));
                it->second->setGeometry(panel);
            }
            break;
        }

        QWidget* topMenu = nullptr;
        for (const auto& [key, row] : folds_) {
            Q_UNUSED(key);
            if (row.button && row.button->y() <= toolbarY + 4) {
                topMenu = row.button;
                break;
            }
        }
        if (topMenu && statusShow_) {
            QList<QWidget*> rowWidgets{topMenu, statusShow_};
            if (statusHide_ && statusHide_->isVisible()) rowWidgets.append(statusHide_);
            for (const skin::Control& c : s.tree.controls) {
                if (c.type != "BUTTON" || c.window != toolbarWindow || !c.top.empty() || !c.visible || c.offPane ||
                    c.rect.empty() || c.rect.y0 > 4 || folded_.count(c.window + "." + c.name))
                    continue;
                const auto it = widgets_.find(c.window + "." + c.name);
                if (it != widgets_.end() && it->second->isVisible()) rowWidgets.append(it->second);
            }

            auto boundsOfRow = [&] {
                QRect bounds;
                for (QWidget* button : rowWidgets)
                    bounds = bounds.isNull() ? button->geometry() : bounds.united(button->geometry());
                return bounds;
            };
            const int paneLeft = statusSplit_.box.x0;
            const int paneRight = statusSplit_.box.x1;
            int excess = boundsOfRow().width() - std::max(0, paneRight - paneLeft);
            if (excess > 0) {
                // Keep the native Text/Info actions and their widths; compact link/status controls
                // yield width first if the pane cannot hold the normal toolbar.
                auto* menuButton = qobject_cast<QPushButton*>(topMenu);
                auto contentWidth = [](QWidget* button) {
                    auto* push = qobject_cast<QPushButton*>(button);
                    if (!push) return 1;
                    return push->fontMetrics().horizontalAdvance(push->text()) +
                           (push->icon().isNull() ? 0 : push->iconSize().width()) + 16;
                };
                QList<QWidget*> shrinkOrder{topMenu, statusShow_};
                if (statusHide_ && statusHide_->isVisible()) shrinkOrder.append(statusHide_);
                for (QWidget* button : rowWidgets)
                    if (button != topMenu && button != statusShow_ && button != statusHide_) shrinkOrder.append(button);
                for (QWidget* button : shrinkOrder) {
                    if (excess <= 0) break;
                    const int floor = std::min(button->width(), std::max(32, contentWidth(button)));
                    const int reduction = std::min(excess, button->width() - floor);
                    button->resize(button->width() - reduction, button->height());
                    excess -= reduction;
                }
                // Extremely narrow panes can fall below text-based minimums; preserve every
                // button/action and use the available width rather than allowing off-pane controls.
                for (QWidget* button : shrinkOrder) {
                    if (excess <= 0) break;
                    const int reduction = std::min(excess, std::max(0, button->width() - 1));
                    button->resize(button->width() - reduction, button->height());
                    excess -= reduction;
                }
                std::sort(rowWidgets.begin(), rowWidgets.end(),
                          [](QWidget* a, QWidget* b) { return a->x() < b->x(); });
                QVector<int> gaps;
                for (qsizetype i = 1; i < rowWidgets.size(); ++i)
                    gaps.append(std::max(0, rowWidgets[i]->x() - rowWidgets[i - 1]->geometry().right() - 1));
                for (qsizetype i = gaps.size() - 1; excess > 0 && i >= 0; --i) {
                    const int reduction = std::min(excess, gaps[i]);
                    gaps[i] -= reduction;
                    excess -= reduction;
                }
                int x = rowWidgets.isEmpty() ? paneLeft : rowWidgets.front()->x();
                for (qsizetype i = 0; i < rowWidgets.size(); ++i) {
                    rowWidgets[i]->move(x, rowWidgets[i]->y());
                    x += rowWidgets[i]->width() + (i < gaps.size() ? gaps[i] : 0);
                }
            }
            const QRect row = boundsOfRow();
            const int lowShift = paneLeft - row.left();
            const int highShift = paneRight - 1 - row.right();
            if (lowShift <= highShift) {
                const int centeredShift = (paneLeft + paneRight - row.left() - row.right() - 1) / 2;
                const int shift = std::clamp(centeredShift, lowShift, highShift);
                for (QWidget* button : rowWidgets) button->move(button->x() + shift, button->y());
            } else {
                // If even content-sized compact controls cannot fit, pin the group to the pane
                // edge rather than letting a control drift off-screen.
                const int shift = lowShift;
                for (QWidget* button : rowWidgets) button->move(button->x() + shift, button->y());
            }
        }
    }
    if (statusApplied_ && statusShow_) {
        const int rowBottom = std::max(statusShow_->geometry().bottom(),
                                       statusHide_ && statusHide_->isVisible() ? statusHide_->geometry().bottom()
                                                                               : statusShow_->geometry().bottom()) + 1;
        int footerTop = height();
        if (s.file) {
            if (const skin::Block* main = skin::findMainWindow(*s.file)) {
                for (const skin::Control& c : s.tree.controls) {
                    if (c.window != main->name || c.type != "INPUT" || !c.top.empty() || !c.visible || c.offPane ||
                        c.rect.empty())
                        continue;
                    const auto input = widgets_.find(c.window + "." + c.name);
                    if (input != widgets_.end() && input->second->isVisible())
                        footerTop = std::min(footerTop, input->second->geometry().top());
                }
            }
        }
        for (const skin::Control& c : s.tree.controls) {
            if (!c.top.empty() || c.type != "BROWSER" || !skin::nameHas(c.name, {"chat", "output"}) ||
                c.rect.empty())
                continue;
            const std::string controlKey = c.window + "." + c.name;
            const auto it = widgets_.find(controlKey);
            if (it == widgets_.end()) continue;
            QRect browser(c.rect.x0, c.rect.y0 + menuBarHeight(), c.rect.dx(), c.rect.dy());
            const int shift = rowBottom - browser.y();
            browser.setY(rowBottom);
            browser.setHeight(std::max(0, browser.height() - shift));
            // The native WebView is a foreign-window overlay, so QWidget clipping alone cannot
            // protect the bottom-anchored native chat input/footer while this pane is collapsed.
            // Use the live main-window INPUT geometry as the footer boundary and shorten the
            // actual browser widget bounds before Qt projects them to the Android view.
            browser.setHeight(std::max(0, std::min(browser.height(), footerTop - browser.y())));
            it->second->setGeometry(browser);
        }
    }
    for (StatPanelWidget* sp : infos_) sp->setStatusToggleVisible(statusToggleAvailable());
    applyStatusOfferToPages();

    // Window title, from a winset of the main window's `title`.
    std::string t;
    if (!s.mainWindow.empty() && (s.props.get(s.mainWindow, "title", t) || s.props.get("mainwindow", "title", t)))
        skinTitle_ = QString::fromStdString(t);
    updateTitle();
    // Popup visibility/title writes follow the same immutable property snapshot.
    if (host_) host_->syncPopupProps(s.props);
    scheduleMapAutoFit(true);
#ifdef Q_OS_ANDROID
    // Last: the splitter handles and runtime BROWSER/MAP panes above were raised, which would put them over a popup
    // sheet (and take its touches). Sheets go back on top of the skin contents.
    if (host_) host_->raisePopups();
#endif
}

void SkinWindow::setSkinIcon(const QString& name, const QByteArray& bytes) {
    QImage img = bytes.isEmpty() ? QImage() : skinIconImage(bytes);
    if (!bytes.isEmpty() && img.isNull())
        std::fprintf(stderr, "[icon] window icon \"%s\": %d bytes that do not decode - Fugue's icon instead\n",
                     name.toUtf8().constData(), int(bytes.size()));
    skinIcon_ = !img.isNull();
    setWindowIcon(skinIcon_ ? QIcon(QPixmap::fromImage(img)) : fugueIcon());
    // A browse() popup is a child WINDOW: Qt reads the parent's icon when it is created but sends an open one no change,
    // so bring the open ones along. A dialog with an icon of its own (prompts, options, macros: Fugue's) keeps it.
    for (QWidget* c : findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
        if (c->isWindow() && !c->testAttribute(Qt::WA_SetWindowIcon) && c->windowHandle())
            c->windowHandle()->setIcon(windowIcon());
}

void SkinWindow::updateTitle() {
    QString t = skinTitle_;
    // "Dream Seeker" is the default skin's title, in a world's own copy of that skin too: stock shows the world's name
    // (stock 516.1689).
    if (t == "Dream Seeker") t.clear();
    if (t.isEmpty()) t = worldName_;
    setWindowTitle(t.isEmpty() ? QString("Fugue") : t);
}

void SkinWindow::rebuildMenu(const skin::Menu& m) {
    QString sig;
    for (const skin::MenuCat& c : m.cats) {
        sig += "|" + QString::fromStdString(c.name + ":" + c.label) + (c.disabled ? "!" : "");
        for (const skin::MenuItem& it : c.items)
            sig += "," + QString::fromStdString(it.name + ":" + it.label + ":" + it.command) +
                   (it.disabled ? "!" : "") + (it.separator ? "-" : "");
    }
    if (menuSigValid_ && sig == menuSig_) return;
    menuSig_ = sig;
    menuSigValid_ = true;
    menuActs_.clear();
    menuChk_.clear();
    if (bar_) {
        // clear() removes actions, but does not destroy the QMenus created by addMenu().
        const auto actions = bar_->actions();
#ifdef Q_OS_ANDROID
        // Remove the actions first, while the QMenus and their QPlatformMenus are still alive: deleting a QMenu first
        // leaves its QPlatformMenu in QAndroidPlatformMenuBar's list, and the next ActionChanged event
        // (menu->setEnabled below) calls tag() on that freed object.
        QList<QMenu*> menus;
        for (QAction* action : actions)
            if (QMenu* menu = action->menu()) menus.append(menu);
        bar_->clear();
        for (QMenu* menu : menus) delete menu;
#else
        for (QAction* action : actions) delete action->menu();
        bar_->clear();
#endif
    }
    if (m.empty()) {
        if (bar_) bar_->hide();
        return;
    }
    if (!bar_) {
        bar_ = new QMenuBar(this);
        bar_->setFont(skinMenuFont());
        // Stock DreamSeeker's system-menu entries (shell/macrodialog.h) sit under the caption icon. The window manager
        // owns that icon here, so the same entries sit behind the window icon in the menu bar's corner.
        sysBtn_ = new BarCornerButton(bar_);
        sysBtn_->setObjectName("systemmenu");
        sysBtn_->setAutoRaise(true);
        sysBtn_->setPopupMode(QToolButton::InstantPopup);
        sysBtn_->setToolTip("Options & Messages, Macros...");
        sysBtn_->setIcon(windowIcon());
        sysBtn_->setMenu(clientMenu_);
        connect(this, &QWidget::windowIconChanged, sysBtn_, &QToolButton::setIcon);
        // The button must not make the bar taller, or every skin's client area would shrink. QMenuBar pads a corner
        // widget by its panel width and vertical margin, so the button is sized to the bar's item height.
        const int pad = bar_->style()->pixelMetric(QStyle::PM_MenuBarPanelWidth, nullptr, bar_) +
                        bar_->style()->pixelMetric(QStyle::PM_MenuBarVMargin, nullptr, bar_);
        QMenuBar probe;
        probe.setStyle(bar_->style());
        probe.setFont(bar_->font());
        probe.addMenu("X");
        const int itemH = std::max(8, probe.sizeHint().height() - 2 * pad);
        sysBtn_->setIconSize(QSize(itemH - 4, itemH - 4));
        sysBtn_->setFixedSize(itemH, itemH);
        static_cast<BarCornerButton*>(sysBtn_)->hint = QSize(itemH, itemH);  // QMenuBar sizes itself from the HINT
        bar_->setCornerWidget(sysBtn_, Qt::TopLeftCorner);
    }
    auto withAccel = [](const std::string& label, int accel) {
        QString t = QString::fromStdString(label);
        if (accel >= 0 && accel < t.size()) t.insert(accel, '&');
        return t;
    };
    for (const skin::MenuCat& c : m.cats) {
        QMenu* menu = bar_->addMenu(withAccel(c.label, c.accel));
        menu->setFont(bar_->font());  // a popup does not inherit its parent's font
        menu->setEnabled(!c.disabled);
        QHash<QString, QActionGroup*> groups;
        for (const skin::MenuItem& it : c.items) {
            if (it.separator) {
                menu->addSeparator();
                continue;
            }
            QString text = withAccel(it.label, it.accel);
            if (!it.shortcut.empty()) text += "\t" + QString::fromStdString(it.shortcut);
            QAction* a = menu->addAction(text);
            a->setEnabled(!it.disabled);
            if (it.canCheck) {
                a->setCheckable(true);
                a->setChecked(it.checked);
                if (!it.name.empty()) {
                    menuActs_.emplace(it.name, a);
                    menuChk_[it.name] = it.checked;
                }
                if (!it.group.empty()) {
                    QString g = QString::fromStdString(it.group);
                    if (!groups.contains(g)) {
                        groups[g] = new QActionGroup(menu);
                        groups[g]->setExclusive(true);
                    }
                    groups[g]->addAction(a);
                }
            }
            QString cmd = QString::fromStdString(it.command);
            // A can-check item's is-checked flips before its command runs, as a pushbox button's does (applyProps).
            // Worlds test the new state in the command, and the change also lands in the overlay.
            std::string name = it.canCheck ? it.name : std::string();
            if (!cmd.isEmpty() || !name.empty())
                connect(a, &QAction::triggered, this, [this, cmd, name, a] {
                    if (!name.empty()) {
                        menuChk_[name] = a->isChecked();
                        live_->winset("", name + ".is-checked=" + (a->isChecked() ? "true" : "false"));
                    }
                    if (!cmd.isEmpty()) emit menuCommand(cmd);
                });
        }
    }
    bar_->setGeometry(0, 0, width(), bar_->sizeHint().height());
    bar_->show();
}

// A winset of a menu item's is-checked moves the check mark, and a radio sibling unchecked by a pick follows.
// Only a changed value is pushed.
void SkinWindow::syncMenuChecks(const skin::Menu& m) {
    for (const skin::MenuCat& c : m.cats)
        for (const skin::MenuItem& it : c.items) {
            if (it.name.empty() || !it.canCheck) continue;
            auto was = menuChk_.find(it.name);
            if (was == menuChk_.end() || was->second == it.checked) continue;
            was->second = it.checked;
            auto [b, e] = menuActs_.equal_range(it.name);
            for (auto i = b; i != e; ++i) i->second->setChecked(it.checked);
        }
}

void SkinWindow::syncFromLive() {
    if (syncing_) return;
    syncing_ = true;
    refreshCompact();
    skin::SkinSnapshot s = live_->snapshot();
    if (!s.file) {
        syncing_ = false;
        return;
    }
    if (s.fileId != builtFileId_) {
        rebuild(s);
#ifdef Q_OS_ANDROID
        host_->layoutPopups();
#endif
    }
    // The menu bar and the status bar come first: their heights come off the client area the layout is measured in.
    int before = chromeHeight();
    rebuildMenu(s.menu);
    syncMenuChecks(s.menu);
    if (bar_ && !bar_->isHidden()) bar_->setGeometry(0, 0, width(), bar_->sizeHint().height());
    syncStatusBar(s);
    if (chromeHeight() != before) {
        live_->setClient(width(), clientHeight());
        s = live_->snapshot();
    }
    // A winset of the main window's size names its client area; the menu bar and the status strip come on top, as they
    // do in stock DreamSeeker 516 (a 224x224 window's frame grows by 64 both ways for main.size=288x288). The live
    // layout has the new size already. A maximized or full-screen window stays so and gets the size when it is
    // restored (516.1689); its real client area stays the layout's.
    if (s.windowSizeSeq != lastWindowSizeSeq_) {
        lastWindowSizeSeq_ = s.windowSizeSeq;
#ifndef Q_OS_ANDROID
        if (isWindow() && s.windowWidth > 0 && s.windowHeight > 0) {
            requestedClient_ = QSize(s.windowWidth, s.windowHeight);
            if (isMaximized() || isFullScreen()) {
                restoreClient_ = requestedClient_;
                publishWindowState();
                live_->setClient(width(), clientHeight());
                s = live_->snapshot();
            } else {
                resize(s.windowWidth, s.windowHeight + chromeHeight());
            }
        }
#endif
    }
    // A winset of its pos moves the frame's top-left there (516.1689); a maximized window gets it when restored.
    if (s.windowPosSeq != lastWindowPosSeq_) {
        lastWindowPosSeq_ = s.windowPosSeq;
#ifndef Q_OS_ANDROID
        if (isWindow()) {
            if (isMaximized() || isFullScreen())
                restorePos_ = QPoint(s.windowPosX, s.windowPosY);
            else
                move(s.windowPosX, s.windowPosY);
        }
#endif
    }
    if (s.maximizeSeq != lastMaximizeSeq_) {
        lastMaximizeSeq_ = s.maximizeSeq;
#ifndef Q_OS_ANDROID
        if (isWindow())
            setWindowState(s.maximize ? windowState() | Qt::WindowMaximized : windowState() & ~Qt::WindowMaximized);
#endif
    }
    if (s.generation != lastGen_ || s.fileId != snap_.fileId) {
        apply(s);
        lastGen_ = s.generation;
    }
    snap_ = s;
    markMapShown();
    markInfoShown();
    if (QSize cl(s.client.dx(), s.client.dy()); cl != lastClient_ && cl.width() > 0 && cl.height() > 0) {
        lastClient_ = cl;
        emit clientResized(cl);
    }
    if (s.macro != lastMacro_ || s.macroGen != lastMacroGen_) {
        bool first = lastMacro_.empty();
        lastMacro_ = s.macro;
        lastMacroGen_ = s.macroGen;
        if (!first || !s.macro.empty()) emit macroChanged(QString::fromStdString(s.macro));
    }
    if (s.focusSeq != lastFocusSeq_) {
        lastFocusSeq_ = s.focusSeq;
        if (const skin::Control* c = s.tree.byName(s.focus)) {
            auto it = widgets_.find(c->window + "." + c->name);
            if (it != widgets_.end() && it->second->isVisible()) {
                if (!c->top.empty()) it->second->window()->activateWindow();
                it->second->setFocus(Qt::OtherFocusReason);
            }
        }
    }
    syncing_ = false;
}

QWidget* SkinWindow::floatWindow(const std::string& window, const skin::SkinSnapshot& s) {
    const std::string key = skin::lowerAscii(window);
    if (auto it = floats_.find(key); it != floats_.end()) return it->second;
    const skin::Block* b = s.file ? s.file->window(window) : nullptr;
    const skin::Elem* m = b ? b->main() : nullptr;
    Qt::WindowFlags fl = Qt::Dialog | Qt::WindowCloseButtonHint;
    if (m && !m->boolv("titlebar", true)) fl |= Qt::FramelessWindowHint;
    if (m && m->boolv("can-minimize", true)) fl |= Qt::WindowMinimizeButtonHint;
    auto* fw = new FloatWindow(this, fl, [this, window] {
        live_->winset(window, "is-visible=false");
        std::string cmd;
        if (live_->winget(window, "on-close", cmd) && !skin::trimSpace(cmd).empty())
            emit worldCommand(QString::fromStdString(cmd));
        syncFromLive();
    });
    fw->setObjectName(QString::fromStdString(window));
    fw->setProperty("fugueControl", QString::fromStdString(window));
    fw->setAutoFillBackground(true);
    uint8_t c[4];
    if (m && m->color("background-color", c)) {
        QPalette pal = fw->palette();
        pal.setColor(QPalette::Window, QColor(c[0], c[1], c[2]));
        fw->setPalette(pal);
    }
    fw->hide();
    floats_[key] = fw;
    return fw;
}

// Size, place, title and show or hide each floating window. Showing one activates it and gives the keyboard to the
// control a winset last focused there, else its first visible control.
void SkinWindow::syncFloats(const skin::SkinSnapshot& s) {
    for (const skin::Floating& f : s.tree.floats) {
        const std::string key = skin::lowerAscii(f.window);
        auto it = floats_.find(key);
        if (it == floats_.end() && !f.visible) continue;
        QWidget* fw = it == floats_.end() ? floatWindow(f.window, s) : it->second;
        const skin::Block* b = s.file->window(f.window);
        const skin::Elem* m = b ? b->main() : nullptr;
        QSize sz(std::max(1, f.box.dx()), std::max(1, f.box.dy()));
        if (m && !m->boolv("can-resize", true))
            fw->setFixedSize(sz);
        else if (fw->size() != sz)
            fw->resize(sz);
        std::string pos, title;
        if (!s.props.get(f.window, "pos", pos) && m) pos = m->str("pos", "");
        if (pos != floatPos_[key]) {
            long long x, y;
            if (skin::parsePair(pos, ",", x, y)) fw->move(int(x), int(y));
            floatPos_[key] = pos;
        }
        if (!s.props.get(f.window, "title", title) && m) title = m->str("title", "");
        fw->setWindowTitle(title.empty() ? QStringLiteral(" ") : QString::fromStdString(title));
        if (!f.visible) {
            fw->hide();
            continue;
        }
        if (fw->isVisible()) continue;
        fw->show();
        fw->raise();
        fw->activateWindow();
        QWidget* target = nullptr;
        if (const skin::Control* c = s.tree.byName(s.focus); c && skin::lowerAscii(c->top) == key) {
            auto w = widgets_.find(c->window + "." + c->name);
            if (w != widgets_.end()) target = w->second;
        }
        for (const skin::Control& c : s.tree.controls) {
            if (target) break;
            if (skin::lowerAscii(c.top) != key) continue;
            auto w = widgets_.find(c.window + "." + c.name);
            if (w != widgets_.end() && w->second->isVisible()) target = w->second;
        }
        if (target) target->setFocus(Qt::OtherFocusReason);
    }
}

void SkinWindow::closeEvent(QCloseEvent* e) {
    host_->setQuitting();
    QWidget::closeEvent(e);
}

// What winget(client, null, ...) reports for the OS: dpi, screen-pos and screen-size.
//
// dpi is the logical DPI scale, not the device pixel ratio. Stock DreamSeeker sizes its windows in physical pixels
// even when it reports a dpi of 2, and vg multiplies its browse() sizes by that answer. This client sizes in Qt
// logical pixels, which already carry the device pixel ratio, so the answer is logicalDotsPerInch / 96. Answering
// with the device pixel ratio would double vg's windows on any HiDPI screen.
void SkinWindow::publishClientEnv() {
    char dpi[32];
    QScreen* scr = screen();
#ifdef Q_OS_ANDROID
    // Qt Android's logicalDotsPerInch is density*72 (2.4375 at density 3.25), but this client's logical pixels are
    // already dp and browse() sizes are used as logical pixels, so vg/NanoUI must not scale them: report 1.
    (void)scr;
    std::snprintf(dpi, sizeof dpi, "%g", popupgeometry::kAndroidReportedDpi);
#else
    std::snprintf(dpi, sizeof dpi, "%g", scr ? scr->logicalDotsPerInch() / 96.0 : 1.0);
#endif
    live_->setClientEnv("dpi", dpi);
    if (QScreen* sc = screen()) {
        QRect a = sc->availableGeometry();
        live_->setClientEnv("screen-pos", std::to_string(a.x()) + "," + std::to_string(a.y()));
        live_->setClientEnv("screen-size", std::to_string(a.width()) + "x" + std::to_string(a.height()));
    }
}

// The main window's place on the screen, as its frame's top-left. Stock answers this for mainwindow.pos and outer-pos.
// While maximized, stock answers the place the window is restored to (516.1689: main.pos stayed 100,120 with the frame
// at -8,-8), so a maximized or full-screen window's moves are not published.
void SkinWindow::moveEvent(QMoveEvent* e) {
    QWidget::moveEvent(e);
    if (isWindow() && !isMaximized() && !isFullScreen())
        live_->setWindowPos("", frameGeometry().x(), frameGeometry().y());
    publishFrame();
}

void SkinWindow::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (isWindow() && !isMaximized() && !isFullScreen())
        live_->setWindowPos("", frameGeometry().x(), frameGeometry().y());
    publishFrame();
    publishWindowState();
}

// The frame's size: winget `outer-size`. Stock answers its window rectangle, which on Windows includes the invisible
// resize borders (516.1689 at 96 dpi: 256x298 for a 240x240 client, where Qt's frame geometry is 240x290), so this
// reads the same rectangle of this window, in logical pixels. Elsewhere it is Qt's frame geometry. The menu bar and
// the status strip are this client's, so the answer equals stock's only where they are the same height.
void SkinWindow::publishFrame() {
    if (!isWindow()) return;
    QSize frame = frameGeometry().size();
#ifdef Q_OS_WIN
    RECT r;
    if (testAttribute(Qt::WA_WState_Created) && QGuiApplication::platformName() == QLatin1String("windows") &&
        GetWindowRect(reinterpret_cast<HWND>(winId()), &r)) {
        const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1;
        frame = QSize(int(std::lround((r.right - r.left) / dpr)), int(std::lround((r.bottom - r.top) / dpr)));
    }
#endif
    live_->setWindowFrame(frame.width(), frame.height());
}

void SkinWindow::publishWindowState() {
    if (!isWindow()) return;
    const bool zoomed = isMaximized() || isFullScreen();
    if (zoomed == zoomed_ && !zoomed) return;
    zoomed_ = zoomed;
    QSize restore = restoreClient_;
    if (!restore.isValid() && normalGeometry().isValid())
        restore = QSize(normalGeometry().width(), std::max(0, normalGeometry().height() - chromeHeight()));
    if (!restore.isValid()) restore = normalClient_;
    live_->setWindowState(zoomed, restore.width(), restore.height());
}

// Maximizing publishes the size the window is restored to; restoring gives it a size or pos winset that arrived
// meanwhile (516.1689: main.size=300x300 sent to a maximized window left it maximized and made it 300x300 when
// restored).
void SkinWindow::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() != QEvent::WindowStateChange || !isWindow()) return;
#ifndef Q_OS_ANDROID
    const bool wasZoomed = zoomed_;
#endif
    publishWindowState();
#ifndef Q_OS_ANDROID
    if (wasZoomed && !zoomed_ && (restoreClient_.isValid() || restorePos_)) {
        const QSize size = std::exchange(restoreClient_, QSize());
        const std::optional<QPoint> pos = std::exchange(restorePos_, std::nullopt);
        // After the platform has put back its own restore geometry.
        QMetaObject::invokeMethod(
            this,
            [this, size, pos] {
                if (isMaximized() || isFullScreen()) return;
                if (size.isValid()) resize(size.width(), size.height() + chromeHeight());
                if (pos) move(*pos);
            },
            Qt::QueuedConnection);
    }
#endif
}

// ---- Compact mobile skin ---------------------------------------------------------------------------------------------

void SkinWindow::refreshCompact() {
    const bool now = compact::active(QSizeF(width(), clientHeight()));
    if (now == compact_) return;
    compact_ = now;
    mapAutoFitCacheValid_ = false;
    lastGen_ = static_cast<decltype(lastGen_)>(-1);  // the layout is applied again: rows fold or unfold, the pane comes back
    compact::setPagesActive(now);
    for (StatPanelWidget* sp : infos_) sp->setCompact(now);
    applyCompactToPages();
}

void SkinWindow::applyCompactToPages() {
#if FUGUE_HTML_WEBENGINE || FUGUE_HTML_WEBVIEW
    const QString js = QStringLiteral("window.__fugueCompactTabs&&window.__fugueCompactTabs(%1)").arg(compact_ ? "true" : "false");
    for (BrowserPane* bp : browsers_)
        if (bp && bp->page()) bp->page()->runJavaScript(js);
#endif
}

QWidget* SkinWindow::compactMenuButton(const QString& firstButtonKey) const {
    const auto it = folds_.find(firstButtonKey.toStdString());
    return it == folds_.end() ? nullptr : it->second.button;
}

void SkinWindow::unfoldButtons() {
    for (auto& [k, f] : folds_) delete f.button;
    folds_.clear();
    folded_.clear();
}

// Runs before the controls are placed: decides which BUTTON rows are folded (skin/compactlayout.h has the rule) and keeps
// their menu buttons in place. A folded button is not placed at all (it is hidden with the other unplaced controls); the
// row keeps each button's label and command, and a pick in the menu emits buttonCommand(command) for the one chosen.
void SkinWindow::foldButtons(const skin::SkinSnapshot& s) {
    std::map<std::string, FoldedRow> next;
    std::set<std::string> folded;
    if (compact_) {
        std::vector<skin::ButtonInfo> buttons, inputs;
        std::vector<std::string> keys, texts, commands;
        for (const skin::Control& c : s.tree.controls) {
            if (!c.top.empty() || !c.visible || c.offPane) continue;
            if (c.type == "INPUT") {
                skin::ButtonInfo in;
                in.window = c.window;
                in.rect = c.rect;
                inputs.push_back(in);
                continue;
            }
            if (c.type != "BUTTON" || c.disabled) continue;
            auto get = [&](const char* key) {
                std::string v;
                if (s.props.controlProp(c.window, c.name, key, v)) return v;
                return c.elem ? c.elem->str(key, "") : std::string();
            };
            const std::string bt = skin::lowerAscii(get("button-type"));
            skin::ButtonInfo b;
            b.window = c.window;
            b.rect = c.rect;
            // A push button is a button whose button-type is not pushbox / checkbox. A group or an is-checked saved with it (vg's
            // Wiki / Forum / Rules row has both) changes nothing for a push button: it only means something to the others.
            b.plain = bt.empty() || bt == "pushbutton";
            b.hasText = !get("text").empty();
            b.hasCommand = !get("command").empty();
            b.iconOnly = b.plain && !b.hasText && b.hasCommand && !get("image").empty();
            buttons.push_back(b);
            keys.push_back(c.window + "." + c.name);
            texts.push_back(get("text"));
            commands.push_back(get("command"));  // the folded button is not placed, so the menu keeps what it needs
        }
        const auto rows = skin::foldableRows(buttons, inputs);
        const auto joins = skin::iconJoins(buttons, rows);
        int rowNo = -1;
        for (const auto& row : rows) {
            ++rowNo;
            FoldedRow fr;
            for (int i : row) {
                fr.members.push_back(keys[i]);
                fr.labels << QString::fromStdString(texts[i]).remove('&');
                fr.commands << QString::fromStdString(commands[i]);
                folded.insert(keys[i]);
            }
            // Icon-only buttons of the same row (Discord, Donate): their image is not drawn here, so they join the menu, named
            // after their command.
            for (const auto& [bi, ri] : joins) {
                if (ri != rowNo) continue;
                const QString cmd = QString::fromStdString(commands[bi]).trimmed();
                // A dot-command (".openlink https://...") says nothing in its verb: the button's own name is the label.
                QString label = cmd.startsWith(QLatin1Char('.')) ? QString::fromStdString(keys[bi]).section(QLatin1Char('.'), -1)
                                                                : cmd.section(QRegularExpression("\\s"), 0, 0);
                if (label.isEmpty()) label = cmd.section(QRegularExpression("\\s"), 0, 0);
                label.replace(QLatin1Char('-'), QLatin1Char(' ')).replace(QLatin1Char('_'), QLatin1Char(' '));
                if (!label.isEmpty()) label[0] = label[0].toUpper();
                fr.members.push_back(keys[bi]);
                fr.labels << label;
                fr.commands << QString::fromStdString(commands[bi]);
                folded.insert(keys[bi]);
            }
            const std::string first = fr.members.front();
            const auto old = folds_.find(first);
            if (old != folds_.end()) fr.button = old->second.button;
            if (!fr.button) {
                auto* mb = new QPushButton(this);
                mb->setObjectName("compactMenuButton");
                mb->setFocusPolicy(Qt::NoFocus);
                mb->setText(QStringLiteral("Menu"));
                mb->setIcon(compactIcon::make(compactIcon::Glyph::Bars, mb->fontMetrics().height(), mb->palette().buttonText().color()));  // drawn: U+2630 is tofu on Android
                mb->setIconSize(QSize(mb->fontMetrics().height(), mb->fontMetrics().height()));
                connect(mb, &QPushButton::clicked, this, [this, first] {
                    const auto it = folds_.find(first);
                    if (it == folds_.end()) return;
                    QStringList labels = it->second.labels;
                    const QStringList commands = it->second.commands;
                    if (statusToggleAvailable() && !nativeStatusToolbar_)
                        labels << (statusApplied_ ? QStringLiteral("Show status") : QStringLiteral("Hide status"));
                    CompactListPopup::open(it->second.button, labels, -1, [this, commands](int i) {
                        if (i == int(commands.size())) return toggleStatusPane();  // the extra entry
                        if (i < 0 || i >= int(commands.size()) || commands[i].isEmpty()) return;
                        emit buttonCommand(commands[i]);  // what the button's own click sends
                    });
                });
                fr.button = mb;
            }
            const skin::Rect u = skin::unionOf(buttons, row);
            const bool topRow = u.y0 <= 4;
            const int menuWidth = topRow ? std::clamp(fr.button->sizeHint().width(), kStatusSelectorMinW, kStatusSelectorTopRowW) : u.dx();
            const int menuHeight = topRow ? std::max(kStatusHideButtonW, u.dy()) : u.dy();
            fr.button->setGeometry(u.x0, u.y0 + menuBarHeight(), menuWidth, menuHeight);
            fr.button->show();
            fr.button->raise();
            next[first] = std::move(fr);
        }
    }
    for (auto& [k, f] : folds_)
        if (!next.count(k) && f.button) delete f.button;
    folds_ = std::move(next);
    folded_ = std::move(folded);
}

void SkinWindow::placeStatusShowButton() {
    const bool vert = statusSplit_.vert;
    const skin::Rect& box = statusSplit_.box;
    QWidget* topMenu = nullptr;
    for (const auto& [key, row] : folds_) {
        Q_UNUSED(key);
        if (row.button && row.button->y() <= menuBarHeight() + 4) {
            topMenu = row.button;
            break;
        }
    }
    const bool hasNativeStatusSelector = (!statusInfoKey_.empty() && !statView_.tabs.isEmpty()) || !statusBrowserKey_.empty();
    const bool sharedTopRow = !vert && topMenu && hasNativeStatusSelector &&
        box.x1 >= topMenu->geometry().right() + 1 + kSharedTopRowSpan;
    nativeStatusToolbar_ = sharedTopRow;
    const int toolbarHeight = sharedTopRow && nativeToolbarRowHeight_ > 0
                                  ? nativeToolbarRowHeight_
                                  : skin::kStatusRestoreRow;
    if (sharedTopRow && topMenu) {
        QRect menuGeometry = topMenu->geometry();
        menuGeometry.setHeight(toolbarHeight);
        topMenu->setGeometry(menuGeometry);
    }
    // A native INFO control owns the selector without a page bridge. Browser stat panes
    // keep their document-scoped owner; tgui chat panels remain untouched.
    const std::string owner = sharedTopRow && statusInfoKey_.empty() ? statusBrowserKey_ : std::string();
    if (nativeStatusOwnerKey_ != owner) {
        const auto old = widgets_.find(nativeStatusOwnerKey_);
        auto* browser = old == widgets_.end() ? nullptr : qobject_cast<BrowserPane*>(old->second);
        if (browser && browser->page())
            browser->page()->runJavaScript(QStringLiteral("window.__fugueCompactNativeStatus&&window.__fugueCompactNativeStatus(false)"));
        nativeStatusOwnerKey_ = owner;
    }
    if (!owner.empty()) {
        const auto it = widgets_.find(owner);
        auto* browser = it == widgets_.end() ? nullptr : qobject_cast<BrowserPane*>(it->second);
        if (browser && browser->page())
            browser->page()->runJavaScript(QStringLiteral("window.__fugueCompactNativeStatus&&window.__fugueCompactNativeStatus(true)"));
    }
    for (const auto& [key, widget] : widgets_)
        if (auto* panel = qobject_cast<StatPanelWidget*>(widget))
            panel->setToolbarHosted(sharedTopRow && key == statusInfoKey_);

    const bool show = compact_ && statusKnown_ && (statusApplied_ || sharedTopRow);
    if (!show) {
        if (statusShow_) statusShow_->hide();
        if (statusHide_) statusHide_->hide();
        nativeStatusToolbar_ = false;
        return;
    }
    if (!statusShow_) {
        statusShow_ = new QPushButton(this);
        statusShow_->setObjectName("statusShowButton");
        statusShow_->setFocusPolicy(Qt::NoFocus);
        connect(statusShow_, &QPushButton::clicked, this, [this] {
            if (statusApplied_) {
                toggleStatusPane();
                return;
            }
            const auto info = widgets_.find(statusInfoKey_);
            auto* panel = info == widgets_.end() ? nullptr : qobject_cast<StatPanelWidget*>(info->second);
            if (panel) {
                panel->openTabList(statusShow_);
                return;
            }
            const auto it = widgets_.find(statusBrowserKey_);
            auto* browser = it == widgets_.end() ? nullptr : qobject_cast<BrowserPane*>(it->second);
            if (browser && browser->page())
                browser->page()->runJavaScript(QStringLiteral("window.__fugueCompactOpenStatusList&&window.__fugueCompactOpenStatusList()"));
        });
    }
    int w = kStatusSelectorW, x = box.x0, y = box.y0 + menuBarHeight();
    if (sharedTopRow) {
        w = kStatusSelectorTopRowW;
        x = topMenu->geometry().right() + kStatusRowGap;
        y = topMenu->geometry().y();
    } else if (!vert) {
        w = std::max(0, box.dx());
    } else if (!statusFirst_) {
        x = box.x1 - w;
    }
    statusShow_->setAccessibleName(statusApplied_ ? QStringLiteral("Show status") : QStringLiteral("Select status tab"));
    statusShow_->setToolTip(statusApplied_ ? QStringLiteral("Show status") : QStringLiteral("Select status tab"));
    if (statusApplied_) {
        compactIcon::Glyph arrow = vert ? (statusFirst_ ? compactIcon::Glyph::Right : compactIcon::Glyph::Left)
                                        : (statusFirst_ ? compactIcon::Glyph::Down : compactIcon::Glyph::Up);
        statusShow_->setIcon(compactIcon::make(arrow, statusShow_->fontMetrics().height(), statusShow_->palette().buttonText().color()));
        statusShow_->setIconSize(QSize(statusShow_->fontMetrics().height(), statusShow_->fontMetrics().height()));
        statusShow_->setText(QStringLiteral("Status"));
    } else {
        statusShow_->setIcon(QIcon());
        statusShow_->setText(statusShow_->fontMetrics().elidedText(statusTabLabel_, Qt::ElideRight, std::max(0, w - kStatusSelectorTextPad)));
    }
    if (!statusApplied_ && !statusInfoKey_.empty()) {
        const auto it = widgets_.find(statusInfoKey_);
        auto* panel = it == widgets_.end() ? nullptr : qobject_cast<StatPanelWidget*>(it->second);
        if (panel) statusShow_->setText(panel->tabButton()->text());
    }
    statusShow_->setGeometry(x, y, w, toolbarHeight);
    statusShow_->show();
    statusShow_->raise();

    if (!statusHide_) {
        statusHide_ = new QPushButton(this);
        statusHide_->setObjectName("statusHideButton");
        statusHide_->setFocusPolicy(Qt::NoFocus);
        statusHide_->setAccessibleName(QStringLiteral("Hide status"));
        statusHide_->setToolTip(QStringLiteral("Hide status"));
        statusHide_->setIcon(compactIcon::make(compactIcon::Glyph::Up, statusHide_->fontMetrics().height(),
                                                statusHide_->palette().buttonText().color()));
        statusHide_->setIconSize(QSize(statusHide_->fontMetrics().height(), statusHide_->fontMetrics().height()));
        connect(statusHide_, &QPushButton::clicked, this, &SkinWindow::toggleStatusPane);
    }
    if (sharedTopRow && !statusApplied_) {
        statusHide_->setGeometry(x + w + kStatusHideGap, y, kStatusHideButtonW, toolbarHeight);
        statusHide_->show();
        statusHide_->raise();
    } else {
        statusHide_->hide();
    }
    if (sharedTopRow) {
        std::vector<QWidget*> row{topMenu, statusShow_};
        const size_t splitDot = statusPath_.rfind('.');
        const std::string toolbarWindow =
            splitDot == std::string::npos ? std::string() : statusPath_.substr(0, splitDot);
        const skin::SkinSnapshot snapshot = live_->snapshot();
        for (const skin::Control& c : snapshot.tree.controls) {
            if (c.type != "BUTTON" || c.window != toolbarWindow || !c.top.empty() || !c.visible || c.offPane ||
                c.rect.empty() || c.rect.y0 > 4 || folded_.count(c.window + "." + c.name))
                continue;
            const auto it = widgets_.find(c.window + "." + c.name);
            if (it != widgets_.end() && std::find(row.begin(), row.end(), it->second) == row.end()) row.push_back(it->second);
        }
        if (statusHide_->isVisible()) row.push_back(statusHide_);
        int left = row.front()->geometry().left(), right = row.front()->geometry().right();
        for (QWidget* widget : row) {
            left = std::min(left, widget->geometry().left());
            right = std::max(right, widget->geometry().right());
        }
        const int targetLeft = statusSplit_.box.x0 + (statusSplit_.box.dx() - (right - left + 1)) / 2;
        const int shift = targetLeft - left;
        if (shift)
            for (QWidget* widget : row) widget->move(widget->x() + shift, widget->y());
    }
}

void SkinWindow::applyStatusOfferToPages() {
    const bool offered = statusToggleAvailable();
    compact::setPagesStatusOffered(offered);
    if (offered == statusOfferedToPages_) return;
    statusOfferedToPages_ = offered;
#if FUGUE_HTML_WEBENGINE || FUGUE_HTML_WEBVIEW
    const QString js = QStringLiteral("window.__fugueCompactStatus&&window.__fugueCompactStatus(%1)").arg(offered ? "true" : "false");
    for (BrowserPane* bp : browsers_)
        if (bp && bp->page()) bp->page()->runJavaScript(js);
#endif
}

void SkinWindow::compactServerChanged() {
    mapAutoFit_.reconnect();
    mapAutoFitPath_.clear();
    ++mapAutoFitEpoch_;
    ++mapAutoFitToken_;
    mapAutoFitQueued_ = false;
    mapAutoFitCacheValid_ = false;
    const bool wasCollapsed = statusApplied_;
    statusApplied_ = statusPending_ = false;
    if (statusKnown_ && !statusPath_.empty() && compact_ && wasCollapsed && !compact::statusCollapsed())
        live_->setSplitter(statusPath_, compact::statusRestorePct());  // the new server's pane is shown
    // (collapsed on the new server: apply() collapses it, as at startup)
    lastGen_ = static_cast<decltype(lastGen_)>(-1);  // the layout is applied again even though the skin did not change
    if (live_->loaded()) syncFromLive();
}

void SkinWindow::scheduleMapAutoFit(bool force) {
    if (!mapAutoFit_.enabled(compact_) || !live_ || !live_->loaded()) {
        mapAutoFitCacheValid_ = false;
        return;
    }
    auto* map = dynamic_cast<MapWidget*>(map_);
    if (!map) return;
    const QSize scene = map->sceneSize();
    const QSize client(width(), clientHeight());
    if (!force && mapAutoFitCacheValid_ && mapAutoFitCachedMap_ == map->size() &&
        mapAutoFitCachedScene_ == scene && mapAutoFitCachedClient_ == client)
        return;
    mapAutoFitCacheValid_ = true;
    mapAutoFitCachedMap_ = map->size();
    mapAutoFitCachedScene_ = scene;
    mapAutoFitCachedClient_ = client;
    const uint64_t revision = ++mapAutoFitRevision_;
    if (mapAutoFitQueued_) return;
    std::vector<skin::PaneControl> controls;
    controls.reserve(snap_.tree.controls.size());
    for (const skin::Control& c : snap_.tree.controls)
        if (c.visible && !c.offPane)
            controls.push_back({c.rect, c.type, c.window + "." + c.name, c.top});
    const skin::MapChatSplit split =
        skin::mapChatSplitter(snap_.tree.splitters, controls, live_->defaultMapId());
    mapAutoFitPath_ = split.found ? split.path : std::string();
    if (!split.found) return;
    if (scene.width() <= 0 || scene.height() <= 0) return;  // wait for the first rendered frame
    const MapPresentationSettings settings = map->presentationSettings();
    // Fixed zoom/icon-size and deliberate distortion are presentation choices, not
    // a viewport fit target. Leave them untouched.
    if (settings.zoom > 0 || settings.iconSize > 0 || !settings.letterbox) return;
    const auto target = skin::mapFitSplitterPercent(split, double(scene.width()) / scene.height(), map->height());
    if (!target || std::abs(*target - split.frac * 100.0) < 0.5) return;
    mapAutoFitQueued_ = true;
    const uint64_t epoch = mapAutoFitEpoch_;
    const uint64_t token = ++mapAutoFitToken_;
    QTimer::singleShot(0, this, [this, path = split.path, percent = *target, epoch, revision, token] {
        if (token != mapAutoFitToken_) return;
        mapAutoFitQueued_ = false;
        if (epoch != mapAutoFitEpoch_ || !mapAutoFit_.enabled(compact_) || !live_ || !live_->loaded()) return;
        if (revision != mapAutoFitRevision_) {
            mapAutoFitCacheValid_ = false;
            scheduleMapAutoFit();
            return;
        }
        live_->setSplitter(path, percent);
        syncFromLive();
    });
}

void SkinWindow::closeCompactPageList() {
    compact::setPageListOpen(false);
#if FUGUE_HTML_WEBENGINE || FUGUE_HTML_WEBVIEW
    for (BrowserPane* bp : browsers_)
        if (bp && bp->page()) bp->page()->runJavaScript(QStringLiteral("window.__fugueCompactClose&&window.__fugueCompactClose()"));
#endif
}

void SkinWindow::toggleStatusPane() {
    if (!statusKnown_ || statusPath_.empty() || !compact_) return;
    if (!statusApplied_) {
        const double frac = statusSplit_.frac * 100;
        if (frac > 2 && frac < 98) compact::setStatusRestorePct(frac);  // an already collapsed split keeps the old restore point
        statusApplied_ = true;
        compact::setStatusCollapsed(true);
        live_->setSplitter(statusPath_, skin::collapsedPct({statusPath_, statusFirst_, statusSplit_.vert, true}));
    } else {
        statusApplied_ = false;
        compact::setStatusCollapsed(false);
        live_->setSplitter(statusPath_, compact::statusRestorePct());
    }
    syncFromLive();
}

void SkinWindow::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    publishClientEnv();
    publishFrame();
    if (isWindow() && !isMaximized() && !isFullScreen() && !isMinimized())
        normalClient_ = QSize(width(), std::max(0, height() - chromeHeight()));
    if (bar_ && !bar_->isHidden()) bar_->setGeometry(0, 0, width(), bar_->sizeHint().height());
    if (status_ && !status_->isHidden())
        status_->setGeometry(0, std::max(0, height() - bottomInset() - kStatusBarH), width(), kStatusBarH);  // above the keyboard
    if (!live_->loaded()) return;
    refreshCompact();
    scheduleMapAutoFit(true);
    live_->setClient(width(), clientHeight());
    syncFromLive();
#ifdef Q_OS_ANDROID
    host_->layoutPopups();
#endif
}

// The map pane is shown once the map has a picture, since stock runs the pane's on-show only from then on: a skin whose
// split side is empty until the map's on-show fills it (a world's copy of the default skin) gets its map then. The pane
// is the window of the skin's default MAP, or its first.
void SkinWindow::markMapShown() {
    if (mapPaneShown_ || !hasMapFrame_ || !snap_.file) return;
    std::string first, def;
    for (const skin::Block& b : snap_.file->blocks)
        if (b.kind == "window")
            for (const skin::Elem* e : b.controls())
                if (e->type() == "MAP") {
                    if (first.empty()) first = b.name;
                    if (def.empty() && e->boolv("is-default", false)) def = b.name;
                }
    mapPaneShown_ = true;
    if (!first.empty()) live_->setPaneShown(def.empty() ? first : def);
}

// The statpanel pane is shown the same way, once it has a tab to show.
void SkinWindow::markInfoShown() {
    if (infoPaneShown_ || statView_.tabs.isEmpty() || !snap_.file) return;
    infoPaneShown_ = true;
    for (const skin::Block& b : snap_.file->blocks)
        if (b.kind == "window")
            for (const skin::Elem* e : b.controls())
                if (e->type() == "INFO") live_->setPaneShown(b.name);
}

void SkinWindow::appendChat(const QStringList& html) {
    chat_ += html;
    while (chat_.size() > 500) chat_.removeFirst();
    if (host_->chatHosted()) {  // the world's own chat page replaces the log: lines go to its output(), once READY
        for (const QString& h : html) host_->chatLine(h);
        return;
    }
    for (auto* o : outputs_) {
        for (const QString& h : html) o->append("<body>" + h + "</body>");
        o->verticalScrollBar()->setValue(o->verticalScrollBar()->maximum());
    }
}

// Qt applies a stylesheet's body rules only inside a <body> element, so every write to an OUTPUT control is wrapped.
// The first visible INPUT control, else the first one.
void SkinWindow::editCommand(const QString& text) {
    QLineEdit* target = nullptr;
    for (QLineEdit* le : inputs_)
        if (!target || (le->isVisible() && !target->isVisible())) target = le;
    if (!target) return;
    target->setText(text);
    target->setFocus();
    target->end(false);
}

QString SkinWindow::chatLog() const { return "<body>" + chat_.join("<br>") + "</body>"; }

// Qt applies a default stylesheet when HTML is parsed, so the log is re-set to restyle what is already shown.
void SkinWindow::setOutputStyle(const QString& css) {
    if (css == outputCss_) return;
    outputCss_ = css;
    for (auto* o : outputs_) {
        o->document()->setDefaultStyleSheet(css);
        o->setHtml(chatLog());
        o->verticalScrollBar()->setValue(o->verticalScrollBar()->maximum());
    }
}

void SkinWindow::setStat(const QString& html) { stat_ = html; }  // the INFO control renders setStatView()

void SkinWindow::setStatView(const StatView& v) {
    statView_ = v;
    markInfoShown();
    for (auto* i : infos_) i->setView(v);
    if (statusShow_ && nativeStatusToolbar_ && !statusApplied_ && !statusInfoKey_.empty()) {
        const auto it = widgets_.find(statusInfoKey_);
        auto* panel = it == widgets_.end() ? nullptr : qobject_cast<StatPanelWidget*>(it->second);
        if (panel) {
            statusShow_->setIcon(panel->tabButton()->icon());
            statusShow_->setIconSize(panel->tabButton()->iconSize());
            statusShow_->setText(statusShow_->fontMetrics().elidedText(
                panel->tabButton()->text(), Qt::ElideRight, std::max(0, statusShow_->width() - kStatusSelectorIconPad)));
        }
    }
}

void SkinWindow::showBrowse(const QString& name, const QString& params, const QString& html, quint64 skinRevision) {
    syncFromLive();  // a preceding dynamic winset may still have its GUI notification queued
    host_->open(name, params, html, skinRevision);
}
void SkinWindow::closeBrowse(const QString& name) { host_->close(name); }
// output(file, control) loads the file into that browser control, never into a window of its own.
void SkinWindow::showOutputFile(const QString& control, const QString& html) {
    if (declaresBrowser(control))
        host_->open(control, QString(), html);
    else
        std::fprintf(stderr, "[browse] output(file) to \"%s\": not a browser control of this skin - dropped\n",
                     control.toUtf8().constData());
}
void SkinWindow::pageCall(const QString& window, const QString& fn, const QStringList& args) {
    host_->pageCall(window, fn, args);
}

// Also a BROWSER a winset created at runtime in a skin window (syncRuntimeBrowsers): a browse() that arrives before
// the GUI has built it is held for it, not opened as a window of its own.
bool SkinWindow::declaresBrowser(const QString& name) const {
    return live_->wingetType(name.toStdString()) == "BROWSER";
}

// The skin file declares it: vg's interface/skin.dmf declares rpane.hosttracker and rpane.hosttracker2 at 1x1 with
// `is-visible = false`.
// Also a control the layout does not show now (its pane is not placed, as tg's browseroutput until its page swaps
// output_browser in, or its floating window is hidden): stock creates every control at load, so its page runs.
bool SkinWindow::declaresHiddenBrowser(const QString& name) const {
    std::string v;
    return declaresBrowser(name) && live_->winget(name.toStdString(), "is-visible", v) && !skin::winsetBool(v);
}

// browse(html, "window=W") where W names a skin window rather than a control: tg's tgui_say is a hidden 231x30
// window holding one BROWSER. Its page runs in that window's browser, so while the window is hidden the page runs
// windowless instead of in a popup of its own.
bool SkinWindow::hiddenWindowBrowser(const QString& name) const {
    const skin::File* f = snap_.file.get();
    if (!f || name.contains('.')) return false;
    for (const skin::Block& b : f->blocks) {
        if (b.kind != "window" || QString::fromStdString(b.name) != name) continue;
        if (skin::findMainWindow(*f) == &b) return false;
        bool browser = false;
        for (const skin::Elem& e : b.elems) browser = browser || e.type() == "BROWSER";
        if (!browser) return false;
        // A floating window's browser runs windowless until its control is built.
        if (skin::isFloatingWindow(*f, b)) {
            for (const skin::Elem& e : b.elems)
                if (e.type() == "BROWSER" && widgets_.count(b.name + "." + e.name)) return false;
            return true;
        }
        std::string v;
        if (!live_->winget(b.name, "is-visible", v)) return false;
        v = skin::lowerAscii(skin::trimSpace(v));
        return v == "false" || v == "0" || v == "no" || v == "off";
    }
    return false;
}

bool SkinWindow::clientOutput(const QString& control, const QString& encodedValue) {
    model::PageCall call;
    if (!model::parsePageCall(control.toStdString(), encodedValue.toStdString(), call, true)) return false;
    QStringList args;
    for (const auto& value : call.args) args << QString::fromStdString(value);
    pageCall(QString::fromStdString(call.target), QString::fromStdString(call.fn), args);
    return true;
}

BrowserPane* SkinWindow::runtimeBrowser(const QString& name) const {
    skin::SkinSnapshot::RuntimeControl rc;
    if (!live_->runtimeControl(name.toStdString(), rc) || rc.type != "BROWSER") return nullptr;
    return qobject_cast<BrowserPane*>(controlWidget(QString::fromStdString(rc.parent + "." + rc.name)));
}

QWidget* SkinWindow::controlWidget(const QString& windowDotName) const {
    auto it = widgets_.find(windowDotName.toStdString());
    return it == widgets_.end() ? nullptr : it->second;
}

std::string SkinWindow::expandMapCommandParams(const std::string& command) const {
    // These are control coordinates, not icon/world coordinates: stock includes letterbox margins
    // and allows negative/outside positions. Do not consult the model or inverse-project a MAP frame.
    const QPoint cursor = QCursor::pos();
    std::string out;
    bool quoted = false;
    for (size_t i = 0; i < command.size();) {
        if (command[i] == '\\' && i + 1 < command.size()) {
            out.append(command, i, 2);
            i += 2;
            continue;
        }
        if (command[i] == '"') quoted = !quoted;
        if (command.compare(i, 2, "[[") == 0) {
            const size_t end = command.find("]]", i + 2);
            if (end != std::string::npos) {
                const std::string token = command.substr(i + 2, end - i - 2);
                const size_t dot = token.rfind('.');
                if (dot != std::string::npos) {
                    const QString id = QString::fromStdString(token.substr(0, dot));
                    const std::string prop = skin::lowerAscii(token.substr(dot + 1));
                    if (prop == "mouse-pos" || prop == "size") {
                        for (const auto& c : snap_.tree.controls) {
                            if (c.type != "MAP") continue;
                            const QString path = QString::fromStdString(c.window + "." + c.name);
                            if (id.compare(path, Qt::CaseInsensitive) &&
                                id.compare(QString::fromStdString(c.name), Qt::CaseInsensitive))
                                continue;
                            if (QWidget* widget = controlWidget(path)) {
                                const QPoint pair = prop == "mouse-pos" ? widget->mapFromGlobal(cursor)
                                                                        : QPoint(widget->width(), widget->height());
                                out += std::to_string(pair.x()) + (quoted ? "," : " ") + std::to_string(pair.y());
                                i = end + 2;
                                break;
                            }
                        }
                        if (i == end + 2) continue;
                    }
                }
                // Skip unsupported tokens as a unit, including [[*]] (expanded later by the router).
                out.append(command, i, end + 2 - i);
                i = end + 2;
                continue;
            }
        }
        out += command[i++];
    }
    return out;
}

QWidget* SkinWindow::splitterHandle(const QString& windowDotName) const {
    auto it = handles_.find(windowDotName.toStdString());
    return it == handles_.end() ? nullptr : it->second;
}

QString SkinWindow::describe() const {
    QString s;
    for (const skin::Control& c : snap_.tree.controls) {
        auto it = widgets_.find(c.window + "." + c.name);
        s += QString("%1 %2.%3 (%4,%5 %6x%7)%8\n")
                 .arg(QString::fromStdString(c.type), QString::fromStdString(c.window), QString::fromStdString(c.name))
                 .arg(c.rect.x0)
                 .arg(c.rect.y0)
                 .arg(c.rect.dx())
                 .arg(c.rect.dy())
                 .arg(it == widgets_.end() ? " [no widget]" : "");
    }
    return s;
}

}  // namespace fugue::shell
