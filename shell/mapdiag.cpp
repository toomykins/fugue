#include "shell/mapdiag.h"
#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace fugue::shell::mapdiag {
namespace {
std::mutex& mu() {
    static std::mutex* m = new std::mutex;  // never destroyed: a late report from a thread during exit
    return *m;
}
struct State {
    WorkerState w;
    GuiState g;
    uint64_t seq = 0;
    int64_t lastLogNs = 0, startNs = 0, updatedNs = 0;
    bool logged = false;
    QString lastSignature;
    QString persistPath, previous;
    uint64_t skipped = 0;
    std::function<int64_t()> clock;
    std::function<void(const QString&)> sink;
};
State& st() {
    static State* s = new State;
    return *s;
}
int64_t nowNs(State& s) {
    if (s.clock) return s.clock();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString censusText(const IconCache::Census& c) {
    if (!c.entries) return QStringLiteral("none looked up");
    QString out = QStringLiteral("files=%1 ready=%2").arg(c.entries).arg(c.ready);
    for (int i = 0; i < 13; ++i) {
        if (!c.byStatus[i] || i == int(IconCache::Status::Ready)) continue;
        out += QStringLiteral(" %1=%2").arg(IconCache::statusName(IconCache::Status(i))).arg(c.byStatus[i]);
    }
    if (c.unfinished) out += QStringLiteral(" UNFINISHED");
    return out;
}

QStringList build(const State& s) {
    QStringList out;
    const WorkerState& w = s.w;
    const GuiState& g = s.g;
    if (w.have) {
        out << (w.haveEye ? QStringLiteral("eye=%1,%2 z=%3").arg(w.eyeX).arg(w.eyeY).arg(w.eyeZ)
                          : QStringLiteral("eye=none")) +
                   QStringLiteral(" sight=0x%1 see_invisible=%2 see_in_dark=%3")
                       .arg(w.sight, 0, 16)
                       .arg(w.seeInvisible)
                       .arg(w.seeInDark);
        QString planes;
        for (const auto& [plane, n] : w.scene.planes) planes += QStringLiteral(" %1:%2").arg(plane).arg(n);
        out << QStringLiteral("sprites=%1 by plane:%2").arg(w.scene.sprites).arg(planes.isEmpty() ? " none" : planes);
        QString masters;
        for (const auto& m : w.scene.masters) {
            masters += QStringLiteral(" %1=%2").arg(m.plane).arg(m.admitted ? "ok" : "REFUSED");
            if (m.filters) masters += QStringLiteral("(f%1)").arg(m.filters);
            if (m.ignoredFilters) masters += QStringLiteral("(ignored%1)").arg(m.ignoredFilters);
        }
        out << QStringLiteral("masters:%1%2")
                   .arg(masters.isEmpty() ? " none" : masters)
                   .arg(w.scene.refusedParts ? QStringLiteral("  refused-parts=%1").arg(w.scene.refusedParts) : QString());
        QStringList incomplete;
        if (w.iconsUnfinished) incomplete << QStringLiteral("icons");
        if (w.entityDeferred) incomplete << QStringLiteral("entities");
        if (w.visibilityDeferred) incomplete << QStringLiteral("visibility");
        out << QStringLiteral("scene: composed=%1 published=%2 skipped=%3 incomplete=%4")
                   .arg(w.composed)
                   .arg(w.published)
                   .arg(s.skipped)
                   .arg(incomplete.isEmpty() ? QStringLiteral("no") : incomplete.join(','));
        out << QStringLiteral("icons(objects): ") + censusText(w.entityIcons);
        out << QStringLiteral("icons(turfs): ") + censusText(w.turfIcons);
        out << QStringLiteral("resources: list=%1 stored=%2 pending=%3 missing-now=%4 unverified=%5")
                   .arg(w.resList)
                   .arg(w.resStored)
                   .arg(w.resPending)
                   .arg(w.resMissing)
                   .arg(w.resUnverified);
         out << QStringLiteral("resource wire: declared=%1 expired=%2 expired-total=%3 re-declared-late=%4 retried=%5 gave-up=%6 xfer-timeouts=%7 data-frames=%8 offers=%9 oldest-unanswered-age=%10 outstanding-batch=%11 xfers-open=%12 last-data-age=%13 stored-bytes=%14 waiting-reads=%15")
                    .arg(w.resDeclared)
                    .arg(w.resExpired)
                    .arg(w.resExpiredTotal)
                    .arg(w.resSkipped)
                    .arg(w.resRetried)
                    .arg(w.resGaveUp)
                    .arg(w.resXferTimeouts)
                    .arg(w.resDataFrames)
                    .arg(w.resOffers)
                    .arg(w.resHasUnanswered ? QStringLiteral("%1s").arg(double(w.resOldestUnansweredAgeMs) / 1000.0, 0, 'f', 1)
                                             : QStringLiteral("-"))
                    .arg(w.resOutstandingBatchSize
                             ? QStringLiteral("%1/%2").arg(w.resOutstandingBatchSize).arg(w.resOutstandingUrgent ? "urgent" : "background")
                             : QStringLiteral("-"))
                    .arg(w.resXfersOpen)
                    .arg(w.resHasLastData ? QStringLiteral("%1s").arg(double(w.resLastDataAgeMs) / 1000.0, 0, 'f', 1)
                                          : QStringLiteral("-"))
                    .arg(w.resBytes)
                    .arg(w.resWaiting);
        if (!w.missingDetail.isEmpty()) out << QStringLiteral("missing icons: ") + w.missingDetail;
    } else {
        out << QStringLiteral("scene: no scene prepared yet");
    }
    if (g.have) {
        out << QStringLiteral("gui: backend=%1 view=%2x%3 submitted=%4 paints=%5 draws=%6 plan-refusals=%7 rejection=%8")
                   .arg(g.backend.isEmpty() ? QStringLiteral("?") : g.backend)
                   .arg(g.view.width())
                   .arg(g.view.height())
                   .arg(g.submitted)
                   .arg(g.paints)
                   .arg(g.draws)
                   .arg(g.planRefusals)
                   .arg(g.rejection.isEmpty() ? QStringLiteral("none") : g.rejection);
        out << QStringLiteral("float-surfaces=%1 refused-planes=%2%3")
                   .arg(g.floatSurfaces ? (g.floatFormat32 ? "yes(32-bit)" : "yes(16-bit)") : "NO")
                   .arg(g.refusedPlanes.isEmpty() ? QStringLiteral("none") : g.refusedPlanes)
                   .arg(!g.floatSurfaces && !g.refusedPlanes.isEmpty()
                            ? QStringLiteral("  <- a filtered plane master is refused without float surfaces: its plane is not drawn")
                            : QString());
        out << QStringLiteral("draw failures: skipped-sprites=%1 texture=%2 surface=%3 pipeline=%4 bindings=%5 | textures=%6 (%7 MB) "
                              "max-texture=%8 largest-failed=%9x%10 last=\"%11\"")
                   .arg(g.spritesSkipped)
                   .arg(g.textureFailures)
                   .arg(g.surfaceFailures)
                   .arg(g.pipelineFailures)
                   .arg(g.bindingFailures)
                   .arg(g.texturesLive)
                   .arg(double(g.textureBytes) / 1048576.0, 0, 'f', 1)
                   .arg(g.maxTexture)
                   .arg(g.largestFailedTexture.width())
                   .arg(g.largestFailedTexture.height())
                   .arg(g.lastAbort);
    } else {
        out << QStringLiteral("gui: no frame reported yet");
    }
    return out;
}

// What a change means: the scene's shape, the failures and the icon/resource counts. Not the eye, the frame counters or the
// time, which move every frame and would log every frame.
QString signature(const State& s) {
    const WorkerState& w = s.w;
    const GuiState& g = s.g;
    QString k;
    k += QStringLiteral("%1|").arg(w.have);
    for (const auto& [p, n] : w.scene.planes) k += QStringLiteral("%1:%2,").arg(p).arg(n);
    for (const auto& m : w.scene.masters) k += QStringLiteral("m%1%2%3%4,").arg(m.plane).arg(m.admitted).arg(m.filters).arg(m.ignoredFilters);
    k += QStringLiteral("r%1|").arg(w.scene.refusedParts);
    k += QStringLiteral("i%1%2%3|").arg(w.iconsUnfinished).arg(w.entityDeferred).arg(w.visibilityDeferred);
    for (const auto* c : {&w.entityIcons, &w.turfIcons}) {
        k += QStringLiteral("c%1,%2,").arg(c->entries).arg(c->ready);
        for (int i = 0; i < 13; ++i) k += QString::number(c->byStatus[i]) + ',';
    }
    k += QStringLiteral("|res%1,%2,%3,%4,%5,%6,%7,%8,%9,%10,%11|")
             .arg(w.resList)
             .arg(w.resStored)
             .arg(w.resPending)
             .arg(w.resMissing)
             .arg(w.resExpired)
             .arg(w.resExpiredTotal)
             .arg(w.resHasUnanswered)
             .arg(w.resOutstandingBatchSize)
             .arg(w.resOutstandingUrgent)
             .arg(w.resXfersOpen != 0)
             .arg(w.resHasLastData);
    k += QString::number(qHash(w.missingDetail));
    // Failure counters are cumulative and a frame that keeps failing moves them every frame: keep only whether each
    // kind of failure is present, so a sustained failure is reported once (and again on the heartbeat), not every gap.
    k += QStringLiteral("g%1,%2,%3,%4,%5,%6,%7,%8|%9")
             .arg(g.have)
             .arg(g.spritesSkipped ? 1 : 0)
             .arg(g.textureFailures ? 1 : 0)
             .arg(g.surfaceFailures ? 1 : 0)
             .arg(g.pipelineFailures ? 1 : 0)
             .arg(g.bindingFailures ? 1 : 0)
             .arg(g.planRefusals ? 1 : 0)
             .arg(g.rejection, g.backend + g.refusedPlanes + (g.floatSurfaces ? "f" : "n"));
    return k;
}

void persist(State& s, const QString& text) {
    if (s.persistPath.isEmpty()) return;
    QSaveFile f(s.persistPath);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(text.toUtf8());
    f.commit();
}

QString age(const State& s, int64_t now) {
    const double sec = double(now - s.updatedNs) / 1e9;
    return QStringLiteral("%1 s ago").arg(sec, 0, 'f', 1);
}

void maybeLog(State& s) {
    const int64_t now = nowNs(s);
    s.updatedNs = now;
    if (!s.startNs) s.startNs = now;
    const QString sig = signature(s);
    const bool changed = sig != s.lastSignature;
    const int64_t gap = now - s.lastLogNs;
    if (s.logged && !(changed && gap >= kChangeGapNs) && gap < kHeartbeatNs) return;
    s.logged = true;
    s.lastLogNs = now;
    s.lastSignature = sig;
    ++s.seq;
    const QStringList seg = build(s);
    const QString line = QStringLiteral("[mapdiag] #%1 +%2s %3%4")
                             .arg(s.seq)
                             .arg(double(now - s.startNs) / 1e9, 0, 'f', 0)
                             .arg(changed && s.seq > 1 ? QStringLiteral("(changed) ") : QString())
                             .arg(seg.join(QStringLiteral(" | ")));
    if (s.sink)
        s.sink(line);
    else
        std::fprintf(stderr, "%s\n", line.toUtf8().constData());
    persist(s, QStringLiteral("%1 (run %2)\n%3\n")
                   .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODate), QString::number(s.seq), seg.join('\n')));
}
}  // namespace

SceneSummary summarize(const MapSprites& sprites) {
    SceneSummary out;
    out.sprites = int(sprites.size());
    for (const MapSprite& s : sprites) {
        ++out.planes[s.plane];
        if (s.kind == MapSprite::Master) {
            MasterState m;
            m.plane = s.plane;
            if (s.planeEffects) {
                m.admitted = s.planeEffects->supported;
                m.filters = int(s.planeEffects->filters.size());
                m.ignoredFilters = int(s.planeEffects->ignoredFilters);
            }
            out.masters.push_back(m);
        } else if (s.planeEffects && !s.planeEffects->supported) {
            ++out.refusedParts;
        }
    }
    std::sort(out.masters.begin(), out.masters.end(), [](const MasterState& a, const MasterState& b) { return a.plane < b.plane; });
    return out;
}

void worker(const WorkerState& state) {
    std::lock_guard lock(mu());
    State& s = st();
    s.w = state;
    s.w.have = true;
    maybeLog(s);
}
void gui(const GuiState& state) {
    std::lock_guard lock(mu());
    State& s = st();
    s.g = state;
    s.g.have = true;
    maybeLog(s);
}
void noteSkipped() {
    std::lock_guard lock(mu());
    State& s = st();
    ++s.skipped;
    if (s.logged && nowNs(s) - s.lastLogNs >= kHeartbeatNs) maybeLog(s);  // a map that is never prepared still reports
}

QStringList segments() {
    std::lock_guard lock(mu());
    return build(st());
}
QString logLine() { return segments().join(QStringLiteral(" | ")); }
QString section() {
    std::lock_guard lock(mu());
    State& s = st();
    if (!s.w.have && !s.g.have) return {};
    return QStringLiteral("===== map diag (this run, latest snapshot %1) =====\n%2\n")
               .arg(age(s, nowNs(s)), build(s).join('\n'));
}
QString previousRunSection() {
    std::lock_guard lock(mu());
    const State& s = st();
    if (s.previous.trimmed().isEmpty()) return {};
    return QStringLiteral("===== map diag (previous run, its last snapshot) =====\n%1\n").arg(s.previous.trimmed());
}

void setPersistPath(const QString& path) {
    std::lock_guard lock(mu());
    State& s = st();
    if (s.persistPath == path) return;
    s.persistPath = path;
    s.previous.clear();
    if (path.isEmpty()) return;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) s.previous = QString::fromUtf8(f.read(16 * 1024));
}

void setClockForTest(std::function<int64_t()> clock) {
    std::lock_guard lock(mu());
    st().clock = std::move(clock);
}
void setSinkForTest(std::function<void(const QString&)> sink) {
    std::lock_guard lock(mu());
    st().sink = std::move(sink);
}
void resetForTest() {
    std::lock_guard lock(mu());
    st() = State{};
}

}  // namespace fugue::shell::mapdiag
