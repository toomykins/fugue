// Android popup sheet geometry (shell/popupgeometry.h): browse() size=/pos= are logical px (no DPR division), fitted
// uniformly only when they do not fit the client; user resize/move are clamped inside the client. Pure math; the sheet
// widgets run on device.
#include <QtTest>
#include "tests/testmain.h"
#include "shell/popupgeometry.h"

using namespace fugue::shell::popupgeometry;

namespace {
// The phone: 794x319dp client (menu/status already excluded), 44dp header, no footer, 8dp margin.
Params phone() {
    Params p;
    p.client = {0, 0, 794, 319};
    return p;
}
}  // namespace

class PopupGeometryTest : public QObject {
    Q_OBJECT
private slots:
    void androidReportsDpiOne() { QCOMPARE(kAndroidReportedDpi, 1.0); }

    void originalSizePassesThroughWhenItFits() {
        Request r;
        r.requestedW = 300;
        r.requestedH = 150;
        r.params = phone();
        const Geometry g = compute(r);
        QCOMPARE(g.content.w, 300);  // no DPR division: 300 stays 300
        QCOMPARE(g.content.h, 150);
        QCOMPARE(g.sheet.w, 300);
        QCOMPARE(g.sheet.h, 150 + 44);
        QCOMPARE(g.content.y, 44);
        QCOMPARE(g.sheet.x, (794 - 300) / 2);  // centered without pos=
        QVERIFY(g.sheet.y >= 8 && g.sheet.y + g.sheet.h <= 319 - 8);
    }
    void tooBigIsScaledUniformly() {
        // 800x700 does not fit a 778x259 content area: scale by min(778/800, 259/700) keeping 8:7.
        const Size s = fitOriginal(800, 700, phone());
        QCOMPARE(s.h, 259);
        QCOMPARE(s.w, 296);
        QVERIFY(qAbs(double(s.w) / s.h - 800.0 / 700.0) < 0.01);
        // wider than tall
        const Size w = fitOriginal(1556, 500, phone());
        QCOMPARE(w.w, 778);
        QCOMPARE(w.h, 250);  // 500 * 778/1556
    }
    void minimumSizeWinsOverTinyRequests() {
        const Size s = fitOriginal(50, 40, phone());
        QCOMPARE(s.w, 200);
        QCOMPARE(s.h, 150);
        // ...but never past a client that is itself smaller
        Params small = phone();
        small.client = {0, 0, 150, 200};
        const Size t = fitOriginal(900, 900, small);
        QVERIFY(t.w <= availW(small) && t.h <= availH(small));
    }
    void defaultSizeWhenNoneGiven() {
        Request r;
        r.params = phone();
        r.params.client = {0, 0, 1280, 800};
        const Geometry g = compute(r);
        QCOMPARE(g.content.w, 480);
        QCOMPARE(g.content.h, 600);
        // on the phone the same default is fitted uniformly (480:600 = 4:5)
        Request s;
        s.params = phone();
        const Geometry f = compute(s);
        QCOMPARE(f.content.h, 259);
        QCOMPARE(f.content.w, 207);  // 480 * 259/600
    }
    void positionIsClampedFullyInsideTheClient() {
        Request r;
        r.requestedW = 200;
        r.requestedH = 100;
        r.params = phone();
        r.posSet = true;
        r.posX = 100000;
        r.posY = -5000;
        Geometry g = compute(r);
        QCOMPARE(g.sheet.x, 794 - 8 - g.sheet.w);
        QCOMPARE(g.sheet.y, 8);
        r.posX = 100;
        r.posY = 120;  // would run off the bottom of the 319dp client
        g = compute(r);
        QCOMPARE(g.sheet.x, 100);
        QVERIFY(g.sheet.y + g.sheet.h <= 319 - 8);
    }
    void userResizeIsClampedToTheClient() {
        const Params p = phone();
        // grow far past the client from a sheet at (100, 20)
        Size s = clampUserResize(100, 20, 5000, 5000, p);
        QCOMPARE(s.w, 794 - 8 - 100);
        QCOMPARE(s.h, 319 - 8 - 20 - 44);
        // shrink below the minimum
        s = clampUserResize(100, 20, 10, 10, p);
        QCOMPARE(s.w, 200);
        QCOMPARE(s.h, 150);
        // a user size is not forced to the original aspect ratio
        s = clampUser(600, 100, p);
        QCOMPARE(s.w, 600);
        QCOMPARE(s.h, 150);
    }
    void userMoveIsClamped() {
        const Params p = phone();
        const Rect r = moveSheet(-300, 9999, 300, 200, p);
        QCOMPARE(r.x, 8);
        QCOMPARE(r.y, 319 - 8 - 200);
        QCOMPARE(r.w, 300);
        const Rect ok = moveSheet(120, 40, 300, 200, p);
        QCOMPARE(ok.x, 120);
        QCOMPARE(ok.y, 40);
    }
    void newPlayerOptionsKeepsItsSize() {
        // vg's New Player Options is a plain browse(size=300x250-ish): with dpi 1 it arrives as logical px and is shown
        // as asked (the 4g build divided it by DPR 3.25 into a ~92x77 strip).
        Request r;
        r.requestedW = 300;
        r.requestedH = 250;
        r.params = phone();
        const Geometry g = compute(r);
        // it fits the 778x259 area: shown exactly as asked
        QCOMPARE(g.content.w, 300);
        QCOMPARE(g.content.h, 250);
    }
    void idComputerUnderDpiOne() {
        // 800x700 requested (vg width*dpiScale with dpiScale 1): fitted to the client, aspect kept.
        Request r;
        r.requestedW = 800;
        r.requestedH = 700;
        r.params = phone();
        const Geometry g = compute(r);
        QCOMPARE(g.desiredContentW, 800);
        QCOMPARE(g.desiredContentH, 700);
        QCOMPARE(g.content.h, 259);
        QCOMPARE(g.content.w, 296);
        QCOMPARE(g.sheet.h, 319 - 16);  // fills the client height minus margins
    }
    void relayoutKeepsAUserSizeWhenItStillFits() {
        Params p = phone();
        const Size user = clampUser(500, 180, p);
        Geometry g = place(user, true, 120, 30, p);
        QCOMPARE(g.sheet.w, 500);
        QCOMPARE(g.sheet.x, 120);
        // the client grows (rotation): same user size and position
        p.client = {0, 0, 1600, 900};
        g = place(clampUser(500, 180, p), true, 120, 30, p);
        QCOMPARE(g.sheet.w, 500);
        QCOMPARE(g.content.h, 180);
        QCOMPARE(g.sheet.x, 120);
        // the client shrinks below the user size: clamped, still fully inside
        p.client = {0, 0, 400, 300};
        g = place(clampUser(500, 180, p), true, 120, 30, p);
        QCOMPARE(g.sheet.w, 384);
        QVERIFY(g.sheet.x >= 8 && g.sheet.x + g.sheet.w <= 400 - 8);
    }
    void gripDragMovesTheTopRightCorner() {
        const Params p = phone();
        // sheet at (100,100), content 200x150 (sheet 244... = 44 + 150), bottom edge at 294
        Resized r = resizeFromTopRight(100, 100, 200, 150, 50, -50, p);
        QCOMPARE(r.content.w, 250);
        QCOMPARE(r.content.h, 200);
        QCOMPARE(r.sheet.x, 100);  // left edge fixed
        QCOMPARE(r.sheet.y, 50);   // top edge followed the finger
        QCOMPARE(r.sheet.y + r.sheet.h, 294);  // bottom edge fixed
        // dragging down shrinks to the minimum and no further
        r = resizeFromTopRight(100, 100, 200, 150, 0, 400, p);
        QCOMPARE(r.content.h, 150);
        QCOMPARE(r.sheet.y, 100);
        // dragging up stops at the client margin
        r = resizeFromTopRight(100, 100, 200, 150, 0, -500, p);
        QCOMPARE(r.sheet.y, 8);
        QCOMPARE(r.content.h, 294 - 8 - 44);
        // dragging right stops at the right margin
        r = resizeFromTopRight(100, 100, 200, 150, 5000, 0, p);
        QCOMPARE(r.sheet.x + r.sheet.w, 794 - 8);
    }
    void userStateRecordsSizeAndPositionSeparately() {
        UserState u;
        QVERIFY(u.worldMaySize() && u.worldMayMove());  // nothing user-set: world writes apply
        u.noteMove(120, 40);                            // header move only
        QVERIFY(!u.worldMayMove());
        QVERIFY(u.worldMaySize());                      // a move-only gesture never freezes the size
        QVERIFY(u.moved && !u.sized);
        u.noteResize(400, 200);                         // later grip resize
        QVERIFY(!u.worldMaySize());
        QCOMPARE(u.x, 120);                             // the position is kept
        QCOMPARE(u.w, 400);
        UserState r;
        r.noteResize(300, 180);                         // resize only
        QVERIFY(!r.worldMaySize());
        QVERIFY(r.worldMayMove());                      // the world may still place it
    }
    void tinyClientNeverProducesNegativeOrOffscreen() {
        Request r;
        r.requestedW = 900;
        r.requestedH = 800;
        r.params.client = {0, 0, 40, 30};
        const Geometry g = compute(r);
        QVERIFY(g.sheet.w >= 1 && g.sheet.h >= 1);
        QVERIFY(g.content.h >= 0);
        QVERIFY(g.sheet.x >= 0 && g.sheet.y >= 0);
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    PopupGeometryTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "popupgeometry_test.moc"