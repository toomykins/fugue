// Pure gamepad mapping logic (shell/gamepadmap.h): stick quantization/deadzone/hysteresis, direction diffs and
// right-stick zoom repeat. The router and the device backends are tested in gamepadrouter_test and sdlgamepad_test.
#include <QtTest>
#include "tests/testmain.h"
#include "shell/gamepadmap.h"

using namespace fugue::shell::gamepad;

class GamepadMapTest : public QObject {
    Q_OBJECT
private slots:
    void stickDeadzoneAndCardinals() {
        QCOMPARE(quantizeStick(0.0, 0.0, 0), 0);
        QCOMPARE(quantizeStick(0.44, 0.44, 0), 0);
        QCOMPARE(quantizeStick(0.45, 0.0, 0), int(Right));
        QCOMPARE(quantizeStick(-0.45, 0.0, 0), int(Left));
        QCOMPARE(quantizeStick(0.0, -0.45, 0), int(Up));
        QCOMPARE(quantizeStick(0.0, 0.45, 0), int(Down));
        QCOMPARE(quantizeStick(0.46, -0.46, 0), int(Right | Up));
        QCOMPARE(quantizeStick(-0.70, 0.70, 0), int(Left | Down));
    }
    void stickHysteresisReleasesNearCentre() {
        int held = quantizeStick(0.60, 0.0, 0);
        QCOMPARE(held, int(Right));
        // Between release and press: remains held (no chatter around the threshold).
        held = quantizeStick(0.40, 0.0, held);
        QCOMPARE(held, int(Right));
        held = quantizeStick(0.31, 0.0, held);
        QCOMPARE(held, int(Right));
        // At or below release: clears.
        held = quantizeStick(0.30, 0.0, held);
        QCOMPARE(held, 0);
        // Re-pressing requires the full press threshold again.
        held = quantizeStick(0.40, 0.0, held);
        QCOMPARE(held, 0);
        held = quantizeStick(0.45, 0.0, held);
        QCOMPARE(held, int(Right));
        // A diagonal keeps the active axis while its partner releases.
        held = quantizeStick(0.60, 0.60, 0);
        QCOMPARE(held, int(Right | Down));
        held = quantizeStick(0.60, 0.20, held);
        QCOMPARE(held, int(Right));
    }
    void directionChangesDiff() {
        QCOMPARE(directionChanges(0, 0).size(), size_t(0));
        const auto press = directionChanges(0, Up | Right);
        QCOMPARE(press.size(), size_t(2));
        QCOMPARE(press[0].direction, int(Up));
        QVERIFY(press[0].pressed);
        QCOMPARE(press[1].direction, int(Right));
        QVERIFY(press[1].pressed);
        const auto swap = directionChanges(Up | Right, Down | Left);
        QCOMPARE(swap.size(), size_t(4));
        QCOMPARE(swap[0].direction, int(Up));
        QVERIFY(!swap[0].pressed);
        QCOMPARE(swap[1].direction, int(Down));
        QVERIFY(swap[1].pressed);
        QCOMPARE(swap[2].direction, int(Left));
        QVERIFY(swap[2].pressed);
        QCOMPARE(swap[3].direction, int(Right));
        QVERIFY(!swap[3].pressed);
        const auto release = directionChanges(Left | Down, 0);
        QCOMPARE(release.size(), size_t(2));
        QVERIFY(!release[0].pressed);
        QVERIFY(!release[1].pressed);
    }
    void zoomRepeatThrottlesAndHysteresis() {
        ZoomRepeat z;
        QCOMPARE(z.update(0.0, 0), 0);
        QCOMPARE(z.update(-0.46, 0), 1);      // stick up: one notch immediately (zoom in)
        QCOMPARE(z.update(-0.46, 100), 0);    // inside 250 ms throttle
        QCOMPARE(z.update(-0.46, 249), 0);
        QCOMPARE(z.update(-0.46, 250), 1);    // next notch at 250 ms
        QCOMPARE(z.update(-0.46, 499), 0);
        QCOMPARE(z.update(-0.46, 500), 1);
        QCOMPARE(z.update(-0.32, 600), 0);    // hysteresis: held between release and press, no new notch yet
        QCOMPARE(z.update(-0.32, 750), 1);    // still held, next interval elapsed
        QCOMPARE(z.update(-0.20, 800), 0);    // below release: detached
        QCOMPARE(z.update(-0.32, 900), 0);    // must pass the press threshold again
        QCOMPARE(z.update(0.46, 1000), -1);   // stick down: zoom out immediately
        QCOMPARE(z.update(0.46, 1100), 0);
        QCOMPARE(z.update(0.46, 1250), -1);
        QCOMPARE(z.update(0.0, 1300), 0);
        z.reset();
        QCOMPARE(z.update(-0.50, 1400), 1);   // reset clears held direction, so immediate notch again
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    GamepadMapTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "gamepadmap_test.moc"
