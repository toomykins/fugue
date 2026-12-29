// Live map diagnostics: what the worker prepared for the map and what the widget drew, in a form a bug report carries.
//
// The worker (app/sessionworker.cpp) reports each prepared scene, the map widget (shell/mapwidget.cpp) reports what it
// submitted and drew. Both feed one snapshot, which is
//   - logged to stderr as a single "[mapdiag] ..." line, at most once per kChangeGap when the counts changed and once per
//     kHeartbeat otherwise (so a long idle session does not push the log's other lines out);
//   - kept in memory and in <stateDir>/mapdiag.txt, so Logs -> Copy shows the latest of this run and the last of the previous
//     run at its top (app/androiddiag.cpp), even when the log's tail is all frame traces;
//   - shown by the map's metrics overlay.
// Nothing here carries a name, address or other personal data: counts, planes, resource ids and sizes.
#pragma once
#include <QSize>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>
#include "shell/iconcache.h"
#include "shell/mapsprite.h"

namespace fugue::shell::mapdiag {

inline constexpr int64_t kChangeGapNs = 1'000'000'000;
inline constexpr int64_t kHeartbeatNs = 15'000'000'000;

struct MasterState {
    int plane = 0;
    bool admitted = true;  // its plane effects were accepted; false: the plane is refused (drawn plain or not at all)
    int filters = 0, ignoredFilters = 0;
    bool operator==(const MasterState&) const = default;
};

// The part of a scene the diagnostics keep: sprites per plane, the masters and how many parts of the scene are refused.
struct SceneSummary {
    int sprites = 0;
    std::map<int, int> planes;
    std::vector<MasterState> masters;
    int refusedParts = 0;
    bool operator==(const SceneSummary&) const = default;
};
SceneSummary summarize(const MapSprites& sprites);

struct WorkerState {
    bool have = false;
    bool haveEye = false;
    int eyeX = 0, eyeY = 0, eyeZ = 0;
    uint32_t sight = 0;
    int seeInvisible = 0, seeInDark = 0;
    SceneSummary scene;
    IconCache::Census entityIcons, turfIcons;
    bool entityDeferred = false, iconsUnfinished = false, visibilityDeferred = false;
    uint64_t composed = 0, published = 0;
    uint64_t resList = 0, resStored = 0, resPending = 0, resMissing = 0, resUnverified = 0;
    uint64_t resDeclared = 0, resExpired = 0, resExpiredTotal = 0, resSkipped = 0, resWaiting = 0, resBytes = 0;
    uint64_t resDataFrames = 0, resOffers = 0, resOldestUnansweredAgeMs = 0, resLastDataAgeMs = 0;
    uint64_t resRetried = 0, resGaveUp = 0, resXferTimeouts = 0;
    bool resHasUnanswered = false, resOutstandingUrgent = false;
    bool resHasLastData = false;
    uint32_t resOutstandingBatchSize = 0;
    uint32_t resXfersOpen = 0;
    // Which atoms (by name) lack which icon file and where the pump has it ("id=.. ord=.. pump=.. x2 'a mob'"), at most
    // a dozen; empty when nothing the map asked for is missing.
    QString missingDetail;
};

struct GuiState {
    bool have = false;
    uint64_t submitted = 0, paints = 0;
    uint64_t draws = 0, planRefusals = 0;
    QString rejection;  // the composition plan's refusal, "" when none
    uint64_t spritesSkipped = 0, textureFailures = 0, surfaceFailures = 0, pipelineFailures = 0, bindingFailures = 0;
    uint64_t texturesLive = 0, textureBytes = 0;
    int maxTexture = 0;
    QSize largestFailedTexture, view;
    QString lastAbort, backend;
    // The device cannot render float surfaces, so a plane master with a filter is refused and its plane (stock's game plane:
    // walls, objects, mobs) is not drawn. refusedPlanes: the planes the latest plan refused, "-1,13".
    bool floatSurfaces = false, floatFormat32 = false;
    QString refusedPlanes;
};

// Reports. The worker calls worker() for every prepared scene (cheap: one pass over the sprites), the widget calls gui()
// about once a second. Either may log.
void worker(const WorkerState& state);
void gui(const GuiState& state);
// A scene preparation that did not run (nothing changed, or the pacing skipped it), counted into the next snapshot.
void noteSkipped();

// The latest snapshot, one segment per line / joined into the log line.
QStringList segments();
QString logLine();
// "===== map diag ... =====" followed by the segments, or "" before the first report. previousRunSection() is the last
// snapshot of the run before this one (from the file), "" when there is none.
QString section();
QString previousRunSection();

// <stateDir>/mapdiag.txt: read once (the previous run's last snapshot), then rewritten at each log line. "" disables it.
void setPersistPath(const QString& path);

// Tests: replace the clock (ns) and the log sink, and forget every report.
void setClockForTest(std::function<int64_t()> clock);
void setSinkForTest(std::function<void(const QString&)> sink);
void resetForTest();

}  // namespace fugue::shell::mapdiag
