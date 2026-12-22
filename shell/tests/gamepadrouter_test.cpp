// GamepadRouter (shell/gamepadrouter.h): which pad is active, the directions it presses, the buttons it clicks with
// and what an inactive application ignores. The target is a recorder, so no window or hardware is involved.
#include <QtTest>
#include "tests/testmain.h"
#include "shell/gamepadrouter.h"
#include "shell/tests/gamepadfixture.h"

using namespace fugue::shell;
using Button = GamepadRouter::Button;
using gamepadfixture::Recorder;
namespace gp = fugue::shell::gamepad;

class GamepadRouterTest : public QObject {
    Q_OBJECT
private slots:
    void sticksAndDpadPressArrowKeys() {
        Recorder t;
        GamepadRouter r(&t);
        r.onConnected(1);
        r.onSticks(1, 0.9, 0.0, 0.0);
        QCOMPARE(t.take(), QStringList({"right down"}));
        r.onSticks(1, 0.9, 0.0, 0.0);  // a steady stick presses nothing new
        QCOMPARE(t.take(), QStringList());
        r.onSticks(1, 0.0, -0.9, 0.0);  // releases come before presses
        QCOMPARE(t.take(), QStringList({"right up", "up down"}));
        r.onDpad(1, gp::Left);  // the pad and the stick share a direction without releasing it
        QCOMPARE(t.take(), QStringList({"left down"}));
        r.onSticks(1, 0.0, 0.0, 0.0);
        QCOMPARE(t.take(), QStringList({"up up"}));
        r.onDpad(1, 0);
        QCOMPARE(t.take(), QStringList({"left up"}));
    }
    void buttonsClickAndOpenTheMenu() {
        Recorder t;
        GamepadRouter r(&t);
        r.onConnected(1);
        r.onButton(1, Button::A, true);
        r.onButton(1, Button::A, true);  // held: one click
        r.onButton(1, Button::A, false);
        r.onButton(1, Button::B, true);
        r.onButton(1, Button::X, true);
        r.onButton(1, Button::Start, true);
        r.onButton(1, Button::Y, true);
        r.onButton(1, Button::Select, true);
        QCOMPARE(t.take(), QStringList({"left click", "right click", "middle click", "menu"}));
        r.onButton(1, Button::A, true);  // pressed again after releasing
        r.onButton(1, Button::A, false);
        r.onButton(1, Button::A, true);
        QCOMPARE(t.take(), QStringList({"left click", "left click"}));
    }
    void rightStickZoomsUpIn() {
        Recorder t;
        GamepadRouter r(&t);
        r.onConnected(1);
        r.onSticks(1, 0.0, 0.0, -0.9);
        r.onSticks(1, 0.0, 0.0, -0.9);  // inside the repeat interval
        QCOMPARE(t.take(), QStringList({"zoom 1"}));
        r.onSticks(1, 0.0, 0.0, 0.0);
        r.onSticks(1, 0.0, 0.0, 0.9);
        QCOMPARE(t.take(), QStringList({"zoom -1"}));
    }
    void firstPadIsActiveAndNextTakesOver() {
        Recorder t;
        GamepadRouter r(&t);
        r.onConnected(1);
        r.onConnected(2);
        r.onButton(2, Button::A, true);
        r.onSticks(2, 0.9, 0.0, 0.0);
        QCOMPARE(t.take(), QStringList());
        r.onSticks(1, 0.9, 0.0, 0.0);
        r.onDisconnected(1);  // the held direction is released, the other pad is promoted
        QCOMPARE(t.take(), QStringList({"right down", "right up"}));
        QCOMPARE(r.activeDevice(), 2);
        r.onButton(2, Button::A, true);
        QCOMPARE(t.take(), QStringList({"left click"}));
        r.onDisconnected(2);
        QCOMPARE(r.activeDevice(), -1);
    }
    void inactiveApplicationIgnoresThePad() {
        Recorder t;
        GamepadRouter r(&t);
        r.onConnected(1);
        r.onSticks(1, 0.9, 0.0, 0.0);
        QCOMPARE(t.take(), QStringList({"right down"}));
        r.setActive(false);  // a direction held across the focus loss is released
        QCOMPARE(t.take(), QStringList({"right up"}));
        r.onSticks(1, 0.0, 0.9, -0.9);
        r.onDpad(1, gp::Left);
        r.onButton(1, Button::A, true);
        r.onButton(1, Button::Start, true);
        QCOMPARE(t.take(), QStringList());
        r.setActive(true);
        r.onButton(1, Button::A, true);
        QCOMPARE(t.take(), QStringList({"left click"}));
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    GamepadRouterTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "gamepadrouter_test.moc"
