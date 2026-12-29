// The live-map diagnostics (shell/mapdiag.h): what a snapshot carries, that it logs on change and not more often than
// kChangeGap, that an idle map only heartbeats, and that the last snapshot survives into the next run.
#include <QTemporaryDir>
#include <QtTest>
#include "shell/mapdiag.h"
#include "tests/testmain.h"

using namespace fugue::shell;

namespace {
MapSprite sprite(int plane, MapSprite::Kind kind = MapSprite::Entity) {
    MapSprite s;
    s.plane = plane;
    s.kind = kind;
    return s;
}
}  // namespace

class MapDiagTest : public QObject {
    Q_OBJECT
    int64_t now_ = 1'000'000'000;
    QStringList lines_;
    void begin() {
        mapdiag::resetForTest();
        lines_.clear();
        now_ = 1'000'000'000;
        mapdiag::setClockForTest([this] { return now_; });
        mapdiag::setSinkForTest([this](const QString& l) { lines_ << l; });
    }
    static mapdiag::WorkerState scene(int floors) {
        mapdiag::WorkerState w;
        w.haveEye = true;
        w.eyeX = 72;
        w.eyeY = 89;
        w.eyeZ = 1;
        MapSprites sprites;
        for (int i = 0; i < floors; ++i) sprites.push_back(sprite(-2, MapSprite::Turf));
        sprites.push_back(sprite(-1));
        sprites.push_back(sprite(-1, MapSprite::Master));
        w.scene = mapdiag::summarize(sprites);
        return w;
    }
private slots:
    void cleanup() {
        mapdiag::setClockForTest(nullptr);
        mapdiag::setSinkForTest(nullptr);
        mapdiag::resetForTest();
    }

    void summaryCountsPlanesAndMasters() {
        MapSprites sprites;
        sprites.push_back(sprite(-2, MapSprite::Turf));
        sprites.push_back(sprite(-2, MapSprite::Turf));
        sprites.push_back(sprite(-1));
        MapSprite ok = sprite(16, MapSprite::Master);
        ok.planeEffects = std::make_shared<PlaneEffects>();
        MapSprite refused = sprite(-1, MapSprite::Master);
        auto bad = std::make_shared<PlaneEffects>();
        bad->supported = false;
        refused.planeEffects = bad;
        MapSprite part = sprite(13);
        part.planeEffects = bad;
        sprites.push_back(ok);
        sprites.push_back(refused);
        sprites.push_back(part);
        const auto s = mapdiag::summarize(sprites);
        QCOMPARE(s.sprites, 6);
        QCOMPARE(s.planes.at(-2), 2);
        QCOMPARE(s.planes.at(-1), 2);
        QCOMPARE(s.masters.size(), size_t(2));
        QCOMPARE(s.masters[0].plane, -1);  // sorted by plane
        QVERIFY(!s.masters[0].admitted);
        QCOMPARE(s.masters[1].plane, 16);
        QVERIFY(s.masters[1].admitted);
        QCOMPARE(s.refusedParts, 1);
    }

    void snapshotNamesEveryThingTheReportAsksFor() {
        begin();
        auto w = scene(3);
        w.sight = 0x300;
        w.seeInvisible = 60;
        w.entityIcons.entries = 10;
        w.entityIcons.ready = 7;
        w.entityIcons.byStatus[int(IconCache::Status::Missing)] = 2;
        w.entityIcons.byStatus[int(IconCache::Status::MalformedSource)] = 1;
        w.iconsUnfinished = true;
        w.entityIcons.unfinished = true;
        w.resList = 100;
        w.resStored = 90;
        w.resPending = 10;
        w.resMissing = 2;
        w.resDeclared = 124;
        w.resExpired = 8;
        w.resExpiredTotal = 16;
        w.resDataFrames = 4;
        w.resOffers = 7;
        w.resHasUnanswered = true;
        w.resOldestUnansweredAgeMs = 12345;
        w.resOutstandingBatchSize = 8;
        w.resOutstandingUrgent = true;
        w.resXfersOpen = 2;
        w.resHasLastData = true;
        w.resLastDataAgeMs = 2345;
        w.resBytes = 302729;
        w.resWaiting = 20646;
        mapdiag::worker(w);
        mapdiag::GuiState g;
        g.backend = "OpenGL ES 2.0";
        g.view = {900, 400};
        g.submitted = 50;
        g.paints = 52;
        g.spritesSkipped = 3;
        g.floatSurfaces = false;
        g.refusedPlanes = "-1,13";
        g.textureFailures = 3;
        g.maxTexture = 2048;
        g.largestFailedTexture = {4096, 64};
        g.lastAbort = "texture 4096x64 plane=-1 kind=0 (limit 2048)";
        mapdiag::gui(g);
        const QString text = mapdiag::segments().join('\n');
        for (const char* want : {"eye=72,89 z=1", "sight=0x300", "see_invisible=60", "sprites=5 by plane: -2:3 -1:2",
                                 "masters: -1=ok", "incomplete=icons", "Missing=2", "MalformedSource=1", "UNFINISHED",
                                  "stored=90 pending=10 missing-now=2",
                                  "resource wire: declared=124 expired=8 expired-total=16", "data-frames=4 offers=7",
                                  "oldest-unanswered-age=12.3s outstanding-batch=8/urgent xfers-open=2 last-data-age=2.3s",
                                  "stored-bytes=302729 waiting-reads=20646",
                                  "backend=OpenGL ES 2.0", "submitted=50 paints=52",
                                 "skipped-sprites=3 texture=3", "float-surfaces=NO refused-planes=-1,13", "max-texture=2048", "largest-failed=4096x64",
                                 "limit 2048"})
            QVERIFY2(text.contains(want), want);
        QVERIFY(mapdiag::section().startsWith("===== map diag (this run"));
    }

    void resourceWireSnapshotUsesDashesWithoutOutstandingDeclarations() {
        begin();
        mapdiag::worker(scene(1));
        const QString text = mapdiag::segments().join('\n');
        QVERIFY(text.contains("oldest-unanswered-age=- outstanding-batch=- xfers-open=0 last-data-age=-"));
    }

    void resourceCountersAloneDoNotTriggerAChangedSnapshot() {
        begin();
        auto w = scene(1);
        w.resDataFrames = 2;
        w.resOffers = 1;
        w.resHasUnanswered = true;
        w.resOldestUnansweredAgeMs = 500;
        w.resHasLastData = true;
        w.resLastDataAgeMs = 500;
        mapdiag::worker(w);
        QCOMPARE(lines_.size(), 1);
        w = scene(1);
        w.resDataFrames = 3;
        w.resOffers = 2;
        w.resHasUnanswered = true;
        w.resOldestUnansweredAgeMs = 1000;
        w.resHasLastData = true;
        w.resLastDataAgeMs = 1000;
        now_ += mapdiag::kChangeGapNs;
        mapdiag::worker(w);
        QCOMPARE(lines_.size(), 1);
    }

    void logsOnChangeButNotFasterThanTheGap() {
        begin();
        mapdiag::worker(scene(3));
        QCOMPARE(lines_.size(), 1);  // the first report always logs
        for (int i = 0; i < 200; ++i) {  // every frame a different count, over half a second
            now_ += 2'500'000;
            mapdiag::worker(scene(4 + i));
        }
        QCOMPARE(lines_.size(), 1);  // none of them is within the gap
        now_ += mapdiag::kChangeGapNs;
        mapdiag::worker(scene(500));
        QCOMPARE(lines_.size(), 2);
        QVERIFY(lines_.last().contains("(changed)"));
        QVERIFY(lines_.last().startsWith("[mapdiag] #2"));
    }

    void anIdleMapOnlyHeartbeats() {
        begin();
        mapdiag::worker(scene(3));
        QCOMPARE(lines_.size(), 1);
        // ten minutes at 10 Hz of the same scene with the eye walking about: counters move, the shape does not
        for (int i = 0; i < 6000; ++i) {
            now_ += 100'000'000;
            auto w = scene(3);
            w.eyeX = 70 + i % 9;
            w.composed = uint64_t(i);
            w.published = uint64_t(i);
            mapdiag::worker(w);
        }
        // one heartbeat per kHeartbeat: 600 s / 15 s = 40, plus the first line. Not one per frame.
        QVERIFY2(lines_.size() >= 38 && lines_.size() <= 42, qPrintable(QString::number(lines_.size())));
    }

    void skippedScenesStillHeartbeatAndAreCounted() {
        begin();
        mapdiag::worker(scene(3));
        for (int i = 0; i < 5; ++i) mapdiag::noteSkipped();
        now_ += mapdiag::kHeartbeatNs;
        mapdiag::noteSkipped();
        QCOMPARE(lines_.size(), 2);
        QVERIFY(lines_.last().contains("skipped=6"));
    }

    void aFailureShowsAtOnce() {
        begin();
        mapdiag::worker(scene(3));
        mapdiag::GuiState g;
        g.backend = "OpenGL";
        mapdiag::gui(g);  // same shape: gap not reached
        QCOMPARE(lines_.size(), 1);
        now_ += mapdiag::kChangeGapNs;
        g.textureFailures = 1;
        g.spritesSkipped = 1;
        mapdiag::gui(g);
        QCOMPARE(lines_.size(), 2);
        QVERIFY(lines_.last().contains("skipped-sprites=1 texture=1"));
        // A failure that keeps happening moves the cumulative counters every frame; that is not a new change to log
        // at every gap. The heartbeat carries the growing counters.
        for (int i = 0; i < 10; ++i) {
            now_ += mapdiag::kChangeGapNs;
            g.textureFailures++;
            g.spritesSkipped++;
            mapdiag::gui(g);
        }
        QCOMPARE(lines_.size(), 2);
        now_ += mapdiag::kHeartbeatNs;
        g.textureFailures++;
        mapdiag::gui(g);
        QCOMPARE(lines_.size(), 3);
        QVERIFY(lines_.last().contains("texture=12"));
    }

    void theLastSnapshotSurvivesIntoTheNextRun() {
        QTemporaryDir dir;
        const QString path = dir.filePath("mapdiag.txt");
        begin();
        mapdiag::setPersistPath(path);
        QVERIFY(mapdiag::previousRunSection().isEmpty());  // a first run has no previous one
        mapdiag::worker(scene(7));
        QVERIFY(QFile::exists(path));
        // the next run: fresh state, same file
        mapdiag::resetForTest();
        mapdiag::setPersistPath(path);
        const QString prev = mapdiag::previousRunSection();
        QVERIFY(prev.startsWith("===== map diag (previous run"));
        QVERIFY(prev.contains("sprites=9 by plane: -2:7 -1:2"));
        QVERIFY(mapdiag::section().isEmpty());  // nothing reported yet in this run
    }
};

FUGUE_TEST_GUILESS_MAIN(MapDiagTest)
#include "mapdiag_test.moc"
