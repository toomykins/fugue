// The compact mobile skin (shell/compactmode.h): when it is on, the button-row rule, the status/chat divider, the stat
// tab dropdown (native and in a stat-browser page) and what is remembered. Desktop behaviour with the mode off is
// covered by the other suites; here FUGUE_COMPACT forces it on.
#include <QApplication>
#include <QFontDatabase>
#include <QLabel>
#include <QLayout>
#include <cmath>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTemporaryDir>
#include <QtTest>
#include "tests/testmain.h"
#include "shell/browserpane.h"
#include "shell/compactdiag.h"
#include "shell/compactmode.h"
#include "shell/compactpopup.h"
#include <QPainter>
#include <QSettings>
#include <QPixmap>

#include "shell/skinwindow.h"
#include "shell/statbrowsercompact.h"
#include "shell/statpanelwidget.h"
#include "shell/browsehost.h"
#include "skin/compactlayout.h"

using namespace fugue::shell;
using fugue::skin::ButtonInfo;
using fugue::skin::Rect;

namespace {
// Contrast ratio of two computed CSS colours ("rgb(r, g, b)").
double contrastOf(const QString& fg, const QString& bg) {
    auto lum = [](const QString& s) {
        const QStringList n = s.section(QLatin1Char('('), 1).section(QLatin1Char(')'), 0, 0).split(QLatin1Char(','));
        auto ch = [](double v) { v /= 255; return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch(n.value(0).toDouble()) + 0.7152 * ch(n.value(1).toDouble()) + 0.0722 * ch(n.value(2).toDouble());
    };
    const double a = lum(fg), b = lum(bg);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}
ButtonInfo button(const char* window, int x0, int y0, int x1, int y1) {
    ButtonInfo b;
    b.window = window;
    b.rect = Rect{x0, y0, x1, y1};
    b.hasText = b.hasCommand = true;
    return b;
}
// tg's top row: Changelog Rules Wiki Forum Github Report Issue, 80x24 each, 4 px apart.
std::vector<ButtonInfo> topRow() {
    std::vector<ButtonInfo> v;
    for (int i = 0; i < 6; ++i) v.push_back(button("infobuttons", 4 + i * 84, 0, 4 + i * 84 + 80, 24));
    return v;
}
// NSV's infowindow (interface/skin.dmf): Changelog..Report Issue at 16..544, y 5..25, then Donate at 574 and Discord at 607.
std::vector<ButtonInfo> nsvInfoRow() {
    const int x[6] = {16, 104, 192, 280, 368, 466}, w[6] = {88, 88, 88, 88, 88, 78};
    std::vector<ButtonInfo> v;
    for (int i = 0; i < 6; ++i) v.push_back(button("infowindow", x[i], 5, x[i] + w[i], 25));
    return v;
}
// Compact-relevant hierarchy and control geometry transcribed from the local
// /vg interface/skin.dmf: main.mainvsplit -> rpane.rpanewindow, with Text/Info
// pushboxes beside the foldable link row, native INFO above BROWSER chat.
// Only pane contents are synthetic; no live world or player data is used.
std::string vgCompactSkinFixture() {
    return R"DMF(window "main"
    elem "main"
        type = MAIN
        size = 834x375
        is-default = true
        statusbar = false
        menu = "menu"
    elem "mainvsplit"
        type = CHILD
        pos = 0,0
        size = 834x351
        anchor1 = 0,0
        anchor2 = 100,100
        left = "mapwindow"
        right = "rpane"
        splitter = 50
        is-vert = true
    elem "input"
        type = INPUT
        pos = 3,355
        size = 437x20
        anchor1 = 0,100
        anchor2 = 100,100
    elem "saybutton"
        type = BUTTON
        pos = 520,355
        size = 40x20
        anchor1 = 100,100
        anchor2 = none
        text = "Chat"
    elem "mebutton"
        type = BUTTON
        pos = 480,355
        size = 40x20
        anchor1 = 100,100
        anchor2 = none
        text = "Me"
    elem "oocbutton"
        type = BUTTON
        pos = 440,355
        size = 40x20
        anchor1 = 100,100
        anchor2 = none
        text = "OOC"
    elem "hotkey_toggle"
        type = BUTTON
        pos = 560,355
        size = 80x20
        anchor1 = 100,100
        anchor2 = none
        text = "Hotkey Toggle"
window "mapwindow"
    elem "mapwindow"
        type = MAIN
        size = 417x351
        is-pane = true
window "rpane"
    elem "rpane"
        type = MAIN
        size = 417x351
        is-pane = true
    elem "rpanewindow"
        type = CHILD
        pos = 0,30
        size = 417x321
        anchor1 = 0,0
        anchor2 = 100,100
        left = "infowindow"
        right = "outputwindow"
        splitter = 58
        is-vert = false
    elem "textb"
        type = BUTTON
        pos = 0,0
        size = 60x16
        text = "Text"
        command = "text"
        button-type = pushbox
    elem "infob"
        type = BUTTON
        pos = 64,0
        size = 60x16
        text = "Info"
        command = "info"
        button-type = pushbox
    elem "wikib"
        type = BUTTON
        pos = 127,0
        size = 60x16
        text = "Wiki"
        command = "wiki"
    elem "forumb"
        type = BUTTON
        pos = 190,0
        size = 60x16
        text = "Forum"
        command = "forum"
    elem "rulesb"
        type = BUTTON
        pos = 253,0
        size = 60x16
        text = "Rules"
        command = "rules"
    elem "changelog"
        type = BUTTON
        pos = 316,0
        size = 67x16
        text = "Changelog"
        command = "changelog"
    elem "mapb"
        type = BUTTON
        pos = 386,0
        size = 80x16
        text = "MapName"
        command = "map"
    elem "github"
        type = BUTTON
        pos = 468,0
        size = 60x16
        text = "BugReport"
        command = "report"
window "infowindow"
    elem "infowindow"
        type = MAIN
        size = 417x321
        is-pane = true
    elem "info"
        type = INFO
        pos = 0,0
        size = 417x321
        anchor1 = 0,0
        anchor2 = 100,100
window "outputwindow"
    elem "outputwindow"
        type = MAIN
        size = 417x321
        is-pane = true
    elem "browseroutput"
        type = BROWSER
        pos = 0,0
        size = 417x345
        anchor1 = 0,0
        anchor2 = 100,100
window "floatingchat"
    elem "floatingchat"
        type = MAIN
        pos = 900,900
        size = 240x180
        title = "Floating chat fixture"
        is-visible = true
    elem "chatoutput"
        type = BROWSER
        pos = 15,35
        size = 200x100
menu "menu"
    elem "client_menu"
        name = "&Client"
        command = ""
    elem
        name = "&Reconnect"
        command = ".reconnect"
        category = "&Client"
)DMF";
}
}  // namespace

class CompactTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { qputenv("FUGUE_COMPACT", "1"); }
    void cleanupTestCase() { qunsetenv("FUGUE_COMPACT"); }

    // ---- when it is on ----
    void decideRule() {
        using compact::Setting;
        using compact::decide;
        QVERIFY(decide(true, -1, Setting::Auto, QSizeF(800, 480)));   // short
        QVERIFY(decide(true, -1, Setting::Auto, QSizeF(400, 900)));   // narrow
        QVERIFY(!decide(true, -1, Setting::Auto, QSizeF(800, 600)));  // a tablet or a desktop window
        QVERIFY(decide(true, -1, Setting::Auto, QSizeF(800, 499)));
        QVERIFY(!decide(true, -1, Setting::Auto, QSizeF(800, 500)));  // the threshold itself is not compact
        QVERIFY(!decide(true, -1, Setting::Off, QSizeF(800, 400)));   // the player turned it off
        QVERIFY(!decide(false, -1, Setting::Auto, QSizeF(800, 400)));  // not offered on this build
        QVERIFY(decide(false, 1, Setting::Off, QSizeF(1200, 900)));    // FUGUE_COMPACT=1 forces it on anywhere
        QVERIFY(!decide(true, 0, Setting::Auto, QSizeF(800, 400)));    // FUGUE_COMPACT=0 forces it off
    }
    void rememberedAcrossSessions() {
        QTemporaryDir dir;
        const QString path = dir.filePath("settings.ini");
        compact::init(path);
        compact::setSetting(compact::Setting::Off);
        compact::setStatusCollapsed(true);
        compact::setStatusRestorePct(37);
        compact::init(QString());  // forget the in-memory state
        compact::setStatusCollapsed(false);
        compact::init(path);  // a new session reads the file
        QCOMPARE(compact::setting(), compact::Setting::Off);
        QVERIFY(compact::statusCollapsed());
        QCOMPARE(compact::statusRestorePct(), 37.0);
        compact::setSetting(compact::Setting::Auto);
        compact::setStatusCollapsed(false);
        compact::init(path);
        QCOMPARE(compact::setting(), compact::Setting::Auto);
        QVERIFY(!compact::statusCollapsed());
        compact::init(QString());
    }
    // The collapse state is per server (and shares settings.ini with the sign-in settings, under compact/ only).
    void statusStateIsPerServer() {
        QTemporaryDir dir;
        const QString path = dir.filePath("settings.ini");
        {
            QSettings other(path, QSettings::IniFormat);
            other.setValue("signin/user", "kept");  // somebody else's key in the same file
        }
        compact::init(path);
        compact::setServer("host-a_6000");
        QVERIFY(!compact::statusCollapsed());  // a server never seen: shown, half and half
        QCOMPARE(compact::statusRestorePct(), 50.0);
        compact::setStatusCollapsed(true);
        compact::setStatusRestorePct(30);
        compact::setServer("host-b_6001");
        QVERIFY(!compact::statusCollapsed());  // the other server is unaffected
        QCOMPARE(compact::statusRestorePct(), 50.0);
        compact::setStatusRestorePct(70);
        compact::init(path);  // a new session
        compact::setServer("host-a_6000");
        QVERIFY(compact::statusCollapsed());
        QCOMPARE(compact::statusRestorePct(), 30.0);
        compact::setServer("host-b_6001");
        QVERIFY(!compact::statusCollapsed());
        QCOMPARE(compact::statusRestorePct(), 70.0);
        QCOMPARE(QSettings(path, QSettings::IniFormat).value("signin/user").toString(), QString("kept"));
        compact::init(QString());
        compact::setServer(QString());
    }

    // ---- buttons -> one menu ----
    void sixButtonRowFoldsToOneGroup() {
        const auto buttons = topRow();
        const auto rows = fugue::skin::foldableRows(buttons, {});
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows[0], (std::vector<int>{0, 1, 2, 3, 4, 5}));
        const Rect u = fugue::skin::unionOf(buttons, rows[0]);
        QCOMPARE(u.x0, 4);
        QCOMPARE(u.x1, 4 + 5 * 84 + 80);
    }
    void rowRuleKeepsWhatIsNotARowOfThree() {
        auto b = topRow();
        b.resize(2);  // two buttons: not folded
        QVERIFY(fugue::skin::foldableRows(b, {}).empty());
        b = topRow();
        b[2].plain = false;  // a toggle breaks the row: 0-1 and 3-5 remain, and only the second is three
        auto rows = fugue::skin::foldableRows(b, {});
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows[0], (std::vector<int>{3, 4, 5}));
        b = topRow();
        b[1].hasCommand = false;  // nothing to run
        b[4].hasText = false;     // icon only
        QVERIFY(fugue::skin::foldableRows(b, {}).empty());
        b = topRow();
        b[3].rect.y1 = 90;  // too tall to be a link button: 0-2 are three and fold, 4-5 are two and stay
        rows = fugue::skin::foldableRows(b, {});
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows[0], (std::vector<int>{0, 1, 2}));
    }
    void aGapEndsARow() {
        auto b = topRow();
        for (int i = 3; i < 6; ++i) {
            b[i].rect.x0 += 200;
            b[i].rect.x1 += 200;
        }
        const auto rows = fugue::skin::foldableRows(b, {});
        QCOMPARE(rows.size(), size_t(2));  // two separate rows of three
    }
    void aRowBesideTheChatBarIsKept() {
        std::vector<ButtonInfo> b{button("input", 300, 0, 360, 24), button("input", 364, 0, 424, 24),
                                  button("input", 428, 0, 488, 24)};
        ButtonInfo in;
        in.window = "input";
        in.rect = Rect{0, 0, 296, 24};
        QVERIFY(fugue::skin::foldableRows(b, {in}).empty());  // Say / Hotkeys beside the bar are things to tap
        in.window = "elsewhere";  // another pane, but the same screen row: still beside the bar
        QVERIFY(fugue::skin::foldableRows(b, {in}).empty());
        in.rect = Rect{0, 40, 296, 64};  // another row altogether
        QCOMPARE(fugue::skin::foldableRows(b, {in}).size(), size_t(1));
    }
    // Icon-only buttons (an image, no text: NSV's Discord and Donate) beside a folded row join its menu instead of staying
    // blank. Their limit is larger than a text button's, and a second icon may chain through the first.
    void iconOnlyButtonsJoinTheRowBesideThem() {
        auto b = nsvInfoRow();  // 16..544, y 5..25
        ButtonInfo donate = button("infowindow", 574, 5, 594, 25);  // 30 px from the row
        donate.hasText = false;
        donate.iconOnly = true;
        ButtonInfo discord = button("infowindow", 607, 5, 627, 25);  // 63 px from the row: beyond kRowGap, within the icon limit
        discord.hasText = false;
        discord.iconOnly = true;
        ButtonInfo other = button("elsewhere", 574, 5, 594, 25);  // another window: never joined
        other.hasText = false;
        other.iconOnly = true;
        ButtonInfo below = button("infowindow", 574, 60, 594, 80);  // another screen row
        below.hasText = false;
        below.iconOnly = true;
        ButtonInfo far = button("infowindow", 1200, 5, 1220, 25);  // a gear/zoom icon far to the right on the same band: stays
        far.hasText = false;
        far.iconOnly = true;
        b.push_back(donate);
        b.push_back(discord);
        b.push_back(other);
        b.push_back(below);
        b.push_back(far);
        const auto rows = fugue::skin::foldableRows(b, {});
        QCOMPARE(rows.size(), size_t(1));  // the icon-only buttons are not part of the text row
        auto joins = fugue::skin::iconJoins(b, rows);
        QCOMPARE(joins.size(), size_t(2));  // not the other window, the other screen row, or the far one
        QCOMPARE(joins[0].first, 6);        // Donate first (nearest), then Discord
        QCOMPARE(joins[1].first, 7);
        QVERIFY(fugue::skin::iconJoins(b, {}).empty());  // no row beside it: it stays as drawn
        // The live NSV infowindow at phone width: the row is squeezed (328..551), so Discord (624) is 73 px out, 13 px
        // past Donate (603): it still joins, through Donate.
        auto live = std::vector<ButtonInfo>{button("infowindow", 328, 5, 364, 25), button("infowindow", 364, 5, 404, 25),
                                           button("infowindow", 404, 5, 439, 25), button("infowindow", 439, 5, 475, 25),
                                           button("infowindow", 475, 5, 515, 25), button("infowindow", 525, 5, 551, 25)};
        ButtonInfo liveDonate = button("infowindow", 603, 5, 623, 25), liveDiscord = button("infowindow", 624, 5, 644, 25);
        for (auto* p : {&liveDonate, &liveDiscord}) {
            p->hasText = false;
            p->iconOnly = true;
            live.push_back(*p);
        }
        const auto liveRows = fugue::skin::foldableRows(live, {});
        QCOMPARE(liveRows.size(), size_t(1));
        QCOMPARE(fugue::skin::iconJoins(live, liveRows).size(), size_t(2));
        // A toolbar: eight icons 32 px wide, 4 px apart, after the row. Packed together like that, none of it joins.
        auto tb = nsvInfoRow();
        for (int i = 0; i < 8; ++i) {
            ButtonInfo ic = button("infowindow", 560 + i * 36, 5, 592 + i * 36, 25);
            ic.hasText = false;
            ic.iconOnly = true;
            tb.push_back(ic);
        }
        const auto tbRows = fugue::skin::foldableRows(tb, {});
        QCOMPARE(tbRows.size(), size_t(1));
        QVERIFY(fugue::skin::iconJoins(tb, tbRows).empty());
    }
    void twoRowsInOneWindow() {
        auto b = topRow();
        for (int i = 0; i < 3; ++i) b.push_back(button("infobuttons", 4 + i * 84, 40, 4 + i * 84 + 80, 64));
        const auto rows = fugue::skin::foldableRows(b, {});
        QCOMPARE(rows.size(), size_t(2));
    }

    // ---- the status / chat divider ----
    void statusSplitterFindsTheStatusChatDivider() {
        // tg: statbrowser above, chat below (a horizontal bar).
        fugue::skin::Splitter sp;
        sp.path = "rpane.split";
        sp.vert = false;
        sp.box = Rect{400, 0, 800, 600};
        sp.rect = Rect{400, 200, 800, 204};
        const std::vector<fugue::skin::PaneControl> tg{{Rect{400, 0, 800, 200}, "BROWSER", "statbrowser", ""},
                                                        {Rect{400, 204, 800, 600}, "OUTPUT", "output", ""}};
        auto found = fugue::skin::statusSplitter({sp}, tg);
        QVERIFY(found.found);
        QCOMPARE(found.path, std::string("rpane.split"));
        QVERIFY(found.firstIsStatus);
        QCOMPARE(fugue::skin::collapsedPct(found), 0.0);
        const std::vector<fugue::skin::PaneControl> browserPair{
            {Rect{400, 0, 800, 200}, "BROWSER", "status-window", ""},
            {Rect{400, 204, 800, 600}, "BROWSER", "chat-window", ""}};
        found = fugue::skin::statusSplitter({sp}, browserPair);
        QVERIFY(found.found);
        const Rect chat = fugue::skin::reserveStatusRestoreRow(Rect{400, 0, 800, 600});
        QCOMPARE(chat, (Rect{400, fugue::skin::kStatusRestoreRow, 800, 600}));
        QCOMPARE(fugue::skin::reserveStatusRestoreRow(Rect{400, 0, 800, 30}), (Rect{400, 30, 800, 30}));
        QCOMPARE(fugue::skin::reserveStatusRestoreRow(Rect{400, 0, 800, 600}, 0), (Rect{400, 0, 800, 600}));
        // vg: the INFO control below the chat, side by side as a vertical bar.
        sp.vert = true;
        sp.rect = Rect{500, 0, 504, 600};
        sp.box = Rect{400, 0, 800, 600};
        const std::vector<fugue::skin::PaneControl> vg{{Rect{400, 0, 500, 600}, "OUTPUT", "output", ""},
                                                        {Rect{504, 0, 800, 600}, "INFO", "info", ""}};
        found = fugue::skin::statusSplitter({sp}, vg);
        QVERIFY(found.found);
        QVERIFY(!found.firstIsStatus);
        QCOMPARE(fugue::skin::collapsedPct(found), 100.0);
        // a divider between a map and anything else, or with no chat, is not it
        const std::vector<fugue::skin::PaneControl> none{{Rect{400, 0, 500, 600}, "MAP", "map", ""},
                                                          {Rect{504, 0, 800, 600}, "INFO", "info", ""}};
        QVERIFY(!fugue::skin::statusSplitter({sp}, none).found);
        sp.top = "popup";
        QVERIFY(!fugue::skin::statusSplitter({sp}, vg).found);  // a floating window's splitter is never touched
    }

    void mapAutoFitTargetsSceneAspectAndPreservesChatMinimum() {
        using namespace fugue::skin;
        Splitter sp;
        sp.path = "main.split";
        sp.vert = true;
        sp.box = Rect{0, 0, 1000, 600};
        sp.rect = Rect{498, 0, 502, 600};
        const std::vector<PaneControl> controls{
            {Rect{0, 0, 498, 600}, "MAP", "mainwindow.map", ""},
            {Rect{502, 0, 1000, 600}, "BROWSER", "rpane.chat", ""}};
        const auto found = mapChatSplitter({sp}, controls, "mainwindow.map");
        QVERIFY(found.found);
        QVERIFY(found.mapFirst);
        QCOMPARE(found.path, std::string("main.split"));
        const auto pct = mapFitSplitterPercent(found, 1.0, 600);
        QVERIFY(pct.has_value());
        // 600 px map width in the 996 px pane extent, leaving the rest for chat.
        QVERIFY(std::abs(*pct - 100.0 * 600.0 / 996.0) < 0.01);

        auto mapSecond = found;
        mapSecond.mapFirst = false;
        const auto reverse = mapFitSplitterPercent(mapSecond, 1.0, 600);
        QVERIFY(reverse.has_value());
        QVERIFY(std::abs(*reverse - (100.0 - *pct)) < 0.01);

        auto constrained = mapFitSplitterPercent(found, 2.0, 600, 120, 180);
        QVERIFY(constrained.has_value());
        // The map cannot consume the space reserved for a usable chat pane.
        QVERIFY(std::abs(*constrained - 100.0 * (996 - 180) / 996.0) < 0.01);
        QVERIFY(mapFitSplitterPercent(found, 1.0, 300, 180, 180).has_value());
        const auto resized = mapFitSplitterPercent(found, 1.0, 300);
        QVERIFY(resized.has_value());
        QVERIFY(std::abs(*resized - 100.0 * 300.0 / 996.0) < 0.01);
        auto portrait = found;
        portrait.box = Rect{0, 0, 600, 1000};
        const auto rotated = mapFitSplitterPercent(portrait, 1.0, 1000);
        QVERIFY(rotated.has_value());
        // A portrait-sized window cannot provide the full 1000 px square-map width;
        // keep both panes usable and let normal letterboxing handle the remainder.
        QVERIFY(std::abs(*rotated - 100.0 * (596 - 120) / 596.0) < 0.01);
        auto tooNarrow = found;
        tooNarrow.box = Rect{0, 0, 240, 600};
        QVERIFY(!mapFitSplitterPercent(tooNarrow, 1.0, 600).has_value());
        QVERIFY(!mapFitSplitterPercent(found, 0.0, 600).has_value());
        QVERIFY(!mapFitSplitterPercent(found, 1.0, 0).has_value());
    }

    void failedSkinLoadPreservesManualOverrideUntilSuccessfulLoad() {
        fugue::skin::MapAutoFitState state;
        QVERIFY(state.enabled(true));
        QVERIFY(!state.enabled(false));
        state.userDragged();
        QVERIFY(!state.enabled(true));
        QVERIFY(!state.enabled(false));
        state.skinLoadResult(false);  // failed reload keeps the existing connection's override
        QVERIFY(!state.enabled(true));
        state.skinLoadResult(true);
        QVERIFY(state.enabled(true));
    }

    // ---- the native stat panel ----
    void nativeStatTabsBecomeADropdown() {
        StatPanelWidget panel;
        panel.resize(300, 300);
        StatView v;
        v.tabs = QStringList{"Status", "Debug", "MC", "Tickets"};
        v.selected = 1;
        panel.setView(v);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(panel.tabBar()->isVisible());  // off by default: the strip as before
        QVERIFY(!panel.tabButton()->isVisible());
        panel.setCompact(true);
        QVERIFY(!panel.tabBar()->isVisible());
        QVERIFY(panel.tabButton()->isVisible());
        QVERIFY(panel.tabButton()->text().startsWith("Debug"));
        QSignalSpy requested(&panel, &StatPanelWidget::tabRequested);
        panel.tabButton()->click();
        auto* popup = panel.window()->findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        auto* list = popup->findChild<QListWidget*>();
        QVERIFY(list);
        QCOMPARE(list->count(), 4);
        QVERIFY(list->item(1)->font().bold());  // the current tab is highlighted
        QVERIFY(list->visualItemRect(list->item(0)).height() >= 48);  // thumb height
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(3)).center());
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.first().first().toInt(), 3);  // the server is asked for that tab, as the strip does
        // picking the current tab asks for nothing
        panel.tabButton()->click();
        popup = panel.window()->findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        list = popup->findChild<QListWidget*>();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QCOMPARE(requested.count(), 1);
        // the label follows the model
        v.selected = 3;
        panel.setView(v);
        QVERIFY(panel.tabButton()->text().startsWith("Tickets"));
        panel.setCompact(false);
        QVERIFY(panel.tabBar()->isVisible());
        QVERIFY(!panel.tabButton()->isVisible());
    }

    // ---- a stat browser page ----
#if FUGUE_HTML_WEBENGINE
    static QVariant eval(BrowserPane* p, const QString& js) {
        struct R {
            QVariant v;
            bool done = false;
        };
        auto r = std::make_shared<R>();
        p->page()->runJavaScript(js, [r](const QVariant& v) {
            r->v = v;
            r->done = true;
        });
        if (!QTest::qWaitFor([&] { return r->done; }, 8000)) QTest::qFail("javascript timed out", __FILE__, __LINE__);
        return r->v;
    }
    // A tg-style statbrowser: #menu holds div.button > a tabs; the page's own handler marks the tab active.
    static QString statbrowserHtml() {
        return R"(<html><body style="margin:0;background:#222;color:#ddd"><div id="menu"></div><div id="statcontent">stat</div>
<script>
var menu=document.getElementById('menu'); window.picked=[];
function tab_change(name){ window.picked.push(name);
  var bs=menu.children; for(var i=0;i<bs.length;i++) bs[i].className='button'+(bs[i].firstChild.id===name?' active':''); }
window.addTab=function(name){ var B=document.createElement('div'),A=document.createElement('a'); A.textContent=name;A.id=name;
  B.className='button'; B.addEventListener('click',function(){tab_change(name)}); B.appendChild(A); menu.appendChild(B); };
window.removeTab=function(name){ var e=document.getElementById(name); if(e) menu.removeChild(e.parentNode); };
['Status','Debug','MC','Tickets'].forEach(addTab); tab_change('Status');
</script></body></html>)";
    }
    BrowserPane* loadPage(QWidget* parent, const QString& html) {
        auto* pane = new BrowserPane(parent);
        pane->setGeometry(0, 0, 360, 300);
        QSignalSpy loaded(pane, &QWebEngineView::loadFinished);
        pane->showHtml(html);
        pane->show();
        if (!QTest::qWaitFor([&] { return !loaded.isEmpty(); }, 15000)) QTest::qFail("page did not load", __FILE__, __LINE__);
        return pane;
    }
    // The page script has run its last probe: what it left alone it will leave alone, so an absence checked after this
    // is not one that only passes because the script had not looked yet.
    static void waitProbed(BrowserPane* pane) {
        if (!QTest::qWaitFor([&] { return eval(pane, "window.__fugueCompactStats && window.__fugueCompactStats().probed").toBool(); }, 15000))
            QTest::qFail("the page script never finished probing", __FILE__, __LINE__);
    }
    void statbrowserTabsCollapseIntoADropdown() {
        QWidget host;
        host.resize(380, 320);
        host.show();
        auto* pane = loadPage(&host, statbrowserHtml());
        QVERIFY(!statTabsCompactScript(true).isEmpty());  // on offer: FUGUE_COMPACT is set
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "Math.round(document.getElementById('fugue-compact-tabs').getBoundingClientRect().height)").toInt(),
                 fugue::skin::kStatusRestoreRow);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('menu')).display").toString(), QString("none"));
        QVERIFY(eval(pane, "document.querySelector('#fugue-compact-tabs button').textContent").toString().startsWith("Status"));
        // open the list: one row per tab, the current one highlighted; pick "MC" through the page's own handler
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 4);
        eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).find(function(r){return r.textContent==='MC'}).click()");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "window.picked[window.picked.length-1]").toString(), QString("MC"), 4000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "document.querySelector('#fugue-compact-tabs button').textContent").toString().startsWith("MC"), 4000);
        // tabs added and removed at runtime follow, in the label and in the list
        eval(pane, "addTab('Admin')");
        eval(pane, "removeTab('Debug')");
        QTest::qWait(200);
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        const QString rows = eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).map(function(r){return r.textContent}).join(',')").toString();
        QCOMPARE(rows, QString("Status,MC,Tickets,Admin"));
        eval(pane, "document.getElementById('fugue-compact-list').click()");  // close
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-list')").toBool());
        // Escape closes the list too
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QVERIFY(eval(pane, "!!document.getElementById('fugue-compact-list')").toBool());
        eval(pane, "document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))");
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-list')").toBool());
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QVERIFY(eval(pane, "window.__fugueCompactClose()").toBool());  // the host's Back key
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-list')").toBool());
        // switching it off puts the page's own strip back
        eval(pane, "window.__fugueCompactTabs(false)");
        QTRY_VERIFY_WITH_TIMEOUT(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 4000);
        QVERIFY(eval(pane, "getComputedStyle(document.getElementById('menu')).display").toString() != "none");
        delete pane;
    }
    // The status toggle beside the dropdown: shown only when the host offers it, and it asks the host through the page bridge.
    void statbrowserStatusToggleAsksTheHost() {
        QWidget host;
        host.resize(380, 320);
        host.show();
        auto* pane = loadPage(&host, statbrowserHtml());
        eval(pane, "window.posted=[]; window.cef_to_byond=function(u){window.posted.push(u)}");
        eval(pane, statTabsCompactScript(true, false));  // the window found no status split: no toggle
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("none"));
        eval(pane, "window.__fugueCompactStatus(true)");  // found one
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("block"));
        eval(pane, "document.getElementById('fugue-compact-status-toggle').click()");
        QCOMPARE(eval(pane, "window.posted.filter(function(u){return u.indexOf('op=diag')<0}).join('|')").toString(), QString("byond://__fugue_compact?op=toggle-status"));  // the one-time diag is not an op
        eval(pane, "window.__fugueCompactStatus(false)");
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("none"));
        // the page tells the host when its tab list is open (Android Back closes it first) and when it is closed
        eval(pane, "window.posted=[]; document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "window.posted.join('|')").toString(), QString("byond://__fugue_compact?op=list-open"));
        QVERIFY(eval(pane, "window.__fugueCompactClose()").toBool());
        QCOMPARE(eval(pane, "window.posted.join('|')").toString(),
                 QString("byond://__fugue_compact?op=list-open|byond://__fugue_compact?op=list-closed"));
        QVERIFY(!eval(pane, "window.__fugueCompactClose()").toBool());  // nothing open: nothing to consume Back
        delete pane;
    }
    // A tg-style statbrowser with nine tabs (synthetic markup): links in one strip, one active.
    void aNineTabStatbrowserIsDetected() {
        QWidget host;
        host.resize(380, 320);
        host.show();
        auto* pane = loadPage(&host, R"(<html><body style="margin:0"><div id="menu" class="menu"></div><div id="statcontent"></div>
<script>
var names=['Status','Faction','Admin','Ghost','IC','Mentor','Object','OOC','Preferences']; window.picked=[];
function tab_change(n){ window.picked.push(n); var as=document.querySelectorAll('#menu a'); for(var i=0;i<as.length;i++) as[i].className='button'+(as[i].id===n?' active':''); }
names.forEach(function(n){ var a=document.createElement('a'); a.href='#'; a.id=n; a.textContent=n; a.className='button';
  a.addEventListener('click',function(e){ e.preventDefault(); tab_change(n); }); document.getElementById('menu').appendChild(a); });
tab_change('Status');
</script></body></html>)");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 9);
        eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).find(function(r){return r.textContent==='Preferences'}).click()");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "window.picked[window.picked.length-1]").toString(), QString("Preferences"), 4000);
        delete pane;
    }
    void aPageWithNoTabStripIsLeftAlone() {
        QWidget host;
        host.resize(380, 320);
        host.show();
        // Three links in a paragraph of prose and a two-tab strip: neither is a tab container.
        auto* pane = loadPage(&host, "<html><body><p>Read <a href=#>one</a>, <a href=#>two</a> and <a href=#>three</a> now.</p>"
                                     "<div id=nav><span class=t>Alpha</span><span class=t>Beta</span></div>"
                                     "<ul><li>this is a long list item that is not a short label at all</li><li>another long list item here, not a tab</li><li>and a third one that is far too long for a tab</li></ul></body></html>");
        eval(pane, statTabsCompactScript(true));
        waitProbed(pane);
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool());
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('nav')).display").toString(), QString("block"));
        delete pane;
    }
    // Pages that are not a statbrowser stay byte-identical: no marker, no transform, whatever their shape.
    void checkLeftAlone(const QString& html) {
        QWidget host;
        host.resize(380, 320);
        host.show();
        auto* pane = loadPage(&host, html);
        const QString before = eval(pane, "document.documentElement.outerHTML").toString();
        eval(pane, statTabsCompactScript(true));
        waitProbed(pane);
        QCOMPARE(eval(pane, "document.documentElement.outerHTML").toString(), before);
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool());
        delete pane;
    }
    // A statbrowser whose tabs are wrapped in rows inside #menu, and no #statcontent: #menu alone with >= 3 .button tabs marks it.
    void aWrappedStripInMenuIsDetected() {
        QWidget host;
        host.resize(380, 320);
        host.show();
        auto* pane = loadPage(&host, R"(<html><body style="margin:0"><div id="menu"><div class="row"><a class="button" id="Status">Status</a><a class="button" id="Faction">Faction</a><a class="button" id="Admin">Admin</a></div>
<div class="row"><a class="button" id="OOC">OOC</a><a class="button" id="Preferences">Preferences</a></div></div><div>rows</div>
<script>window.picked=[]; document.querySelectorAll('#menu a').forEach(function(a){ a.addEventListener('click',function(){ window.picked.push(a.id); }); });</script></body></html>)");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('menu')).display").toString(), QString("none"));  // the whole #menu goes
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 5);
        eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).find(function(r){return r.textContent==='Preferences'}).click()");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "window.picked[window.picked.length-1]").toString(), QString("Preferences"), 4000);
        eval(pane, "window.__fugueCompactTabs(false)");
        QTRY_VERIFY_WITH_TIMEOUT(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 4000);
        QVERIFY(eval(pane, "getComputedStyle(document.getElementById('menu')).display").toString() != "none");
        delete pane;
    }
    void aManualsPageWithAMenuListIsLeftAlone() {
        // vg's manuals: <ul id="menu"> of plain links, no .button tabs
        checkLeftAlone("<html><body><h1>A Crash Course</h1><ul id=\"menu\"><li><a href=\"#c0\">Preamble</a></li><li><a href=\"#c1\">Chapter 1</a></li>"
                       "<li><a href=\"#c2\">Chapter 2</a></li><li><a href=\"#c3\">Chapter 3</a></li></ul><h3 id=\"c0\">Preamble</h3><p>text</p></body></html>");
        // a game's own <div id="menu" class="overlay"> with no tabs
        checkLeftAlone("<html><body><canvas></canvas><div id=\"menu\" class=\"overlay\"></div></body></html>");
    }
    // The tgui chat panel of NSV / Bee, with the classes its real page has (from the recorded tgui-panel bundle): the Stat
    // strip in .StatTabBackground, a thin drag handle (a Divider and its number input) and the chat Stack with its Tabs.
    static QString tguiPanelHtml() {
        return R"(<!doctype html><html><body style="margin:0;height:100vh"><div id="react-root" style="height:100vh"><div class="theme-light" style="height:100%"><div class="Layout Window" style="height:100%"><div style="height:100%">
<div class="Stack Stack--vertical" id="statstack" style="height:60%"><div class="Flex__item"><div class="StatTabBackground"><div class="Section"><div class="Section__rest"><div class="Section__content" id="tabs"></div></div></div></div></div><div><div class="StatBackground">rows</div></div></div>
<div id="drag" style="height:10px"><div class="color-bg-grey"><div class="Divider Divider--horizontal"></div><input class="NumberInput__input"></div></div>
<div class="Stack Stack--vertical" id="chatstack" style="height:40%"><div class="Stack__item Flex__item"><div class="Section"><div class="Section__rest"><div class="Section__content"><div class="Stack Stack--horizontal"><div class="Stack__item Flex__item"><div class="Flex"><div class="Flex__item"><div class="Tabs Tabs--horizontal"><div class="Tab Tabs__Tab Tab--selected" id="chattab">Main<div class="Chat__badge">3</div></div><div class="Tab Tabs__Tab" id="chattab2">OOC</div></div></div><div class="Flex__item"><div class="Button Button--color--transparent" id="chatadd"><div class="Button__content">+</div></div></div></div></div><div class="Stack__item Flex__item" id="chatping"><div class="Button Button--color--grey"><div class="Button__content">P</div></div></div><div class="Stack__item Flex__item" id="chatmusic"><div class="Button Button--color--grey"><div class="Button__content">M</div></div></div><div class="Stack__item Flex__item" id="chatsettings"><div class="Button Button--color--default"><div class="Button__content">S</div></div></div></div></div></div></div></div><div class="Stack__item Flex__item"><div class="Section Section--fill Section--fitted">chat lines</div></div></div>
</div></div></div>
<script>window.picked=[]; var host=document.getElementById('tabs');
function mk(n){ var b=document.createElement('div'); b.className='Button Button--hasContent Button--color--transparent'+(n==='Status'?' Button--selected':''); var i=document.createElement('div'); i.className='Button__content'; i.textContent=n; b.appendChild(i);
  b.addEventListener('click',function(){ window.picked.push(n); Array.from(host.children).forEach(function(c){ c.className='Button Button--hasContent Button--color--transparent'+(c===b?' Button--selected':''); }); }); host.appendChild(b); }
['Status','Faction','Admin','Ghost','IC','Mentor','Object','OOC','Preferences'].forEach(mk);</script></body></html>)";
    }
    void theTguiPanelStatStripIsFoldedWithoutTouchingTheReactTree() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "window.posted=[]; window.cef_to_byond=function(u){window.posted.push(u)}");
        const QString before = eval(pane, "document.getElementById('react-root').outerHTML.replace(/ style=\"[^\"]*\"/g,'')").toString();
        const int statTopBefore = eval(pane, "Math.round(document.querySelector('.StatBackground').getBoundingClientRect().top)").toInt();
        eval(pane, statTabsCompactScript(true, false, false));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        // the bar is outside every React node, over the strip's one reserved row; the tree differs only by marks and styles
        QVERIFY(eval(pane, "document.querySelector('body > #fugue-compact-tabs') !== null").toBool());
        QCOMPARE(eval(pane, "document.getElementById('react-root').outerHTML.replace(/ data-fugue-stat=\"[a-z]+\"/g,'').replace(/ style=\"[^\"]*\"/g,'')").toString(), before);
        QVERIFY(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor.startsWith('rgb(')").toBool());  // opaque
        QCOMPARE(eval(pane, "Math.round(document.getElementById('fugue-compact-tabs').getBoundingClientRect().top)").toInt(), 0);  // over the strip
        // its space is collapsed to the one bar row: no tab rows are kept, and the stat content moves up under the bar
        QCOMPARE(eval(pane, "document.querySelector('.StatTabBackground').offsetHeight").toInt(), 46);
        QCOMPARE(eval(pane, "getComputedStyle(document.querySelector('.StatTabBackground .Section')).display").toString(), QString("none"));
        const int statTopAfter = eval(pane, "Math.round(document.querySelector('.StatBackground').getBoundingClientRect().top)").toInt();
        QVERIFY(statTopAfter < statTopBefore);
        QVERIFY(statTopAfter >= eval(pane, "Math.round(document.querySelector('.StatTabBackground').getBoundingClientRect().bottom)").toInt());
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]').id").toString(), QString("statstack"));  // the outer Stack, not an inner one
        // the one-time diagnostic for Logs -> Copy: classes only, and it says the strip was matched and the stack found
        QVERIFY(eval(pane, "window.posted.some(function(u){return u.indexOf('op=diag')>=0 && u.indexOf('StatTabBackground')>=0 && u.indexOf('stack%3D1')>=0})").toBool());
        QVERIFY(eval(pane, "document.querySelector('#fugue-compact-tabs button').textContent").toString().startsWith("Status"));
        // a pick clicks the page's own button
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 9);
        eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).find(function(r){return r.textContent==='OOC'}).click()");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "window.picked[window.picked.length-1]").toString(), QString("OOC"), 4000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "document.querySelector('#fugue-compact-tabs button').textContent").toString().startsWith("OOC"), 4000);
        // hide the stat part: the chat takes the whole pane; the page tells the host; a restore button is shown. The
        // collapse holds without the stylesheet: inline styles set through CSSOM.
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("block"));
        eval(pane, "document.getElementById('fugue-compact-style').remove(); document.getElementById('fugue-compact-status-toggle').click()");
        QCOMPARE(eval(pane, "window.posted.filter(function(u){return u.indexOf('op=diag')<0}).pop()").toString(), QString("byond://__fugue_compact?op=panel-collapsed"));  // the diag is not an op
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]').offsetHeight").toInt(), 46);  // the row stays, the stat content is clipped
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]').style.overflow").toString(), QString("hidden"));
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('chatstack')).height").toString(), QString("374px"));  // 420 - 46
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-stat-show')).display").toString(), QString("block"));
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).display").toString(), QString("flex"));  // the row is never an overlay over chat
        QCOMPARE(eval(pane, "getComputedStyle(document.querySelector('#fugue-compact-tabs button')).display").toString(), QString("none"));
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("none"));
        eval(pane, "document.getElementById('fugue-compact-stat-show').click()");
        QCOMPARE(eval(pane, "window.posted.filter(function(u){return u.indexOf('op=diag')<0}).pop()").toString(), QString("byond://__fugue_compact?op=panel-shown"));
        QVERIFY(eval(pane, "document.querySelector('[data-fugue-stat=stack]').offsetHeight").toInt() > 46);  // restored
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-stat-show')).display").toString(), QString("none"));
        // off: the page is as it was (after picking Status again, the tab the page started on)
        eval(pane, "document.querySelector('#tabs .Button').click()");
        eval(pane, "window.__fugueCompactTabs(false)");
        QTRY_VERIFY_WITH_TIMEOUT(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 4000);
        QCOMPARE(eval(pane, "document.getElementById('react-root').outerHTML.replace(/ style=\"[^\"]*\"/g,'')").toString(), before);
        delete pane;
    }
    // A real recorded tgui page (FUGUE_PANEL_HTML, never part of the repository) with synthetic stat data: the strip keeps
    // one bar row only and the stat content moves up under it. Saves 8-real-panel-folded.png when FUGUE_SHOT_DIR is set.
    void realPanelScreenshot() {
        const QString path = qEnvironmentVariable("FUGUE_PANEL_HTML");
        if (path.isEmpty()) QSKIP("FUGUE_PANEL_HTML not set");
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QWidget host;
        host.resize(412, 340);
        host.show();
        auto* pane = loadPage(&host, QString::fromUtf8(f.readAll()));
        pane->setGeometry(0, 0, 412, 340);
        QTest::qWait(1200);
        eval(pane, "window.update(JSON.stringify({type:'update', payload:{config:{title:'',status:2,interface:'tgui-panel',window:{key:'[0x1]-main',size:null,fancy:1,locked:4},client:{},user:{},revision:'',build:'',version:0,byond_version:516,byond_build:0,webview_version:''}, stat:[]}}))");
        QTest::qWait(200);
        eval(pane, "window.update(JSON.stringify({type:'stat/setStatTabs', payload:['Status','Faction','Admin','Ghost','IC','Mentor','Object','OOC','Preferences']}))");
        eval(pane, "window.update(JSON.stringify({type:'stat/setPanelInfomation', payload:{'Synthetic line':{type:0,text:'Synthetic stat text'}}}))");
        QTest::qWait(300);
        // the text is drawn by the non-Status tab path; pick OOC (synthetic)
        eval(pane, "Array.from(document.querySelectorAll('.StatTabBackground .Button')).find(function(b){return b.textContent==='OOC'}).click()");
        QTest::qWait(200);
        eval(pane, "window.posted=[]; window.cef_to_byond=function(u){window.posted.push(u)}");
        const int statTopBefore = eval(pane, "Math.round(document.querySelector('.StatBackground').getBoundingClientRect().top)").toInt();
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QTest::qWait(500);
        QCOMPARE(eval(pane, "document.querySelector('.StatTabBackground').offsetHeight").toInt(), 46);
        const int statTopAfter = eval(pane, "Math.round(document.querySelector('.StatBackground').getBoundingClientRect().top)").toInt();
        QVERIFY(statTopAfter < statTopBefore);
        QVERIFY(statTopAfter >= eval(pane, "Math.round(document.querySelector('.StatTabBackground').getBoundingClientRect().bottom)").toInt());
        const QString dir = qEnvironmentVariable("FUGUE_SHOT_DIR");
        if (!dir.isEmpty()) QVERIFY(pane->grab().save(QDir(dir).filePath("9-row-expanded.png")));
        // the up arrow really clips the stat part on the real structure, and Status brings it back
        eval(pane, "document.getElementById('fugue-compact-status-toggle').click()");
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]').offsetHeight").toInt(), 46);
        if (!dir.isEmpty()) QVERIFY(pane->grab().save(QDir(dir).filePath("9-row-collapsed.png")));
        eval(pane, "document.getElementById('fugue-compact-stat-show').click()");
        QVERIFY(eval(pane, "document.querySelector('[data-fugue-stat=stack]').offsetHeight").toInt() > 46);
        // dark colours for the dark screenshots (the recorded bundle only carries the light theme's CSS)
        eval(pane, "document.getElementById('react-root').querySelectorAll('*').forEach(function(e){ e.style.background='#1b1b1b'; e.style.color='#ddd'; }); var sel=document.querySelector('.StatTabBackground .Button--selected'); if (sel) { sel.style.background='#3b6ea5'; sel.style.color='#fff'; }");
        QTest::qWait(700);
        if (!dir.isEmpty()) QVERIFY(pane->grab().save(QDir(dir).filePath("9-row-expanded-dark.png")));
        eval(pane, "document.getElementById('fugue-compact-status-toggle').click()");
        QTest::qWait(300);
        if (!dir.isEmpty()) QVERIFY(pane->grab().save(QDir(dir).filePath("9-row-collapsed-dark.png")));
        delete pane;
    }
    // The page's theme class is not part of the rule: another theme (or none) hides the strip the same way.
    void anotherThemeIsHandledTheSameWay() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        QString html = tguiPanelHtml();
        html.replace("theme-light", "theme-dark");
        auto* pane = loadPage(&host, html);
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "document.querySelector('.StatTabBackground').offsetHeight").toInt(), 46);
        QCOMPARE(eval(pane, "getComputedStyle(document.querySelector('.StatTabBackground .Section')).display").toString(), QString("none"));
        delete pane;
    }
    // The page may drop the injected style element: it comes back, and the strip stays hidden meanwhile (inline styles).
    void theStyleIsRecreatedIfThePageRemovesIt() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        eval(pane, "document.getElementById('fugue-compact-style').remove()");
        QCOMPARE(eval(pane, "getComputedStyle(document.querySelector('.StatTabBackground .Section')).display").toString(), QString("none"));  // inline, not the sheet
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-style')").toBool(), 4000);
        delete pane;
    }
    // The shared row: both dropdowns side by side, the chat's tabs hidden but switched from its dropdown, its buttons kept.
    void theSharedRowHoldsBothDropdowns() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "window.chatPicked=[]; ['chattab','chattab2','chatadd','chatping','chatmusic','chatsettings'].forEach(function(id){ document.getElementById(id).addEventListener('click', function(){ window.chatPicked.push(id); }); });");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        // one row, about 46 px, the two dropdowns side by side and not overlapping
        QCOMPARE(eval(pane, "Math.round(document.getElementById('fugue-compact-tabs').getBoundingClientRect().height)").toInt(), 46);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).padding").toString(),
                 QString("1px"));  // NSV/Bee's shared tgui row keeps its existing inset
        const int leftRight = eval(pane, "Math.round(document.querySelector('#fugue-compact-tabs button').getBoundingClientRect().right)").toInt();
        const int chatLeft = eval(pane, "Math.round(document.getElementById('fugue-compact-chat-tabs').getBoundingClientRect().left)").toInt();
        QVERIFY(chatLeft >= leftRight);
        QCOMPARE(eval(pane, "document.getElementById('fugue-compact-chat-tabs').textContent").toString(), QString("Main (3)"));  // the active chat tab, unread count apart from its name
        // the chat's own tab row is hidden but in the DOM; its dropdown clicks them
        QCOMPARE(eval(pane, "getComputedStyle(document.querySelector('#chatstack .Tabs')).display").toString(), QString("none"));
        QCOMPARE(eval(pane, "document.querySelectorAll('#chatstack .Tabs__Tab').length").toInt(), 2);
        eval(pane, "document.getElementById('fugue-compact-chat-tabs').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 3);  // Main, OOC and +
        QCOMPARE(eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).map(function(r){return r.textContent}).join('|')").toString(), QString("Main (3)|OOC|+"));
        eval(pane, "Array.from(document.querySelectorAll('#fugue-compact-list div div')).find(function(r){return r.textContent==='+'}).click()");
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "window.chatPicked.indexOf('chatadd') >= 0").toBool(), 4000);  // the real + button was clicked
        // only the tab strip and "+" are hidden; the ping/music/settings buttons stay visible and are not under the row
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('chatadd')).display").toString(), QString("none"));
        QVERIFY(eval(pane, "document.getElementById('chatping').getBoundingClientRect().top >= document.getElementById('fugue-compact-tabs').getBoundingClientRect().bottom").toBool());
        for (const char* b : {"chatping", "chatmusic", "chatsettings"}) {
            QVERIFY(eval(pane, QString("document.getElementById('%1').getBoundingClientRect().height > 0").arg(b)).toBool());
            QCOMPARE(eval(pane, QString("getComputedStyle(document.getElementById('%1')).display").arg(b)).toString() != "none", true);
        }
        delete pane;
    }
    // The row's colours come from the page (not a theme class): the panel's own background and the selected tab's.
    void theRowTakesThePageColours() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "document.querySelector('.theme-light').style.background='#e8e8e8'; document.querySelector('.StatTabBackground .Section').style.background='#e8e8e8'; document.querySelector('.StatTabBackground .Button--selected').style.cssText='background:#3b6ea5;color:#fff';");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString(), QString("rgb(232, 232, 232)"));
        QVERIFY(contrastOf(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).color").toString(),
                           eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString()) >= 4.5);
        QVERIFY(contrastOf(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-chat-tabs')).color").toString(),
                           eval(pane, "getComputedStyle(document.getElementById('fugue-compact-chat-tabs')).backgroundColor").toString()) >= 4.5);
        delete pane;
    }
    // A theme switched at runtime re-reads them; our own writes do not keep it busy.
    void aThemeSwitchUpdatesTheRowColours() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "document.querySelector('.theme-light').style.background='#e8e8e8'; document.querySelector('.StatTabBackground .Section').style.background='#e8e8e8';");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString() == "rgb(232, 232, 232)", 8000);
        eval(pane, "document.querySelector('.theme-light').className='theme-dark'; document.querySelector('.StatTabBackground .Section').style.background='#161616';");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString(), QString("rgb(22, 22, 22)"), 4000);
        QVERIFY(contrastOf(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).color").toString(),
                           eval(pane, "getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString()) >= 4.5);
        delete pane;
    }
    // Turning it off and on, or a React remount of the strip, reads the colours again: the new bar is opaque with them.
    void reinstallingKeepsThePageColours() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "document.querySelector('.StatTabBackground .Section').style.background='#e8e8e8';");
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs') && getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString() == "rgb(232, 232, 232)", 8000);
        // a React remount: the strip node is replaced
        eval(pane, "var s=document.querySelector('.StatTabBackground'); var p=s.parentNode; p.replaceChild(s.cloneNode(true), s);");
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs') && getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString() == "rgb(232, 232, 232)", 8000);
        // compact off and on
        eval(pane, "window.__fugueCompactTabs(false)");
        QTRY_VERIFY_WITH_TIMEOUT(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 4000);
        eval(pane, "window.__fugueCompactTabs(true)");
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs') && getComputedStyle(document.getElementById('fugue-compact-tabs')).backgroundColor").toString() == "rgb(232, 232, 232)", 8000);
        delete pane;
    }
    // Idle: no 60 ms feedback loop from our own writes. The bar only changes with the page, and the diag only with a change.
    void anIdlePanelSettles() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        waitProbed(pane);
        auto counts = [&] { return eval(pane, "window.__fugueCompactStats().applies + ',' + window.__fugueCompactStats().diags").toString(); };
        // Quiescent: neither counter moved for longer than the diag throttle (3 s). The install's own mutations are done.
        QString last = counts();
        QElapsedTimer still;
        still.start();
        QVERIFY(QTest::qWaitFor([&] {
            const QString now = counts();
            if (now != last) {
                last = now;
                still.restart();
            }
            return still.elapsed() > 3500;
        }, 30000));
        // A page left alone makes no further apply or diag: nothing of ours feeds back into the page.
        QTest::qWait(3000);
        QCOMPARE(counts(), last);
        delete pane;
    }
    // The page's own inline styles are not ours to strip: a React-set height on the chat survives the keepPanel passes.
    void releaseLeavesThePagesOwnInlineStyles() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        eval(pane, "document.getElementById('chatstack').style.height='123px'");
        waitProbed(pane);  // the probes and keepPanel passes have run
        QCOMPARE(eval(pane, "document.getElementById('chatstack').style.height").toString(), QString("123px"));
        delete pane;
    }
    // Off gives the strip back exactly as it was: every forced property is restored.
    void turningItOffRestoresTheStrip() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        const QString shape = "(function(){var s=document.querySelector('.StatTabBackground'), k=document.querySelector('.StatTabBackground .Section'); function st(e){var c=getComputedStyle(e); return [c.height,c.minHeight,c.maxHeight,c.overflow,c.padding,c.margin,c.border,c.display].join(';');} return st(s)+'|'+st(k);})()";
        const QString beforeShape = eval(pane, shape).toString();
        eval(pane, statTabsCompactScript(true));
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "document.querySelector('.StatTabBackground').offsetHeight").toInt(), 46, 8000);
        eval(pane, "window.__fugueCompactTabs(false)");
        QTRY_VERIFY_WITH_TIMEOUT(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 4000);
        QCOMPARE(eval(pane, shape).toString(), beforeShape);
        QVERIFY(eval(pane, "getComputedStyle(document.querySelector('.StatTabBackground .Button')).display").toString() != "none");
        delete pane;
    }
    // React may throw the strip's children away and make new ones: the bar stays, the new rows are hidden, the label follows.
    void tabChildrenCanBeReplacedWhileTheBarIsThere() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        eval(pane, "host.innerHTML=''; mk('Status'); mk('OOC'); mk('Preferences');");
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "document.querySelectorAll('.StatTabBackground .Button').length").toInt(), 3, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(eval(pane, "document.querySelector('.StatTabBackground .Button').getBoundingClientRect().height").toInt(), 0, 4000);
        QCOMPARE(eval(pane, "document.querySelector('.StatTabBackground').offsetHeight").toInt(), 46);
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "document.querySelector('#fugue-compact-tabs button').textContent").toString().startsWith("Status"), 4000);
        QVERIFY(eval(pane, "document.querySelector('body > #fugue-compact-tabs') !== null").toBool());  // the bar survived
        delete pane;
    }
    // Documentation screenshots of the synthetic tgui panel page (FUGUE_SHOT_DIR): folded strip, open list, stat part hidden.
    void panelScreenshots() {
        const QString dir = qEnvironmentVariable("FUGUE_SHOT_DIR");
        if (dir.isEmpty()) QSKIP("FUGUE_SHOT_DIR not set");
        QWidget host;
        host.resize(412, 340);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 412, 340);
        eval(pane, "document.body.style.cssText+=';background:#222;color:#ddd;font-family:sans-serif'; document.querySelectorAll('.Button').forEach(function(b){b.style.cssText='display:inline-block;padding:4px 10px'}); document.getElementById('chatstack').style.background='#333'");
        eval(pane, statTabsCompactScript(true, false, false));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QTest::qWait(600);
        QVERIFY(pane->grab().save(QDir(dir).filePath("5-tgui-panel-folded.png")));
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QTest::qWait(300);
        QVERIFY(pane->grab().save(QDir(dir).filePath("6-tgui-panel-list.png")));
        eval(pane, "document.getElementById('fugue-compact-list').click()");
        eval(pane, "document.getElementById('fugue-compact-status-toggle').click()");
        QTest::qWait(300);
        QVERIFY(pane->grab().save(QDir(dir).filePath("7-tgui-panel-stat-hidden.png")));
        delete pane;
    }
    // An inner Stack inside the stat panel: the outer Stack (the one with the drag handle and the chat after it) is what gets hidden.
    void anInnerStackInTheStatPanelDoesNotGetTheWrongElementHidden() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        QString html = tguiPanelHtml();
        html.replace("<div class=\"StatTabBackground\">", "<div class=\"Stack\" id=\"inner\"><div class=\"StatTabBackground\">")
            .replace("<div class=\"StatBackground\">rows</div>", "</div><div class=\"StatBackground\">rows</div>");
        auto* pane = loadPage(&host, html);
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, "window.posted=[]; window.cef_to_byond=function(u){window.posted.push(u)}");
        eval(pane, statTabsCompactScript(true, false, true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs') || !!document.getElementById('fugue-compact-stat-show')").toBool(), 8000);
        QCOMPARE(eval(pane, "document.getElementById('inner').hasAttribute('data-fugue-stat')").toBool(), false);
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]') === document.getElementById('inner').parentElement.closest('.Stack')").toBool(), true);
        delete pane;
    }
    // No drag handle / chat after the Stack: the layout is left alone, the dropdown still works and no collapse is offered.
    void aPanelWithoutTheExpectedLayoutIsFoldedButNotCollapsed() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        QString html = tguiPanelHtml();
        html.replace("<div id=\"drag\" style=\"height:10px\"><div class=\"color-bg-grey\"><div class=\"Divider Divider--horizontal\"></div><input class=\"NumberInput__input\"></div></div>", "<div id=\"drag\" style=\"height:60px\">drag text</div>");
        // a Tabs strip in the stat panel too: with no chat marked, the chat dropdown must not take it
        html.replace("<div class=\"Section__content\" id=\"tabs\"></div>", "<div class=\"Section__content\" id=\"tabs\"><div class=\"Tabs\"><div class=\"Tab Tabs__Tab Tab--selected\">Status</div></div></div>");
        auto* pane = loadPage(&host, html);
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true, false, false));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        QCOMPARE(eval(pane, "document.querySelectorAll('[data-fugue-stat]').length").toInt(), 0);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-status-toggle')).display").toString(), QString("none"));
        QVERIFY(eval(pane, "getComputedStyle(document.querySelector('.StatTabBackground .Tabs')).display").toString() != "none");  // not taken for the chat
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-chat-tabs')).display").toString(), QString("none"));  // no chat row: no chat dropdown
        delete pane;
    }
    // The Stat strip mounts only after the first stat payload, long after the page loaded: it is still folded.
    void aStripThatMountsFiveSecondsLateIsStillFolded() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        QString html = tguiPanelHtml();
        html.replace("<div class=\"Section__content\" id=\"tabs\"></div>", "<div class=\"Section__content\" id=\"tabs\"></div><div id=\"late\" hidden></div>");
        html.replace("['Status','Faction','Admin','Ghost','IC','Mentor','Object','OOC','Preferences'].forEach(mk);",
                     "setTimeout(function(){ ['Status','Faction','Admin','Ghost','IC','Mentor','Object','OOC','Preferences'].forEach(mk); }, 5000);");
        auto* pane = loadPage(&host, html);
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true, false, false));
        waitProbed(pane);
        QVERIFY(!eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 10000);
        delete pane;
    }
    // A Button inside a Tabs__tab (the scrolling strip) is one tab, not two.
    void aButtonInsideATabIsListedOnce() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        QString html = tguiPanelHtml();
        html.replace("b.className='Button Button--hasContent Button--color--transparent'+(n==='Status'?' Button--selected':''); var i=document.createElement('div'); i.className='Button__content'; i.textContent=n; b.appendChild(i);",
                     "b.className='Tabs__tab'; var i=document.createElement('div'); i.className='Button'; i.textContent=n; b.appendChild(i);");
        html.replace("c.className='Button Button--color--transparent'+(c===b?' Button--selected':'');", "void 0;");
        auto* pane = loadPage(&host, html);
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true, false, false));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-tabs')").toBool(), 8000);
        eval(pane, "document.querySelector('#fugue-compact-tabs button').click()");
        QCOMPARE(eval(pane, "document.querySelectorAll('#fugue-compact-list div div').length").toInt(), 9);
        delete pane;
    }
    void aRememberedCollapseStartsCollapsed() {
        QWidget host;
        host.resize(380, 420);
        host.show();
        auto* pane = loadPage(&host, tguiPanelHtml());
        pane->setGeometry(0, 0, 380, 420);
        eval(pane, statTabsCompactScript(true, false, true));
        QTRY_VERIFY_WITH_TIMEOUT(eval(pane, "!!document.getElementById('fugue-compact-stat-show')").toBool(), 8000);
        QCOMPARE(eval(pane, "document.querySelector('[data-fugue-stat=stack]').offsetHeight").toInt(), 46);
        QCOMPARE(eval(pane, "getComputedStyle(document.getElementById('fugue-compact-stat-show')).display").toString(), QString("block"));
        delete pane;
    }
    void aGenericTablistPageIsLeftAlone() {
        checkLeftAlone("<html><body><nav class=top><ul role=tablist><li role=tab aria-selected=false>One</li>"
                       "<li role=tab aria-selected=true>Two</li><li role=tab aria-selected=false>Three</li>"
                       "<li role=tab aria-selected=false>Four</li></ul></nav><div>content</div></body></html>");
    }
    void aTguiTabsPageIsLeftAlone() {
        // tgui's Tabs (a React tree) with a #menu of its own for good measure: #react-root skips the page outright.
        checkLeftAlone("<html><body><div id=react-root><div class='Tabs Tabs--horizontal'><div class='Tabs__tab'>Overview</div>"
                       "<div class='Tabs__tab Tabs__tab--selected'>Data</div><div class='Tabs__tab'>Log</div><div class='Tabs__tab'>Misc</div></div>"
                       "<div id=menu><div class=button>A</div><div class=button>B</div><div class=button>C</div></div><div id=statcontent></div></div></body></html>");
    }
    void aChatPageIsLeftAlone() {
        checkLeftAlone("<html><body><div id=chat><div class=ChatTabs><a class=tab>Game</a><a class='tab active'>Loot</a><a class=tab>OOC</a>"
                       "<a class=tab>Admin</a></div><div class=messages>hello</div></div></body></html>");
    }
    void aBulletedListPageIsLeftAlone() {
        checkLeftAlone("<html><body><h1>Rules</h1><ul><li>No</li><li>Cheating</li><li>Be kind</li><li>Have fun</li></ul></body></html>");
    }
#endif

    // ---- the window ----
    static std::string windowSkin(bool statusBesideOnTheRight = false) {
        // A top row of four link buttons; a status pane (INFO) over a chat (or, with statusBesideOnTheRight, to the right of it).
        std::string skin = R"(window "main"
    elem "main"
        type = MAIN
        size = 400x300
        is-default = true
        statusbar = false
    elem "links"
        type = CHILD
        pos = 0,0
        size = 400x30
        anchor1 = 0,0
        anchor2 = 100,0
        left = "linkpane"
    elem "split"
        type = CHILD
        pos = 0,30
        size = 400x270
        anchor1 = 0,0
        anchor2 = 100,100
        left = "statpane"
        right = "chatpane"
        splitter = 50
        is-vert = false
window "linkpane"
    elem "linkpane"
        type = MAIN
        size = 400x30
        is-pane = true
    elem "b1"
        type = BUTTON
        pos = 0,0
        size = 90x28
        text = "Rules"
        command = "rules"
        group = "rpanemode"
        saved-params = "is-checked"
    elem "b2"
        type = BUTTON
        pos = 92,0
        size = 90x28
        text = "Wiki"
        command = "wiki"
    elem "b3"
        type = BUTTON
        pos = 184,0
        size = 90x28
        text = "Forum"
        command = "forum"
    elem "b4"
        type = BUTTON
        pos = 276,0
        size = 90x28
        text = "Report"
        command = "report"
    elem "discord"
        type = BUTTON
        pos = 372,0
        size = 24x28
        text = ""
        image = 'icons\\\\discord.png'
        command = ".openlink example.invalid"
window "statpane"
    elem "statpane"
        type = MAIN
        size = 400x135
        is-pane = true
    elem "info"
        type = INFO
        pos = 0,0
        size = 400x135
        anchor1 = 0,0
        anchor2 = 100,100
window "chatpane"
    elem "chatpane"
        type = MAIN
        size = 400x135
        is-pane = true
    elem "output"
        type = OUTPUT
        pos = 0,0
        size = 400x135
        anchor1 = 0,0
        anchor2 = 100,100
)";
        if (statusBesideOnTheRight) {
            auto swap = [&](const std::string& a, const std::string& b) {
                const size_t i = skin.find(a);
                if (i != std::string::npos) skin.replace(i, a.size(), b);
            };
            swap("left = \"statpane\"\n        right = \"chatpane\"\n        splitter = 50\n        is-vert = false", "left = \"chatpane\"\n        right = \"statpane\"\n        splitter = 50\n        is-vert = true");
        }
        return skin;
    }
    // The restore button follows the CURRENT layout: after a resize it still sits at the pane's outer corner, inside the window.
    void showButtonFollowsAResizeWhileCollapsed() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        compact::setServer("resize_6000");
        SkinWindow w;
        w.resize(400, 300);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(windowSkin(true)).isEmpty());  // status on the right, chat on the left
        w.syncFromLive();
        QVERIFY(w.statusToggleAvailable());
        w.toggleStatusPane();
        QVERIFY(w.statusShowButton() && w.statusShowButton()->isVisible());
        QCOMPARE(w.statusShowButton()->geometry().right(), 399);  // the right edge of the 400-wide window
        w.resize(300, 300);
        w.syncFromLive();
        QCOMPARE(w.statusShowButton()->geometry().right(), 299);  // not left where the 400-wide layout had it
        w.resize(520, 260);
        w.syncFromLive();
        QCOMPARE(w.statusShowButton()->geometry().right(), 519);
        compact::init(QString());
        compact::setServer(QString());
    }
    void vgDmfNativeInfoSelectorSharesTheActualRpaneMenuRow() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        compact::setServer("dmf_fixture_6000");
        {
        SkinWindow w;
        w.resize(834, 375);  // phone-landscape logical size; compact is forced by initTestCase()
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(vgCompactSkinFixture()).isEmpty());
        w.syncFromLive();

        auto* info = qobject_cast<StatPanelWidget*>(w.controlWidget("infowindow.info"));
        auto* chat = qobject_cast<BrowserPane*>(w.controlWidget("outputwindow.browseroutput"));
        auto* floatingChat = qobject_cast<BrowserPane*>(w.controlWidget("floatingchat.chatoutput"));
        auto* text = qobject_cast<QPushButton*>(w.controlWidget("rpane.textb"));
        auto* infoMode = qobject_cast<QPushButton*>(w.controlWidget("rpane.infob"));
        auto* menu = qobject_cast<QPushButton*>(w.compactMenuButton("rpane.wikib"));
        auto* input = w.controlWidget("main.input");
        auto* say = qobject_cast<QPushButton*>(w.controlWidget("main.saybutton"));
        auto* me = qobject_cast<QPushButton*>(w.controlWidget("main.mebutton"));
        auto* ooc = qobject_cast<QPushButton*>(w.controlWidget("main.oocbutton"));
        auto* hotkey = qobject_cast<QPushButton*>(w.controlWidget("main.hotkey_toggle"));
        QVERIFY(info);
        QVERIFY(chat);
        QVERIFY(floatingChat);
        QVERIFY(input && say && me && ooc && hotkey);
        QVERIFY(text);
        QVERIFY(infoMode);
        QVERIFY(menu);
        int nativeRowHeight = 0;
        for (const fugue::skin::Control& control : w.live()->snapshot().tree.controls)
            if (control.window == "rpane" && control.type == "BUTTON" &&
                (control.name == "textb" || control.name == "infob"))
                nativeRowHeight = std::max(nativeRowHeight, control.full.dy());
        QVERIFY(nativeRowHeight > 0);
        QVERIFY(nativeRowHeight < 32);
        const auto floatingSnapshot = w.live()->snapshot();
        const auto* floatingControl = floatingSnapshot.tree.byName("floatingchat.chatoutput");
        QVERIFY(floatingControl);
        QCOMPARE(QString::fromStdString(floatingControl->top), QStringLiteral("floatingchat"));
        const QRect floatingChatBounds = floatingChat->geometry();
        auto* scene = new QLabel(&w);
        scene->setGeometry(0, 0, w.width() / 2, w.height());
        scene->setAlignment(Qt::AlignCenter);
        scene->setStyleSheet("background:#343c48;color:#f5f7fa;font:16px Arial");
        scene->setText(QStringLiteral("Synthetic map scene"));
        scene->show();
        scene->lower();

        StatView view;
        view.tabs = {"Status", "Faction", "Admin"};
        view.selected = 0;
        view.rows = {{QStringLiteral("Synthetic"), QStringLiteral("status fixture")}};
        w.setStatView(view);
        const int latinFont = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/arial.ttf"));
        if (latinFont >= 0) {
            const QFont readable(QFontDatabase::applicationFontFamilies(latinFont).first(), 10);
            text->setFont(readable);
            infoMode->setFont(readable);
            menu->setFont(readable);
            info->tabButton()->setFont(readable);
            if (w.statusShowButton()) w.statusShowButton()->setFont(readable);
        }
        QSignalSpy chatLoaded(chat, &QWebEngineView::loadFinished);
        w.showBrowse("outputwindow.browseroutput", "window=outputwindow.browseroutput",
                     "<!doctype html><html><body style='margin:0;padding:10px;background:#e6edf4;color:#20252a;font-family:Arial'>"
                     "<b>Synthetic chat</b><div>Fixture message, no player data</div></body></html>");
        QTRY_VERIFY_WITH_TIMEOUT(!chatLoaded.isEmpty(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(chat, "document.body.innerText.indexOf('Synthetic chat')>=0").toBool(), 3000);
        QTest::qWait(150);

        const QString shots = qEnvironmentVariable("FUGUE_SHOT_DIR");
        auto* status = w.statusShowButton();
        auto* collapse = w.findChild<QPushButton*>("statusHideButton");
        QVERIFY(status);
        QVERIFY(collapse);
        auto assertChatAboveFooter = [&] {
            const int footerTop = std::min({input->geometry().top(), say->geometry().top(), me->geometry().top(),
                                            ooc->geometry().top(), hotkey->geometry().top()});
            qInfo() << "actual-DMF browser/footer bounds" << chat->geometry() << "footerTop" << footerTop;
            QVERIFY2(chat->geometry().bottom() < footerTop,
                     "actual-DMF chat/WebView must end before the native input and chat-button footer");
        };
        // A layout with no foldable row deletes the Menu button and the next one with a row makes a new one: ask for the live one.
        auto refreshMenu = [&] {
            menu = qobject_cast<QPushButton*>(w.compactMenuButton("rpane.wikib"));
            QVERIFY(menu);
        };
        int leftMargin = -1, rightMargin = -1;
        auto checkToolbarCentered = [&](bool collapsed, bool checkRowGeometry = true) {
            fugue::skin::Rect pane;
            for (const fugue::skin::Splitter& splitter : w.live()->snapshot().tree.splitters)
                if (splitter.path == "rpane.rpanewindow") pane = splitter.box;
            QVERIFY(!pane.empty());
            QRect group = text->geometry().united(infoMode->geometry()).united(menu->geometry()).united(status->geometry());
            if (!collapsed) {
                QVERIFY(collapse->isVisible());
                group = group.united(collapse->geometry());
            } else {
                QVERIFY(collapse->isHidden());
            }
            if (checkRowGeometry) {
                QCOMPARE(text->y(), infoMode->y());
                QCOMPARE(text->y(), menu->y());
                QCOMPARE(text->y(), status->y());
                if (!collapsed) QCOMPARE(text->y(), collapse->y());
            }
            leftMargin = group.left() - pane.x0;
            rightMargin = pane.x1 - (group.right() + 1);
            QVERIFY2(leftMargin >= 0 && rightMargin >= 0, "shared toolbar must stay inside the live right-pane bounds");
            QVERIFY2(qAbs(leftMargin - rightMargin) <= 1,
                     qPrintable(QStringLiteral("shared toolbar margins are not centered: left=%1 right=%2")
                                    .arg(leftMargin).arg(rightMargin)));
            qInfo() << "vg DMF shared-row margins" << (collapsed ? "collapsed" : "expanded")
                    << leftMargin << rightMargin;
            if (checkRowGeometry) {
                QCOMPARE(infoMode->x() - (text->x() + text->width()), 4);
                QCOMPARE(menu->x() - (infoMode->x() + infoMode->width()), 3);
                QCOMPARE(status->x() - (menu->x() + menu->width()), 4);
                if (!collapsed) QCOMPARE(collapse->x() - (status->x() + status->width()), 4);
            }
        };
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-row-expanded-current.png")));
        const QPoint menuTop = menu->mapTo(&w, QPoint(0, 0));
        const QPoint statusTop = status->mapTo(&w, QPoint(0, 0));
        QVERIFY2(menu->isVisible(), "the real-DMF foldable right-pane link row must produce Menu");
        QVERIFY2(text->isVisible() && infoMode->isVisible(), "Text and Info pushboxes must remain on the same pane row");
        QVERIFY(status->isVisible());
        QVERIFY(info->toolbarHosted());
        QVERIFY(info->tabButton()->isHidden());
        info->layout()->activate();
        QVERIFY(info->layout()->itemAt(1));
        QCOMPARE(info->layout()->itemAt(1)->geometry().height(), 0);
        QCOMPARE(statusTop.y(), menuTop.y());
        QCOMPARE(collapse->mapTo(&w, QPoint(0, 0)).y(), menuTop.y());
        QCOMPARE(text->height(), nativeRowHeight);
        QCOMPARE(infoMode->height(), nativeRowHeight);
        QCOMPARE(menu->height(), nativeRowHeight);
        QCOMPARE(status->height(), nativeRowHeight);
        QCOMPARE(collapse->height(), nativeRowHeight);
        checkToolbarCentered(false);
        QVERIFY(w.statusBarHeight() == 0);
        const QRect row = menu->geometry().united(status->geometry()).united(collapse->geometry())
                              .united(text->geometry()).united(infoMode->geometry());
        QVERIFY2(!chat->geometry().intersects(row), "native WebView/chat bounds must not cover the toolbar buttons");
        const int rowBottom = std::max({menu->geometry().bottom(), status->geometry().bottom(),
                                        collapse->geometry().bottom(), text->geometry().bottom(),
                                        infoMode->geometry().bottom()}) + 1;
        QVERIFY(chat->geometry().top() >= rowBottom);
        assertChatAboveFooter();
        QSignalSpy tabRequested(&w, &SkinWindow::statTabRequested);
        status->click();
        auto* popup = w.findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        auto* list = popup->findChild<QListWidget*>();
        QVERIFY(list);
        QCOMPARE(list->count(), 3);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
        QCOMPARE(tabRequested.count(), 1);
        QCOMPARE(tabRequested.takeFirst().first().toInt(), 1);
        view.selected = 1;
        w.setStatView(view);
        QCOMPARE(status->text(), QStringLiteral("Faction"));
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-row-expanded.png")));
        const QRect expandedChatBounds = chat->geometry();
        collapse->click();
        QTRY_VERIFY_WITH_TIMEOUT(w.statusCollapsedNow(), 3000);
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-chat-collapsed.png")));
        assertChatAboveFooter();
        QCOMPARE(floatingChat->geometry(), floatingChatBounds);
        QVERIFY(status->isVisible());
        QVERIFY(!collapse->isVisible());
        QVERIFY(!info->isVisible());
        QVERIFY(info->tabButton()->isHidden());
        QVERIFY(info->toolbarHosted());
        QCOMPARE(text->height(), nativeRowHeight);
        QCOMPARE(infoMode->height(), nativeRowHeight);
        QCOMPARE(menu->height(), nativeRowHeight);
        QCOMPARE(status->height(), nativeRowHeight);
        info->layout()->activate();
        QCOMPARE(info->layout()->itemAt(1)->geometry().height(), 0);
        const int collapsedRowBottom = status->geometry().bottom() + 1;
        QCOMPARE(chat->geometry().top(), collapsedRowBottom);
        w.resize(900, 400);
        QTRY_COMPARE_WITH_TIMEOUT(w.size(), QSize(900, 400), 5000);  // the platform has applied it
        QCoreApplication::processEvents();
        w.syncFromLive();
        refreshMenu();
        if (QTest::currentTestFailed()) return;  // no Menu button: do not read it
        QCOMPARE(text->height(), nativeRowHeight);
        QCOMPARE(infoMode->height(), nativeRowHeight);
        QCOMPARE(menu->height(), nativeRowHeight);
        QCOMPARE(status->height(), nativeRowHeight);
        QCOMPARE(chat->geometry().top(), status->geometry().bottom() + 1);
        assertChatAboveFooter();
        QCOMPARE(floatingChat->geometry(), floatingChatBounds);
        checkToolbarCentered(true);
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-row-collapsed-resized.png")));
        QVERIFY(w.live()->setSplitter("main.mainvsplit", 45));
        w.syncFromLive();
        checkToolbarCentered(true);
        QCOMPARE(chat->geometry().top(), status->geometry().bottom() + 1);
        assertChatAboveFooter();
        QCOMPARE(floatingChat->geometry(), floatingChatBounds);
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-row-collapsed-main-split-45.png")));
        QVERIFY(w.live()->setSplitter("main.mainvsplit", 50));
        w.syncFromLive();
        w.resize(400, 800);  // orientation-shaped resize: keep the chat above the live footer
        QTRY_COMPARE_WITH_TIMEOUT(w.size(), QSize(400, 800), 5000);  // the platform has applied it
        QCoreApplication::processEvents();
        w.syncFromLive();
        assertChatAboveFooter();
        w.resize(834, 375);  // return to the original layout before verifying expanded geometry
        QTRY_COMPARE_WITH_TIMEOUT(w.size(), QSize(834, 375), 5000);  // the platform has applied it
        QCoreApplication::processEvents();
        w.syncFromLive();
        refreshMenu();
        if (QTest::currentTestFailed()) return;  // no Menu button: do not read it
        checkToolbarCentered(true, false);
        assertChatAboveFooter();
        QVERIFY(!chat->geometry().intersects(QRect(status->geometry().topLeft(), status->geometry().size())));
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("vg-dmf-row-collapsed.png")));
        status->click();
        QTRY_VERIFY_WITH_TIMEOUT(!w.statusCollapsedNow(), 3000);
        assertChatAboveFooter();
        QCOMPARE(chat->geometry(), expandedChatBounds);
        QVERIFY(info->isVisible());
        QVERIFY(info->tabButton()->isHidden());
        QCOMPARE(status->text(), QStringLiteral("Faction"));
        QVERIFY(chat->geometry().top() >= rowBottom);
        const QByteArray compactOverride = qgetenv("FUGUE_COMPACT");
        qputenv("FUGUE_COMPACT", "0");
        compact::setSetting(compact::Setting::Off);
        w.refreshCompact();
        w.syncFromLive();
        QVERIFY(info->tabBar()->isVisible());
        QVERIFY(!info->toolbarHosted());
        QVERIFY(!status->isVisible());
        QVERIFY(info->tabButton()->isHidden());
        if (compactOverride.isNull()) qunsetenv("FUGUE_COMPACT");
        else qputenv("FUGUE_COMPACT", compactOverride);
        }
        compact::init(QString());
        compact::setServer(QString());
    }
    void collapsedStatusRestoreRowDoesNotCoverHorizontalBrowserChat() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        compact::setServer("browser_6000");
        SkinWindow w;
        w.resize(400, 300);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        std::string dmf = windowSkin();
        auto replace = [&](const std::string& from, const std::string& to) {
            const size_t at = dmf.find(from);
            QVERIFY(at != std::string::npos);
            dmf.replace(at, from.size(), to);
        };
        replace("type = INFO", "type = BROWSER");
        replace("type = OUTPUT", "type = BROWSER");
        QVERIFY(w.loadSkin(dmf).isEmpty());
        w.syncFromLive();
        auto* stats = qobject_cast<BrowserPane*>(w.controlWidget("statpane.info"));
        auto* chat = qobject_cast<BrowserPane*>(w.controlWidget("chatpane.output"));
        QVERIFY(stats);
        QVERIFY(chat);
        QSignalSpy statsLoaded(stats, &QWebEngineView::loadFinished);
        QSignalSpy chatLoaded(chat, &QWebEngineView::loadFinished);
        QSignalSpy chatByond(chat, &BrowserPane::byondLink);
        w.showBrowse("statpane.info", "window=statpane.info",
                     "<!doctype html><html><body style='margin:0;background:#262626;color:white'>"
                     "<div id='menu'><div class='button'><a class='active'>Status</a></div>"
                     "<div class='button'><a>Faction</a></div><div class='button'><a>Admin</a></div></div>"
                     "<div id='statcontent'>Synthetic status rows</div>"
                     "<script>window.picked='';document.querySelectorAll('#menu .button').forEach(function(b){"
                     "b.addEventListener('click',function(){var a=b.querySelector('a');window.picked=a.textContent;"
                     "document.querySelectorAll('#menu a').forEach(function(x){x.className=x===a?'active':''})})})</script>"
                     "</body></html>");
        w.showBrowse("chatpane.output", "window=chatpane.output",
                     "<html><body style='margin:0;background:#111;color:white'>Synthetic chat surface</body></html>");
        QTRY_VERIFY_WITH_TIMEOUT(!statsLoaded.isEmpty(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!chatLoaded.isEmpty(), 5000);
        const QString bridgeTap =
            "window.__fugueBridgeBodies=[];window.__fugueBridgeResponses=0;"
            "XMLHttpRequest.prototype.__fugueOldOpen=XMLHttpRequest.prototype.open;"
            "XMLHttpRequest.prototype.open=function(m,u){this.__fugueBridge=String(u).indexOf('/__bridge')>=0;"
            "return XMLHttpRequest.prototype.__fugueOldOpen.apply(this,arguments)};"
            "XMLHttpRequest.prototype.__fugueOldSend=XMLHttpRequest.prototype.send;"
            "XMLHttpRequest.prototype.send=function(body){if(this.__fugueBridge){"
            "window.__fugueBridgeBodies.push(String(body));this.addEventListener('load',function(){window.__fugueBridgeResponses++})}"
            "return XMLHttpRequest.prototype.__fugueOldSend.apply(this,arguments)}";
        eval(stats, bridgeTap);
        eval(stats, statTabsCompactScript(true, true, false));
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "!!window.__fugueCompactTabsState&&window.__fugueCompactTabsState().installed").toBool(), 5000);
        w.resize(401, 300);
        w.syncFromLive();  // apply the native owner after the synthetic page installs its compact bridge

        const int expandedTop = chat->geometry().top();
        auto* menu = qobject_cast<QPushButton*>(w.compactMenuButton("linkpane.b1"));
        auto* status = w.statusShowButton();
        auto* collapse = w.findChild<QPushButton*>("statusHideButton");
        QVERIFY(menu && menu->isVisible());
        QVERIFY(status && status->isVisible());
        QVERIFY(collapse && collapse->isVisible());
        QVERIFY(menu->width() <= 120);
        QCOMPARE(status->geometry().top(), menu->geometry().top());
        QVERIFY(status->geometry().left() > menu->geometry().right());
        QCOMPARE(collapse->geometry().top(), menu->geometry().top());
        QCOMPARE(stats->geometry().top(), std::max(collapse->geometry().bottom(), status->geometry().bottom()) + 1);
        QVERIFY(eval(stats, "window.__fugueCompactTabsState().nativeOwnerWanted").toBool());
        QVERIFY(eval(stats, "window.__fugueCompactTabsState().nativeOwner").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "window.__fugueBridgeBodies.some(function(u){return u.indexOf('status-label:Status')>=0})").toBool(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "window.__fugueBridgeResponses>0").toBool(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QString("Status"), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "getComputedStyle(document.getElementById('fugue-compact-tabs')).display==='none'").toBool(), 3000);
        QVERIFY(chat->geometry().top() >= std::max(collapse->geometry().bottom(), status->geometry().bottom()) + 1);
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QString("Status"), 3000);
        status->click();
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "!!document.getElementById('fugue-compact-list')").toBool(), 3000);
        QVERIFY(eval(stats, "!!Array.from(document.querySelectorAll('#fugue-compact-list div')).find(function(r){return r.textContent.trim()==='Faction'})").toBool());
        eval(stats, "Array.from(document.querySelectorAll('#fugue-compact-list div')).find(function(r){return r.textContent.trim()==='Faction'}).click()");
        QTRY_COMPARE_WITH_TIMEOUT(eval(stats, "window.picked").toString(), QString("Faction"), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(eval(stats, "window.__fugueCompactTabsState().label").toString(), QString("Faction"), 3000);
        QVERIFY(eval(stats, "window.__fugueCompactTabsState().nativeOwner").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "window.__fugueBridgeBodies.some(function(u){return u.indexOf('status-label:Faction')>=0})").toBool(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QString("Faction"), 3000);
        const int latinFont = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/arial.ttf"));
        if (latinFont >= 0) {
            const QFont readable(QFontDatabase::applicationFontFamilies(latinFont).first(), 10);
            menu->setFont(readable);
            status->setFont(readable);
            collapse->setFont(readable);
        }
        const QString shots = qEnvironmentVariable("FUGUE_SHOT_DIR");
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("status-browser-expanded.png")));
        eval(chat, "location.href='byond://__fugue_compact?op=status-label%3AIntruder'");
        QTRY_COMPARE_WITH_TIMEOUT(chatByond.count(), 1, 3000);
        QCOMPARE(status->text(), QString("Faction"));
        const quint64 liveDocument = stats->document();
        QVERIFY(liveDocument > 0);
        const int loadsBeforeReload = statsLoaded.count();
        stats->openFile("statpane.info.html");
        QTRY_VERIFY_WITH_TIMEOUT(stats->document() > liveDocument, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(statsLoaded.count() > loadsBeforeReload, 5000);
        eval(stats, bridgeTap);
        eval(stats, statTabsCompactScript(true, true, false));
        w.resize(402, 300);
        w.syncFromLive();
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "window.__fugueCompactTabsState().nativeOwner").toBool(), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QString("Status"), 3000);
        const int bridgeResponsesBeforeStale = eval(stats, "window.__fugueBridgeResponses").toInt();
        eval(stats, QStringLiteral("cef_to_byond('byond://__fugue_compact?op=status-label%3AStale%20reload&__fugueDocument=") +
                            QString::number(liveDocument) + QStringLiteral("')"));
        const QString staleRequestCheck =
            QStringLiteral("window.__fugueBridgeBodies.some(function(u){return u.indexOf('status-label%3AStale%20reload')>=0&&u.indexOf('__fugueDocument=") +
            QString::number(liveDocument) + QStringLiteral("')>=0})");
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, staleRequestCheck).toBool(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, QString("window.__fugueBridgeResponses>%1").arg(bridgeResponsesBeforeStale)).toBool(), 3000);
        QCOMPARE(status->text(), QString("Status"));
        QVERIFY(eval(stats, "getComputedStyle(document.getElementById('fugue-compact-tabs')).display==='none'").toBool());
        QVERIFY(menu->height() >= 44);
        collapse->click();
        QVERIFY(w.statusCollapsedNow());
        QVERIFY(status->isVisible());
        QVERIFY(!collapse->isVisible());
        QCOMPARE(status->text(), QString("Status"));
        QCOMPARE(status->geometry().top(), menu->geometry().top());
        QCOMPARE(chat->geometry().top(), std::max(status->geometry().bottom(), menu->geometry().bottom()) + 1);
        if (!shots.isEmpty()) QVERIFY(w.grab().save(QDir(shots).filePath("status-browser-collapsed.png")));

        status->click();
        QVERIFY(!w.statusCollapsedNow());
        QVERIFY(collapse->isVisible());
        QCOMPARE(chat->geometry().top(), expandedTop);

        collapse->click();
        QVERIFY(w.statusCollapsedNow());
        const QByteArray compactOverride = qgetenv("FUGUE_COMPACT");
        qputenv("FUGUE_COMPACT", "0");
        compact::setSetting(compact::Setting::Off);
        w.refreshCompact();
        w.syncFromLive();
        QVERIFY(!status->isVisible());
        QTRY_COMPARE_WITH_TIMEOUT(chat->geometry().top(), expandedTop, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(eval(stats, "getComputedStyle(document.getElementById('menu')).display!=='none'").toBool(), 3000);
        QVERIFY(!eval(stats, "!!document.getElementById('fugue-compact-tabs')").toBool());
        if (compactOverride.isNull()) qunsetenv("FUGUE_COMPACT");
        else qputenv("FUGUE_COMPACT", compactOverride);
        compact::init(QString());
        compact::setServer(QString());
    }
    // A link hop to another server: each server keeps its own collapsed / shown state of the status pane.
    void eachServerKeepsItsOwnPaneState() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        compact::setServer("a_6000");
        SkinWindow w;
        w.resize(400, 300);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(windowSkin()).isEmpty());
        w.syncFromLive();
        std::string split;
        w.toggleStatusPane();  // A: collapsed
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("0"));
        compact::setServer("b_6001");  // hop to B: never seen, so shown
        w.compactServerChanged();
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("50"));
        QVERIFY(!w.statusCollapsedNow());
        QVERIFY(!compact::statusCollapsed());
        compact::setServer("a_6000");  // back to A: collapsed again
        w.compactServerChanged();
        QTRY_VERIFY_WITH_TIMEOUT(w.live()->winget("main.split", "splitter", split) && split == "0", 4000);
        QVERIFY(w.statusCollapsedNow());
        QVERIFY(compact::statusCollapsed());
        compact::setServer("b_6001");
        w.compactServerChanged();
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("50"));  // and B is still shown
        QVERIFY(!compact::statusCollapsed());
        compact::init(QString());
        compact::setServer(QString());
    }
    // The line is written to the state dir, so the next run's Logs -> Copy still shows it, sanitised.
    void theDiagIsKeptAcrossRuns() {
        QTemporaryDir dir;
        const QString path = dir.filePath("compactdiag.txt");
        compactdiag::setPersistPath(path);
        compactdiag::set("panel div.StatTabBackground stack=1");
        compactdiag::setPersistPath(QString());  // a new run starts with nothing in memory
        compactdiag::set(QString());
        QVERIFY(compactdiag::section().isEmpty());
        compactdiag::setPersistPath(path);       // ... and reads the previous run's line
        QVERIFY(compactdiag::section().contains("previous run"));
        QVERIFY(compactdiag::section().contains("div.StatTabBackground"));
        QVERIFY(!QFile::exists(path));           // read once, so it can never be shown as an older run's
        compactdiag::setPersistPath(QString());
        // what is read is sanitised like what is written
        QFile raw(path);
        QVERIFY(raw.open(QIODevice::WriteOnly));
        raw.write(("1000\nfirst\r\nsecond" + QString(400, QLatin1Char('A'))).toUtf8());
        raw.close();
        compactdiag::setPersistPath(path);
        const QString sec = compactdiag::section();
        QVERIFY(sec.contains("firstsecond"));
        QVERIFY(!sec.contains(QLatin1Char('\r')));
        QVERIFY(!sec.contains(QString(301, QLatin1Char('A'))));
        compactdiag::setPersistPath(QString());
    }
    // The page's diag op is kept as the latest line (compact mode only): one line, CR/LF removed, 300 chars at most.
    void panelDiagIsSanitisedAndOnlyInCompactMode() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        SkinWindow w;
        w.resize(400, 300);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(windowSkin()).isEmpty());
        w.syncFromLive();
        QVERIFY(w.compactActive());
        BrowseHost* host = w.browseHost();
        QVERIFY(host);
        compactdiag::set(QString());
        QVERIFY(QMetaObject::invokeMethod(host, "compactCommand", Q_ARG(QString, QString("diag panel div.StatTabBackground\r\nforged line") + QString(400, QLatin1Char('A')))));
        const QString sec = compactdiag::section();
        QVERIFY(sec.contains(QString("compact diag")));
        QVERIFY(sec.contains(QString("panel div.StatTabBackground")));
        const QString line = sec.split(QLatin1Char('\n')).value(1);
        QCOMPARE(line.length(), 300);  // capped
        QCOMPARE(sec.count(QLatin1Char('\n')), 2);  // header, one line, nothing after
        // compact off: nothing is kept
        compact::setSetting(compact::Setting::Off);
        qputenv("FUGUE_COMPACT", "0");
        w.syncFromLive();
        QVERIFY(!w.compactActive());
        compactdiag::set(QString());
        QVERIFY(QMetaObject::invokeMethod(host, "compactCommand", Q_ARG(QString, "diag panel div.x")));
        QVERIFY(compactdiag::section().isEmpty());
        qputenv("FUGUE_COMPACT", "1");
        compact::init(QString());
    }
    void windowFoldsButtonsAndTogglesTheStatusPane() {
        QTemporaryDir dir;
        compact::init(dir.filePath("settings.ini"));
        SkinWindow w;
        w.resize(400, 300);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(windowSkin()).isEmpty());
        w.syncFromLive();
        QVERIFY(w.compactActive());  // FUGUE_COMPACT=1
        // the four buttons are folded into one menu button
        auto* menu = qobject_cast<QPushButton*>(w.compactMenuButton("linkpane.b1"));
        QVERIFY(menu);
        QVERIFY(menu->isVisible());
        QVERIFY(!menu->icon().isNull());  // the bars are drawn, not a glyph the phone's font may lack
        QVERIFY(menu->text().contains("Menu"));
        for (const char* b : {"linkpane.b1", "linkpane.b2", "linkpane.b3", "linkpane.b4"}) {
            auto* widget = w.findChild<QPushButton*>(b);
            Q_UNUSED(widget);
        }
        QSignalSpy commands(&w, &SkinWindow::buttonCommand);
        menu->click();
        auto* popup = w.findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        auto* list = popup->findChild<QListWidget*>();
        QCOMPARE(list->count(), 6);  // the four buttons, icon-only one, and status toggle
        QCOMPARE(list->item(2)->text(), QString("Forum"));
        QCOMPARE(list->item(4)->text(), QString("Discord"));  // a dot-command: named after the button's own id
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(2)).center());
        QCOMPARE(commands.count(), 1);
        QCOMPARE(commands.first().first().toString(), QString("forum"));  // the button's own command ran
        // the status pane: a toggle collapses it, a second restores it, and it is remembered
        std::string split;
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("50"));
        QVERIFY(w.statusToggleAvailable());
        QVERIFY(!w.statusShowButton() || !w.statusShowButton()->isVisible());
        // The Menu action controls status when there is no statbrowser to own the native selector.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the first popup is gone
        menu->click();
        popup = w.findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        list = popup->findChild<QListWidget*>();
        list->scrollToItem(list->item(5));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(5)).center());
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("0"));  // the status pane is the first side
        QVERIFY(compact::statusCollapsed());
        QVERIFY(w.statusCollapsedNow());
        QVERIFY(w.statusShowButton() && w.statusShowButton()->isVisible());  // the way back
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        menu->click();
        popup = w.findChild<QWidget*>("compactPopup");
        list = popup->findChild<QListWidget*>();
        QCOMPARE(list->item(5)->text(), QString("Show status"));
        list->scrollToItem(list->item(5));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(5)).center());
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("50"));
        QVERIFY(!compact::statusCollapsed());
        QVERIFY(!w.statusShowButton()->isVisible());
        // the toggle beside the tab dropdown of the native panel
        auto* infoPanel = w.findChild<StatPanelWidget*>();
        QVERIFY(infoPanel && infoPanel->statusToggleButton()->isVisibleTo(&w));
        infoPanel->statusToggleButton()->click();
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("0"));
        QVERIFY(w.statusShowButton()->isVisible());
        w.toggleStatusPane();
        QVERIFY(w.live()->winget("main.split", "splitter", split));
        QCOMPARE(split, std::string("50"));
        // a session that ended collapsed starts collapsed
        compact::setStatusCollapsed(true);
        SkinWindow second;
        second.resize(400, 300);
        second.show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));
        QVERIFY(second.loadSkin(windowSkin()).isEmpty());
        second.syncFromLive();
        QTRY_VERIFY_WITH_TIMEOUT(second.live()->winget("main.split", "splitter", split) && split == "0", 4000);
        // turning the mode off restores the layout and brings the buttons back
        compact::setSetting(compact::Setting::Off);
        qputenv("FUGUE_COMPACT", "");
        qunsetenv("FUGUE_COMPACT");
        qputenv("FUGUE_COMPACT", "0");
        second.syncFromLive();
        QVERIFY(!second.compactActive());
        QVERIFY(!second.compactMenuButton("linkpane.b1"));
        QTRY_VERIFY_WITH_TIMEOUT(second.live()->winget("main.split", "splitter", split) && split == "50", 4000);
        qputenv("FUGUE_COMPACT", "1");
        compact::init(QString());
    }

    // A real skin file (FUGUE_REPLAY_SKIN) laid out at phone size with compact forced on: prints what the window made of it.
    // Env-gated; the skin itself is never part of the repository.
    void replaySkin() {
        const QString path = qEnvironmentVariable("FUGUE_REPLAY_SKIN");
        if (path.isEmpty()) QSKIP("FUGUE_REPLAY_SKIN not set");
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QTemporaryDir tmp;
        compact::init(tmp.filePath("settings.ini"));
        SkinWindow w;
        w.resize(834, 375);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        const QString err = w.loadSkin(std::string(f.readAll().constData(), size_t(f.size())));
        QVERIFY2(err.isEmpty(), qPrintable(err));
        w.syncFromLive();
        QTest::qWait(500);
        const auto s = w.live()->snapshot();
        for (const auto& c : s.tree.controls)
            fprintf(stderr, "REPLAY ctl %s.%s %s vis=%d rect=%d,%d,%d,%d\n", c.window.c_str(), c.name.c_str(), c.type.c_str(), int(c.visible), c.rect.x0, c.rect.y0, c.rect.x1, c.rect.y1);
        for (const auto& sp : s.tree.splitters)
            fprintf(stderr, "REPLAY split %s vert=%d box=%d,%d,%d,%d rect=%d,%d,%d,%d\n", sp.path.c_str(), int(sp.vert), sp.box.x0, sp.box.y0, sp.box.x1, sp.box.y1, sp.rect.x0, sp.rect.y0, sp.rect.x1, sp.rect.y1);
        fprintf(stderr, "REPLAY compact=%d statusToggle=%d menuButton=%d infos=%d\n", int(w.compactActive()), int(w.statusToggleAvailable()),
                int(w.findChildren<QPushButton*>("compactMenuButton").size()), int(w.findChildren<StatPanelWidget*>().size()));
        const QString dir = qEnvironmentVariable("FUGUE_SHOT_DIR");
        if (!dir.isEmpty()) QVERIFY(w.grab().save(QDir(dir).filePath("replay.png")));
        compact::init(QString());
    }

    // Writes the four documentation screenshots when FUGUE_SHOT_DIR is set (synthetic skin and data only).
    void screenshots() {
        const QString dir = qEnvironmentVariable("FUGUE_SHOT_DIR");
        if (dir.isEmpty()) QSKIP("FUGUE_SHOT_DIR not set");
        QDir().mkpath(dir);
        QTemporaryDir tmp;
        compact::init(tmp.filePath("settings.ini"));
        SkinWindow w;
        w.resize(834, 375);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.loadSkin(windowSkin()).isEmpty());
        w.syncFromLive();
        auto* panel = w.findChild<StatPanelWidget*>();
        QVERIFY(panel);
        StatView v;
        v.tabs = QStringList{"Status", "Faction", "Admin", "Ghost", "IC", "Mentor", "Object", "OOC", "Preferences"};
        v.selected = 0;
        panel->setView(v);
        QTest::qWait(300);
        auto shot = [&](const QString& name, QWidget* popup) {
            QPixmap pm = w.grab();
            if (popup) {
                QPainter p(&pm);
                p.drawPixmap(w.mapFromGlobal(popup->mapToGlobal(QPoint(0, 0))), popup->grab());
            }
            QVERIFY(pm.save(QDir(dir).filePath(name)));
        };
        shot("1-dropdown-closed.png", nullptr);
        panel->tabButton()->click();
        QTest::qWait(200);
        auto* popup = w.window()->findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        shot("2-dropdown-open.png", popup);
        popup->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto* menu = qobject_cast<QPushButton*>(w.compactMenuButton("linkpane.b1"));
        QVERIFY(menu);
        menu->click();
        QTest::qWait(200);
        popup = w.window()->findChild<QWidget*>("compactPopup");
        QVERIFY(popup);
        shot("3-menu-open.png", popup);
        popup->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        w.toggleStatusPane();
        QTest::qWait(300);
        shot("4-status-collapsed.png", nullptr);
        compact::init(QString());
    }
};

template <class Test>
static int runCompactTest(int argc, char** argv) {
    registerSchemes();
    QApplication app(argc, argv);
    Test test;
    return QTest::qExec(&test, argc, argv);
}
int FUGUE_TEST_ENTRY(int argc, char** argv) { return runCompactTest<CompactTest>(argc, argv); }
#include "compact_test.moc"
