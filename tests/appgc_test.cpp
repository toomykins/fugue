// The appearance table's collector (model/appgc.h): an appearance nothing holds and that was defined long ago is
// erased, one a held reference names is kept (overlays and underlays included), and one named again after its erasure
// is asked for with c2s 0x000c until the server's 0x0026 puts it back. Idle counts from the last hold, not the
// definition: an appearance held until a moment before (the player's mob facing east, then turning north) is kept, since
// freeing it races the server, which can bind the mob back to it before it reads the AppearancesFreed.
#include <QtTest>
#include "tests/testmain.h"
#include <algorithm>

#include "model/appgc.h"
#include "model/world.h"
#include "net/bytes.h"

using namespace fugue;

namespace {
// A minimal 0x0026 (dec_0026_test's kMin) for `appid`, or the same carrying overlays [100 200] and underlays [300].
Bytes appearance(uint32_t appid, bool lists = false) {
    std::string hex =
        lists ? "07000000610000ffff00000000002000200000000000020000000002341200000001ffff0000020005000600020064000000c8"
                "00000001002c010000000000400000"
              : "07000000610000ffff000000000020002000000000000200000000000000ffff0000000000000000000000400000";
    Bytes b = hexBytes(hex);
    for (int i = 0; i < 4; i++) b[size_t(i)] = uint8_t(appid >> (8 * i));
    return b;
}
void feed(model::Session& m, uint16_t type, const Bytes& b) { m.ingest(type, ByteSpan(b.data(), b.size())); }
std::vector<uint32_t> ids(const Bytes& b);
bool reports(const std::vector<model::ResyncFrame>& frames, uint32_t id) {
    for (const auto& f : frames)
        if (f.type == uint16_t(C2S::AppearancesFreed))
            for (uint32_t v : ids(f.body))
                if (v == id) return true;
    return false;
}
std::vector<uint32_t> ids(const Bytes& b) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i + 4 <= b.size(); i += 4)
        v.push_back(uint32_t(b[i]) | uint32_t(b[i + 1]) << 8 | uint32_t(b[i + 2]) << 16 | uint32_t(b[i + 3]) << 24);
    return v;
}

// The mob holds kEast from tick 0 and turns to kNorth at `turnTick`; then 501 appearances arrive, which collects.
namespace turn {
constexpr uint32_t kMob = 1 | model::kRegistryA;
constexpr uint32_t kEast = 100, kNorth = 101, kFillerBase = 1000;
constexpr int kFillers = 40;  // past kAppGcMinFree, so a collection frees

void define(model::World& w, uint32_t id) { w.appearances[id] = {proto::Appearance{}, w.resync.tick}; }
// Ticks the clock to `to`, stepping the collector on each tick as the session worker does.
void runTo(model::Session& s, model::AppearanceGc& gc, uint64_t to) {
    model::World& w = s.worldMut();
    while (w.resync.tick < to) {
        w.resync.tick++;
        gc.step(s);
    }
}
void turnThenCollect(model::Session& s, model::AppearanceGc& gc, uint64_t turnTick) {
    model::World& w = s.worldMut();
    gc.setEnabled(true);
    define(w, kEast);
    for (int i = 0; i < kFillers; i++) define(w, kFillerBase + i);
    w.atoms[kMob].appid = kEast;
    runTo(s, gc, turnTick);
    define(w, kNorth);
    w.atoms[kMob].appid = kNorth;
    w.touched(kMob);
    runTo(s, gc, turnTick + 1);
    w.resync.appearances += 501;
    gc.step(s);
}
}  // namespace turn
}  // namespace

class AppGcTest : public QObject {
    Q_OBJECT
    // 200 old appearances 1000..1199, held ones (5 by an atom; 7 by a tile, with overlays 100 / 200 and underlay 300),
    // the clock moved past the idle window, then 501 new definitions that trigger a collection.
    static void build(model::Session& m) {
        for (uint32_t id = 1000; id < 1200; id++) feed(m, S2C::Appearance, appearance(id));
        for (uint32_t id : {100u, 200u, 300u, 5u}) feed(m, S2C::Appearance, appearance(id));
        feed(m, S2C::Appearance, appearance(7, true));
        m.worldMut().atoms[1].appid = 5;
        m.worldMut().tiles[{3, 3, 0}] = 7;
        m.worldMut().resync.tick = model::kAppIdleTicks + 100;
        for (uint32_t id = 5000; id < 5501; id++) feed(m, S2C::Appearance, appearance(id));
    }
private slots:
    void unheldOldAppearancesAreErasedHeldOnesKept() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        build(m);
        QCOMPARE(int(m.world().appearances.size()), 200 + 5 + 501);
        auto sent = gc.step(m);
        const auto& a = m.world().appearances;
        QCOMPARE(int(gc.erasedTotal()), 200);
        // The server is told which ids went, in one 0x0073, highest first: it recycles an id only after that.
        QCOMPARE(int(sent.size()), 1);
        QCOMPARE(sent[0].type, uint16_t(C2S::AppearancesFreed));
        auto freed = ids(sent[0].body);
        QCOMPARE(int(freed.size()), 200);
        QCOMPARE(freed.front(), 1199u);
        QCOMPARE(freed.back(), 1000u);
        QVERIFY(std::is_sorted(freed.rbegin(), freed.rend()));
        QVERIFY(!a.count(1000) && !a.count(1199));
        for (uint32_t id : {5u, 7u, 100u, 200u, 300u}) QVERIFY2(a.count(id), qPrintable(QString::number(id)));
        QVERIFY(a.count(5000) && a.count(5500));  // defined this window: not yet idle
    }
    void disabledErasesNothing() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(false);
        build(m);
        QVERIFY(gc.step(m).empty());
        QCOMPARE(int(gc.erasedTotal()), 0);
        QCOMPARE(int(m.world().appearances.size()), 200 + 5 + 501);
    }
    void tooFewToCollect() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        for (uint32_t id = 1000; id < 1000 + model::kAppGcMinFree; id++) feed(m, S2C::Appearance, appearance(id));
        m.worldMut().resync.tick = model::kAppIdleTicks + 100;
        for (uint32_t id = 5000; id < 5501; id++) feed(m, S2C::Appearance, appearance(id));
        QVERIFY(gc.step(m).empty());
        QCOMPARE(int(gc.erasedTotal()), 0);
    }
    void namedAgainIsAskedForUntilItArrives() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        build(m);
        gc.step(m);
        auto& w = m.worldMut();
        QVERIFY(!w.appearances.count(1000));
        w.atoms[2].appid = 1000;  // a record binds an appearance the server believes this client holds
        w.resync.tick += model::kAppScanTicks;
        QVERIFY(gc.step(m).empty());  // absent on one scan: a bind may run ahead of its 0x0026
        w.resync.tick += model::kAppScanTicks;
        auto f = gc.step(m);
        QCOMPARE(int(f.size()), 1);
        QCOMPARE(f[0].type, uint16_t(C2S::AppearancePoll));
        QCOMPARE(ids(f[0].body), (std::vector<uint32_t>{1000}));
        w.resync.tick += model::kAppScanTicks;
        QVERIFY(gc.step(m).empty());  // not asked again at once
        w.resync.tick += model::kAppReaskTicks;
        QVERIFY(!gc.step(m).empty());                // unanswered: asked again
        feed(m, S2C::Appearance, appearance(1000));  // the server's answer
        w.resync.tick += model::kAppReaskTicks;
        QVERIFY(gc.step(m).empty());
        QCOMPARE(int(gc.pending()), 0);
        QVERIFY(w.appearances.count(1000));
    }
    void anIdTheServerNeverAnswersIsGivenUp() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        build(m);
        gc.step(m);
        auto& w = m.worldMut();
        w.atoms[2].appid = 1001;
        int sent = 0;
        for (int i = 0; i < 20; i++) {  // the first scan only suspects
            w.resync.tick += model::kAppReaskTicks;
            if (!gc.step(m).empty()) sent++;
        }
        QCOMPARE(sent, model::kAppGiveUp);
    }
    // Each kind of holder keeps its appearance through a collection: a screen object, a client.image, an animate()
    // endpoint (an atom's, an image's, the client's), the client's own appearance, usr.contents, a bound ref, a turf bind
    // and a stat row. Nothing else names these ids, so a missed holder would free an appearance still on screen.
    void everyKindOfHolderKeepsItsAppearance() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        for (uint32_t id = 2000; id < 2012; id++) feed(m, S2C::Appearance, appearance(id));  // defined at tick 0
        build(m);
        auto& w = m.worldMut();
        w.hud[1].appid = 2000;
        w.hudAppid[1] = 2001;
        w.images[1].appid = 2002;
        model::Atom::AnimStep step;
        step.from = 2003;
        step.to = 2004;
        w.atoms[3].chain.steps.push_back(step);
        step.from = 2005;
        step.to = 2006;
        w.imageChains[1].steps.push_back(step);
        w.clientAppid = 2007;
        w.haveClientAppid = true;
        w.usrContents[9] = 2008;
        w.refBind[4] = 2009;
        w.turfBinds[2] = 2010;
        w.clientChain.steps.push_back(step);
        model::World::StatLine line;
        line.value.hasAppid = true;
        line.value.appid = 2011;
        w.stat.lines.push_back(line);
        gc.step(m);
        QVERIFY(gc.erasedTotal() > 0);
        QVERIFY(!w.appearances.count(1000));
        for (uint32_t id = 2000; id < 2012; id++) QVERIFY2(w.appearances.count(id), qPrintable(QString::number(id)));
        QCOMPARE(int(gc.pending()), 0);
    }
    // The server recycles a freed id for a different appearance. The new definition replaces the record, is not freed
    // again while it is young, is kept while held, and is freed again once it is neither.
    void aFreedIdRedefinedIsAHeldOneAgain() {
        model::Session m;
        model::AppearanceGc gc;
        gc.setEnabled(true);
        build(m);
        auto first = gc.step(m);
        auto& w = m.worldMut();
        QVERIFY(!w.appearances.count(1000));
        feed(m, S2C::Appearance, appearance(1000, true));  // id 1000 again, now with overlays [100 200], underlay [300]
        QCOMPARE(int(w.appearances.at(1000).fields.overlays.size()), 2);
        QCOMPARE(w.appearances.at(1000).namedTick, w.resync.tick);
        w.resync.tick +=
            model::kAppMinGcGap + 1;  // another collection, the redefinition far younger than the idle time
        for (uint32_t id = 6000; id < 6501; id++) feed(m, S2C::Appearance, appearance(id));
        QVERIFY(!reports(gc.step(m), 1000));
        QVERIFY(w.appearances.count(1000));
        w.atoms[7].appid = 1000;  // bound by an atom: kept however old
        w.resync.tick += model::kAppIdleTicks + 100;
        for (uint32_t id = 7000; id < 7501; id++) feed(m, S2C::Appearance, appearance(id));
        QVERIFY(!reports(gc.step(m), 1000));
        QVERIFY(w.appearances.count(1000));
        w.atoms.erase(7);  // released: freed again, and told to the server
        w.resync.tick += model::kAppIdleTicks + 100;
        for (uint32_t id = 8000; id < 8501; id++) feed(m, S2C::Appearance, appearance(id));
        auto sent = gc.step(m);
        QVERIFY(!w.appearances.count(1000));
        QVERIFY(reports(sent, 1000));
    }
    void longUnheldAppearancesAreFreed() {
        using namespace turn;
        model::Session s;
        model::AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        const model::World& w = s.world();
        QCOMPARE(gc.erasedTotal(), size_t(kFillers));
        for (int i = 0; i < kFillers; i++) QVERIFY(!w.appearances.count(kFillerBase + i));
        QVERIFY(w.appearances.count(kNorth));
    }

    void anAppearanceHeldAMomentAgoIsKept() {
        using namespace turn;
        model::Session s;
        model::AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        // Defined 201 ticks ago, but held until the tick before: not idle.
        QVERIFY2(s.world().appearances.count(kEast), "the mob's previous appearance was freed one tick after the turn");
    }

    void anAppearanceIsFreedOnceIdleLongEnough() {
        using namespace turn;
        model::Session s;
        model::AppearanceGc gc;
        turnThenCollect(s, gc, 200);
        model::World& w = s.worldMut();
        for (int i = 0; i < kFillers; i++) define(w, 2 * kFillerBase + i);
        runTo(s, gc, w.resync.tick + model::kAppIdleTicks + model::kAppScanTicks);
        w.resync.appearances += 501;
        gc.step(s);
        QVERIFY(!w.appearances.count(kEast));
    }
};

FUGUE_TEST_APPLESS_MAIN(AppGcTest)
#include "appgc_test.moc"
