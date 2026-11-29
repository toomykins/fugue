#include <QtTest>
#include "tests/testmain.h"
#include "app/mapframeclock.h"
#include "shell/animation.h"
#include <bit>
using namespace std::chrono_literals;
using fugue::MapFrameClock;
using fugue::ScenePace;

class MapFrameClockTest : public QObject {
    Q_OBJECT
private slots:
    void defaultAndFallback() {
        MapFrameClock::Time start{};
        MapFrameClock clock(start);
        QVERIFY(clock.due(start));
        clock.completed(start);
        QVERIFY(!clock.due(start + 99ms));
        QVERIFY(clock.due(start + 100ms));
        clock.setTiming(50'000'000, 0, start);
        clock.completed(start);
        QVERIFY(clock.due(start + 50ms));
    }
    void independentOfUiTick() {
        MapFrameClock::Time start{};
        MapFrameClock clock(start);
        clock.setTiming(100'000'000, 16'666'667, start);
        clock.completed(start);
        QCOMPARE(clock.wait(start, start + 90ms).count(), 17LL);
        QVERIFY(clock.due(start + 17ms));
        clock.completed(start + 17ms);
        QCOMPARE(clock.wait(start + 17ms, start + 90ms).count(), 17LL);
        QVERIFY(!clock.due(start + 33ms));
        QVERIFY(clock.due(start + 34ms));
        // The phase did not drift by rounding every frame to 17 ms.
        clock.completed(start + 34ms);
        QVERIFY(clock.due(start + 50ms + 1ns));
    }
    void timingChangesAndOverrun() {
        MapFrameClock::Time start{};
        MapFrameClock clock(start);
        clock.completed(start);
        clock.setTiming(100'000'000, 10'000'000, start + 5ms);
        QVERIFY(clock.due(start + 5ms));                       // faster client.fps applies immediately
        QCOMPARE(clock.completed(start + 48ms), uint64_t(4));  // four missed slots, no catch-up burst
        QVERIFY(!clock.due(start + 48ms));
        QVERIFY(!clock.due(start + 54ms));
        QVERIFY(clock.due(start + 55ms));
        clock.setTiming(100'000'000, 10'000'000, start + 49ms);
        QVERIFY(!clock.due(start + 49ms));  // unchanged timing does not re-arm
        clock.setTiming(100'000'000, 1'000'000'000, start + 49ms);
        clock.completed(start + 49ms);
        QCOMPARE(clock.wait(start + 49ms, start + 90ms).count(), 30LL);  // input/audio cap
        QCOMPARE(clock.wait(start + 89ms + 1ns, start + 90ms).count(), 1LL);
        QCOMPARE(clock.wait(start + 90ms, start + 90ms).count(), 0LL);
    }
    void skippedDeadlinesAreNotMissed() {
        MapFrameClock::Time start{};
        MapFrameClock clock(start);
        clock.setTiming(100'000'000, 10'000'000, start);
        clock.skipped(start + 35ms);
        QVERIFY(!clock.due(start + 39ms));
        QVERIFY(clock.due(start + 40ms));
        QCOMPARE(clock.completed(start + 41ms), uint64_t(0));
        clock.skipped(start + 45ms);  // before the next deadline: nothing moves
        QVERIFY(clock.due(start + 50ms));
    }
    void scenePace() {
        ScenePace pace;
        QVERIFY(pace.wanted(0, 0, false));  // the first preparation
        QVERIFY(!pace.wanted(0, 0, true));  // never over a frame the window has not taken
        pace.prepared(5, INT64_MAX, false, false);
        QVERIFY(!pace.wanted(5, 1'000'000'000, false));  // nothing new, nothing moving
        QVERIFY(pace.wanted(6, 0, false));               // a frame or a resource arrived
        QVERIFY(!pace.wanted(6, 0, true));
        pace.prepared(6, 2'000, false, false);  // an icon frame turns at 2000
        QVERIFY(!pace.wanted(6, 1'999, false));
        QVERIFY(pace.wanted(6, 2'000, false));
        pace.prepared(6, INT64_MAX, true, false);  // what it published is checked once more
        QVERIFY(pace.wanted(6, 0, false));
        pace.prepared(6, INT64_MAX, false, true);  // work was put off to a later preparation
        QVERIFY(pace.wanted(6, 0, false));
        pace.prepared(6, INT64_MAX, false, false);
        QVERIFY(!pace.wanted(6, 0, false));
    }
    void chainChanges() {
        using fugue::shell::animation::chainChangeNs;
        using fugue::shell::animation::kNever;
        constexpr int64_t unit = 100'000'000;
        auto step = [](int64_t startNs, float units, int loop) {
            fugue::model::Atom::AnimStep s;
            s.from = 1;
            s.to = 2;
            s.timeBits = std::bit_cast<uint32_t>(units);
            s.loop = loop;
            s.startNs = startNs;
            return s;
        };
        const fugue::model::Atom::Chain none;
        QCOMPARE(chainChangeNs(none, 5), kNever);
        // One step from 1 s for 1 s: still ahead, playing (its end included, which draws the settled value), done.
        fugue::model::Atom::Chain once{0, unit, {step(1'000'000'000, 10, 1)}};
        QCOMPARE(chainChangeNs(once, 0), int64_t(1'000'000'000));
        QCOMPARE(chainChangeNs(once, 1'500'000'000), int64_t(1'500'000'000));
        QCOMPARE(chainChangeNs(once, 2'000'000'000), int64_t(2'000'000'000));
        QCOMPARE(chainChangeNs(once, 2'000'000'001), kNever);
        fugue::model::Atom::Chain looping{0, unit, {step(1'000'000'000, 10, -1)}};
        QCOMPARE(chainChangeNs(looping, 9'000'000'000), int64_t(9'000'000'000));
        fugue::model::Atom::Chain rejected{0, unit, {}, true};
        QCOMPARE(chainChangeNs(rejected, 5), kNever);
    }
};
FUGUE_TEST_GUILESS_MAIN(MapFrameClockTest)
#include "mapframeclock_test.moc"
