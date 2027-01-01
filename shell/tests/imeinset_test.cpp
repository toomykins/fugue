// Soft-keyboard inset math (shell/imeinset.h): native px -> logical once, docked/partial/floating/hidden keyboards.
#include <QtTest>
#include "tests/testmain.h"
#include "shell/imeinset.h"

using namespace fugue::shell::imeinset;

class ImeInsetTest : public QObject {
    Q_OBJECT
private slots:
    void nativePixelsAreDividedByTheDpr() {
        // the phone: 834x375dp window at density 3.25 = 2710x1219 px; a 170dp-tall docked keyboard = 553px
        const RectF kb{0, 666, 2710, 553};  // native px, screen coordinates
        const RectF l = nativeToLogical(kb, 3.25);
        QVERIFY(qAbs(l.y - 204.9) < 0.1);
        QVERIFY(qAbs(l.h - 170.2) < 0.1);
        QCOMPARE(insetFromKeyboardRect(true, kb, 3.25, 0, 375), 170);
    }
    void treatingNativePxAsLogicalGivesNothing() {
        // the bug: mapping the raw rect as dp puts its top (666) below the 375dp window, inset 0
        const RectF kb{0, 666, 2710, 553};
        QCOMPARE(insetFromKeyboardRect(true, kb, 1.0, 0, 375), 0);
    }
    void hiddenOrEmptyKeyboardIsZero() {
        const RectF kb{0, 666, 2710, 553};
        QCOMPARE(insetFromKeyboardRect(false, kb, 3.25, 0, 375), 0);
        QCOMPARE(insetFromKeyboardRect(true, RectF{}, 3.25, 0, 375), 0);
        QCOMPARE(insetFromKeyboardRect(true, RectF{0, 1219, 2710, 0}, 3.25, 0, 375), 0);
    }
    void floatingKeyboardDoesNotShrinkTheClient() {
        // floating panel mid-screen: bottom edge at 300dp, well above the 375dp window bottom
        const RectF kb{400, 100 * 3.25, 800, 200 * 3.25};
        QCOMPARE(insetFromKeyboardRect(true, kb, 3.25, 0, 375), 0);
    }
    void partialAndNarrowDockedKeyboardsCountTheirHeight() {
        // one-handed / split: narrow but docked at the bottom
        const RectF kb{0, 700, 1500, 519};
        QCOMPARE(insetFromKeyboardRect(true, kb, 3.25, 0, 375), 160);
        // a docked keyboard that is taller than the cap is limited to 75% of the window
        const RectF tall{0, 200, 2710, 1019};
        QCOMPARE(insetFromKeyboardRect(true, tall, 3.25, 0, 375), 281);
    }
    void windowNotAtTheScreenTop() {
        // a window starting at y=20dp, 355dp tall; the keyboard still ends at the screen bottom (375)
        const RectF kb{0, 666, 2710, 553};
        QCOMPARE(insetFromKeyboardRect(true, kb, 3.25, 20, 355), 170);
    }
    void javaBottomInsetIsNativePxToo() {
        QCOMPARE(insetFromNativeBottom(553, true, 3.25, 375), 170);
        QCOMPARE(insetFromNativeBottom(553, false, 3.25, 375), 0);
        QCOMPARE(insetFromNativeBottom(0, true, 3.25, 375), 0);
        QCOMPARE(insetFromNativeBottom(100000, true, 3.25, 375), 281);
        QCOMPARE(insetFromNativeBottom(300, true, 0.0, 375), 281);  // dpr guard: 300 treated as dp, capped at 75%
    }
    void combineAndDebounce() {
        QCOMPARE(combine(170, 0), 170);
        QCOMPARE(combine(0, 168), 168);
        QVERIFY(!worthApplying(170, 171));   // rounding noise
        QVERIFY(worthApplying(170, 120));    // a real change
        QVERIFY(worthApplying(0, 1));        // appearing at all
        QVERIFY(worthApplying(3, 0));        // disappearing
        QVERIFY(!worthApplying(0, 0));
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ImeInsetTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "imeinset_test.moc"