// QRhi sprite resources are GUI-thread-only; the source draw list is immutable.
#pragma once
#include <QString>
#include "shell/mapsprite.h"
#include "shell/surfaceplan.h"
#include "shell/compositionmetrics.h"
#include <memory>

class QRhi;
class QRhiCommandBuffer;
class QRhiRenderPassDescriptor;
class QRhiResourceUpdateBatch;
class QRhiViewport;
namespace fugue::shell {
class CompositionPlan;
class SpriteRenderer {
public:
    // Full-plane reference is retained for exact native differential tests.
    explicit SpriteRenderer(bool boundedMaterials = true);
    ~SpriteRenderer();
    bool initialize(QRhi* rhi, QRhiRenderPassDescriptor* pass, int samples);
    // Returns uploaded texture bytes. Positions/tints use a separate dynamic vertex buffer. worldClip, in the source's
    // own pixels (its top left at 0,0), is where world sprites are drawn (mapWorldClip); screen objects are not cut.
    // worldView, in the same pixels, is the view (mapWorldView): a world sprite coloured by a colour matrix is drawn
    // stretched from it onto worldClip. Without it such sprites are only cut.
    uint64_t prepare(QRhiResourceUpdateBatch* updates, const MapSprites& sprites, QRect source,
                     std::optional<QRect> worldClip = {}, QRect worldView = {});
    // Consumes the updates, then records dependency-ordered plane/target passes.
    void renderOffscreen(QRhiCommandBuffer* cb, QRhiResourceUpdateBatch* updates);
    // Draws into the pass in progress, over the whole of viewport. The viewport is set here, after a pipeline is
    // bound: QRhi takes the scissor rectangle from a viewport only then, and Vulkan draws nothing without one.
    void draw(QRhiCommandBuffer* cb, const QRhiViewport& viewport);
    bool ready() const;
    // Resource/recording admission is separate from graph support. The presenter
    // publishes this only after composing the complete frame, never on failure.
    std::shared_ptr<const CompositionPlan> preparedPlan() const;
    // GUI-thread profiling window. CPU planning is part of, not additional to,
    // MapWidget's command-recording time. Execution counts describe the latest
    // complete plan; rejection/candidate counts describe the latest preparation.
    struct Stats {
        uint64_t preparations = 0, replays = 0, draws = 0, surfaces = 0;
        uint64_t requestedSurfaces = 0, planRefusals = 0;
        // Executed offscreen passes versus physical pool + final MAP storage.
        uint64_t passes = 0, surfaceBytes = 0, workPixels = 0, ignoredFilters = 0;
        PlanRejection rejection;
        CompositionMetrics composition;
        uint64_t candidatePasses = 0, reachablePasses = 0;
        QSize sourceSize;
        double prepareMs = 0;
        // Whole-run draw-side failures. A sprite whose resource fails is skipped, the
        // rest still draw: say which resource failed.
        uint64_t spritesSkipped = 0, textureFailures = 0, pipelineFailures = 0, bindingFailures = 0, surfaceFailures = 0;
        uint64_t texturesLive = 0, textureBytes = 0;
        int maxTexture = 0;
        QSize largestTexture;
        QString lastAbort;  // "texture 64x64 plane=-1 kind=0", ...
        // The device renders float surfaces (a filtered plane master needs them: without, its plane is refused and not
        // drawn at all), in 32 bits; the planes the latest plan refused, "-1,13".
        bool floatSurfaces = false, floatFormat32 = false;
        QString refusedPlanes;
    };
    Stats takeStats();

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    const bool boundedMaterials_;  // configuration survives QRhi resource recreation
};
}  // namespace fugue::shell
