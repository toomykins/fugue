// The appearance collector frees what nothing has held for kAppIdleTicks. An appearance defined long ago but held until
// a moment before (the player's mob facing east, then turning north) is not idle: freeing it races the server, which
// can bind the mob back to it before it reads the AppearancesFreed and so sends no fresh definition, and the mob draws
// blank until the poll brings it back.
#include <QtTest>
#include "tests/testmain.h"
#include "model/appgc.h"
#include "model/world.h"

using namespace fugue;
using namespace fugue::model;

namespace {
constexpr uint32_t kMob = 1 | kRegistryA;
constexpr uint32_t kEast = 100, kNorth = 101, kFillerBase = 1000;
constexpr int kFillers = 40;  // past kAppGcMinFree, so a collection frees

void define(World& w, uint32_t id) { w.appearances[id] = {proto::Appearance{}, w.resync.tick}; }

// Ticks the clock to `to`, stepping the collector on each tick as the session worker does.
void runTo(Session& s, AppearanceGc& gc, uint64_t to) {
    World& w = s.worldMut();
    while (w.resync.tick < to) {
        w.resync.tick++;
        gc.step(s);
    }
}

// The mob holds kEast from tick 0 and turns to kNorth at `turnTick`; then 501 appearances arrive, which collects.
void turnThenCollect(Session& s, AppearanceGc& gc, uint64_t turnTick) {
    World& w = s.worldMut();
    gc.setEnabled(true);
    define(w, kEast);
    for (int i = 0; i < kFillers; i++) define(w, kFillerBase + i);
    w.atoms[kMob].appid = kEast;
    runTo(s, gc, turnTick);
    define(w, kNorth);
    w.atoms[kMob].appid = kNorth;
    runTo(s, gc, turnTick + 1);
    w.resync.appearances += 501;
    gc.step(s);
}
}  // namespace

class AppGcTest : public QObject {
    Q_OBJECT
private slots:
    void longUnheldAppearancesAreFreed() {
        Session s;
        AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        const World& w = s.world();
        QCOMPARE(gc.erasedTotal(), size_t(kFillers));
        for (int i = 0; i < kFillers; i++) QVERIFY(!w.appearances.count(kFillerBase + i));
        QVERIFY(w.appearances.count(kNorth));
    }

    void anAppearanceHeldAMomentAgoIsKept() {
        Session s;
        AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        // Defined 201 ticks ago, but held until the tick before: not idle.
        QVERIFY2(s.world().appearances.count(kEast), "the mob's previous appearance was freed one tick after the turn");
    }

    void anAppearanceIsFreedOnceIdleLongEnough() {
        Session s;
        AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        World& w = s.worldMut();
        for (int i = 0; i < kFillers; i++) define(w, 2 * kFillerBase + i);
        runTo(s, gc, w.resync.tick + kAppIdleTicks + kAppScanTicks);
        w.resync.appearances += 501;
        gc.step(s);
        QVERIFY(!w.appearances.count(kEast));
    }
};

FUGUE_TEST_APPLESS_MAIN(AppGcTest)
#include "appgc_test.moc"
