#include "shell/gpubackend.h"
#include "shell/mapwidget.h"
#include "shell/mapdiag.h"
#include "shell/spriterenderer.h"
#ifdef Q_OS_ANDROID
#include "app/androiddiag.h"
#include <QTouchEvent>
#endif
#include <QFile>
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QProcess>
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
#include <QVulkanInstance>
#endif
#include <QApplication>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <cmath>
#include <QLabel>
#include <QTimer>
#include <QSurfaceFormat>
#include <QScreen>
#include <QStringList>
#include <QFontDatabase>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <utility>
#include <rhi/qrhi.h>
#ifdef Q_OS_MACOS
#include <rhi/qrhi_platform.h>
#endif

// Explicit reference keeps the shader resource object in the static shell library.
static void initMapResources() { Q_INIT_RESOURCE(mapshaders); }

namespace fugue::shell {
namespace {
#ifdef Q_OS_ANDROID
class AndroidMapScope {
public:
    explicit AndroidMapScope(const char* what)
        : exit_(QStringLiteral("[android] ") + QString::fromLatin1(what) + QStringLiteral(" exit")) {
        fugue::app::androidDiagCheckpoint(QStringLiteral("[android] ") + QString::fromLatin1(what) +
                                          QStringLiteral(" enter"));
    }
    ~AndroidMapScope() { fugue::app::androidDiagCheckpoint(exit_); }

private:
    QString exit_;
};
int g_androidRenderCount = 0;
int g_androidFrequentEventCount = 0;
const char* androidEventName(int type) {
    switch (type) {
        case QEvent::Paint: return "Paint";
        case QEvent::UpdateRequest: return "UpdateRequest";
        case QEvent::UpdateLater: return "UpdateLater";
        case QEvent::Show: return "Show";
        case QEvent::Hide: return "Hide";
        case QEvent::Resize: return "Resize";
        case QEvent::PlatformSurface: return "PlatformSurface";
        case QEvent::WindowActivate: return "WindowActivate";
        case QEvent::WindowDeactivate: return "WindowDeactivate";
        default: return "other";
    }
}
#endif
QShader shader(const char* path) {
    QFile f(QString::fromUtf8(path));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QShader::fromSerialized(f.readAll());
}
// OpenGL does not say what kind of device it is; Mesa's software renderers say so in the name.
bool drawsInSoftware(const QRhiDriverInfo& info) {
    if (info.deviceType == QRhiDriverInfo::CpuDevice) return true;
    const QByteArray name = info.deviceName.toLower();
    return name.contains("llvmpipe") || name.contains("softpipe") || name.contains("swrast") ||
           name.contains("software");
}
}  // namespace
#ifdef Q_OS_MACOS
bool metalAvailable() {
    QRhiMetalInitParams params;
    return QRhi::probe(QRhi::Metal, &params);
}
#endif
int gpuProbeChild(int& argc, char** argv) {
    settleGpuBackend();  // applies the software device's variables before any driver loads
    QGuiApplication app(argc, argv);
    const QByteArray api = gpuApi();
    std::unique_ptr<QRhi> rhi;
    if (api == "opengl") {
        QRhiGles2InitParams params;
        params.fallbackSurface = QRhiGles2InitParams::newFallbackSurface();
        rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
        const int result = rhi ? 0 : 1;
        rhi.reset();  // before its surface goes
        delete params.fallbackSurface;
        return result;
    } else if (api == "vulkan") {
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
        QVulkanInstance instance;
        if (!instance.create()) return 1;
        QRhiVulkanInitParams params;
        params.inst = &instance;
        rhi.reset(QRhi::create(QRhi::Vulkan, &params));
        // Hardware Vulkan only: a GPU without a Vulkan driver can still list Mesa's lavapipe, and drawing in software
        // there would beat the hardware OpenGL candidate after it.
        const bool lavapipeAsHardware =
            rhi && qgetenv("FUGUE_GPU_BACKEND") == "vulkan" && drawsInSoftware(rhi->driverInfo());
        const int result = rhi && !lavapipeAsHardware ? 0 : 1;
        rhi.reset();  // before the instance goes
        return result;
#else
        return 1;  // this Qt was built without Vulkan
#endif
    } else {
        return 0;  // no probe for this API here
    }
    return rhi ? 0 : 1;
}
bool gpuBackendWorks(const QByteArray& backend) {
#ifdef Q_OS_ANDROID
    Q_UNUSED(backend);
    return true;  // no /proc/self/exe probe on Android; settleGpuBackend forces opengl
#else
    QProcess child;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("FUGUE_GPU_PROBE", "1");
    env.insert("FUGUE_GPU_BACKEND", QString::fromLatin1(backend));
    child.setProcessEnvironment(env);
    child.setProgram(QStringLiteral("/proc/self/exe"));
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start();
    const bool ok = child.waitForFinished(20000) && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0;
    if (child.state() != QProcess::NotRunning) child.kill();
    if (!ok) qInfo("graphics probe: %s unusable", backend.constData());
    return ok;
#endif
}
MapWidget::MapWidget(QWidget* parent) : QRhiWidget(parent) {
    // FUGUE_GPU_BACKEND picks the map's graphics API; start-up has settled it and Qt's own variable on one backend
    // (shell/gpubackend.h). Qt's variable alone does not move a QRhiWidget.
    const QByteArray backend = gpuApi();
    if (backend == "opengl")
        setApi(QRhiWidget::Api::OpenGL);
    else if (backend == "d3d11")
        setApi(QRhiWidget::Api::Direct3D11);
    else if (backend == "metal")
        setApi(QRhiWidget::Api::Metal);
    else if (backend == "vulkan")
        setApi(QRhiWidget::Api::Vulkan);
    initMapResources();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    connect(this, &QRhiWidget::renderFailed, this, [this] {
        qWarning("MapWidget: the graphics device could not be created or was lost (backend %s)",
                 qgetenv("FUGUE_GPU_BACKEND").constData());
        notify(QStringLiteral("The map could not be drawn: the graphics device (%1) could not be created. Try "
                              "FUGUE_GPU_BACKEND with another backend, e.g. opengl-llvmpipe.")
                   .arg(QString::fromLatin1(qgetenv("FUGUE_GPU_BACKEND"))),
               true);
    });
#endif
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
#ifdef Q_OS_ANDROID
    setAttribute(Qt::WA_AcceptTouchEvents);
    touchTimer_ = new QTimer(this);
    touchTimer_->setSingleShot(true);
    touchTimer_->setTimerType(Qt::PreciseTimer);
    touchTimer_->setInterval(500);
    connect(touchTimer_, &QTimer::timeout, this, &MapWidget::touchLongPress);
#endif
    overlay_ = new QLabel(this);
    overlay_->setObjectName("mapPerformanceOverlay");
    overlay_->setAttribute(Qt::WA_TransparentForMouseEvents);
    overlay_->setFocusPolicy(Qt::NoFocus);
    overlay_->setTextFormat(Qt::RichText);
    QFont metricsFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    metricsFont.setPointSizeF(9);
    overlay_->setFont(metricsFont);
    overlay_->setStyleSheet(
        "QLabel { color: #e8edf2; background-color: rgba(12, 16, 22, 220); "
        "border: 1px solid rgba(255, 255, 255, 35); border-radius: 4px; padding: 8px; }");
    overlay_->hide();
    auto* timer = new QTimer(this);
    timer->setInterval(1000);
    connect(timer, &QTimer::timeout, this, &MapWidget::refreshMetrics);
    timer->start();
    // Emitted once the top-level window has composed the frame and handed it on for display: a frame shown.
    connect(this, &QRhiWidget::frameSubmitted, this, [this] {
        metrics_->submitted(submittedTiming_);
        submittedTiming_ = {};
        // Re-pick a stationary cursor after natural submissions, using only the
        // immutable input frame installed by render(). No rendering is requested. Stock 516.1689 picks a still
        // pointer again as the map changes under it, a gliding atom frame by frame (tests/data/hover-world).
        if (hoverInside_ && hoverArmed_ && !hoverQueued_) {
            hoverQueued_ = true;
            QTimer::singleShot(0, this, [this] {
                hoverQueued_ = false;
                refreshHover();
            });
        }
    });
}
void MapWidget::setMetricsVisible(bool visible) {
    overlay_->setVisible(visible);
    refreshMetrics();
    overlay_->raise();
}
bool MapWidget::metricsVisible() const { return !overlay_->isHidden(); }
void MapWidget::refreshMetrics() {
    const auto s = metrics_->snapshot();  // consume windows even while the overlay is hidden
    static const bool traceFrames = std::getenv("FUGUE_FRAME_TRACE") != nullptr;
    const auto plan = spriteRenderer_ ? spriteRenderer_->takeStats() : SpriteRenderer::Stats{};
    if (defaultMap_ && isVisible()) {  // the live-map diagnostics: what was submitted and drawn (shell/mapdiag.h)
        mapdiag::GuiState g;
        const auto totals = metrics_->totals();
        g.submitted = totals.submitted;
        g.paints = paints_;
        g.draws = plan.draws;
        g.planRefusals = planRefusalsTotal_ += plan.planRefusals;
        if (plan.rejection.reason != PlanRejection::None) g.rejection = QString::fromLatin1(plan.rejection.name());
        g.spritesSkipped = plan.spritesSkipped;
        g.floatSurfaces = plan.floatSurfaces;
        g.floatFormat32 = plan.floatFormat32;
        g.refusedPlanes = plan.refusedPlanes;
        g.textureFailures = plan.textureFailures;
        g.surfaceFailures = plan.surfaceFailures;
        g.pipelineFailures = plan.pipelineFailures;
        g.bindingFailures = plan.bindingFailures;
        g.texturesLive = plan.texturesLive;
        g.textureBytes = plan.textureBytes;
        g.maxTexture = plan.maxTexture;
        g.largestFailedTexture = plan.largestTexture;
        g.lastAbort = plan.lastAbort;
        g.view = size();
        g.backend = rhi() ? QString::fromLatin1(rhi()->backendName()) : QString();
        mapdiag::gui(g);
    }
    if (traceFrames) {
        std::set<qint64> textures;
        for (const auto& sprite : sprites_) textures.insert(sprite.image.cacheKey());
        std::fprintf(stderr,
                     "[render-trace] view=%dx%d sprites=%lld textures=%zu shown/s=%.1f record=%.3fms "
                     "record-p95=%.3fms qt-submit=%.3fms upload=%.3fMB/s queue=%.3fms\n",
                     viewSize_.width(), viewSize_.height(), static_cast<long long>(sprites_.size()), textures.size(),
                     s.submittedPerSecond, s.recording.average, s.recording.p95, s.qtSubmitWait.average,
                     s.uploadMBPerSecond, s.queue.average);
        std::fprintf(
            stderr,
            "[render-plan] preparations=%llu replays=%llu prepare=%.3fms draws=%llu surfaces=%llu "
            "requested-surfaces=%llu plan-refusals=%llu passes=%llu surface-bytes=%llu work-pixels=%llu "
            "ignored-filters=%llu\n",
            static_cast<unsigned long long>(plan.preparations), static_cast<unsigned long long>(plan.replays),
            plan.preparations ? plan.prepareMs / plan.preparations : 0, static_cast<unsigned long long>(plan.draws),
            static_cast<unsigned long long>(plan.surfaces), static_cast<unsigned long long>(plan.requestedSurfaces),
            static_cast<unsigned long long>(plan.planRefusals), static_cast<unsigned long long>(plan.passes),
            static_cast<unsigned long long>(plan.surfaceBytes), static_cast<unsigned long long>(plan.workPixels),
            static_cast<unsigned long long>(plan.ignoredFilters));
        if (plan.composition.available)
            for (const auto& row : plan.composition.rows())
                std::fprintf(stderr, "[render-budget] %s=%llu/%llu warning=%d\n", row.label,
                             static_cast<unsigned long long>(row.value), static_cast<unsigned long long>(row.cap),
                             int(row.value > row.cap));
        if (plan.rejection.reason != PlanRejection::None)
            std::fprintf(stderr,
                         "[render-rejection] reason=%s observed=%llu limit=%llu pass=%d source=%dx%d "
                         "candidate-passes=%llu reachable-passes=%llu\n",
                         plan.rejection.name(), static_cast<unsigned long long>(plan.rejection.observed),
                         static_cast<unsigned long long>(plan.rejection.limit), plan.rejection.pass,
                         plan.sourceSize.width(), plan.sourceSize.height(),
                         static_cast<unsigned long long>(plan.candidatePasses),
                         static_cast<unsigned long long>(plan.reachablePasses));
    }
    if (!metricsVisible()) return;
    auto number = [](double value) { return QString::number(value, 'f', 1); };
    auto pair = [](const QString& left, const QString& value, const QString& right, const QString& other) {
        return QString("%1 %2  %3 %4").arg(left, -8).arg(value, 9).arg(right, -9).arg(other, 9);
    };
    auto row = [](const QString& label, const QString& average, const QString& p95) {
        return QString("%1 %2 %3").arg(label, -19).arg(average, 9).arg(p95, 10);
    };
    auto timing = [&](const QString& label, const MapMetrics::Timing& t) {
        return row(label, t.available ? number(t.average) : "--", t.available ? number(t.p95) : "--");
    };
    const QScreen* display = screen();
    const QString refresh = display && display->refreshRate() > 0 ? number(display->refreshRate()) : "--";
    const auto summary =
        QStringList{"PERFORMANCE",
                    pair("Target", number(s.targetFps) + " FPS", "Display", refresh + " Hz"),
                    pair("Map", number(s.mapsPerSecond) + "/s", "Shown", number(s.submittedPerSecond) + "/s"),
                    "",
                    row("TIME (ms)", "AVG", "P95"),
                    timing("Compose", s.compose),
                    timing("Update latency", s.latency),
                    timing("GUI queue", s.queue),
                    timing("Render wait", s.renderWait),
                    timing("Render to submit", s.submit),
                    timing("Command recording", s.recording),
                    timing("Qt submission wait", s.qtSubmitWait),
                    "",
                    pair("Replaced", number(s.overwrittenPerSecond) + "/s", "Pending", QString::number(s.pending)),
                    pair("Missed", number(s.missedPerSecond) + "/s", "Upload", number(s.uploadMBPerSecond) + " MB/s")}
            .join('\n')
            .toHtmlEscaped();
    overlay_->setText("<pre style=\"margin:0\">" + summary + "\n\n" + plan.composition.html() + "\n\nMAP DIAG\n" +
                      mapdiag::segments().join('\n').toHtmlEscaped() + "</pre>");
    placeMetrics();
}
void MapWidget::placeMetrics() {
    overlay_->adjustSize();
    overlay_->resize(std::min(overlay_->width(), std::max(0, width() - 16)),
                     std::min(overlay_->height(), std::max(0, height() - 16)));
    overlay_->move(8, 8);
}
void MapWidget::resizeEvent(QResizeEvent* event) {
#ifdef Q_OS_ANDROID
    fugue::app::androidDiagCheckpoint(QStringLiteral("[android] MapWidget resizeEvent enter %1x%2")
                                          .arg(event->size().width())
                                          .arg(event->size().height()));
#endif
    QRhiWidget::resizeEvent(event);
    placeMetrics();
    if (presentationChanged) presentationChanged();
#ifdef Q_OS_ANDROID
    fugue::app::androidDiagCheckpoint(QStringLiteral("[android] MapWidget resizeEvent exit"));
#endif
}
QString MapWidget::createdBackend() const { return rhi() ? QString::fromLatin1(rhi()->backendName()) : QString(); }
MapWidget::~MapWidget() {
    // Retire queued input without calling a handler whose owner may also be
    // tearing down (e.g. a skin rebuild). The worker rejects the expired fence.
    inputSurface_.reset();
    presses_.clear();
    releaseResources();
}
void MapWidget::setPresentationSettings(MapPresentationSettings settings) {
    if (settings_ == settings) return;
    settings_ = settings;
    update();  // settled scenes need no new worker publication
    if (presentationChanged) presentationChanged();
}
MapPresentation MapWidget::presentation() const {
    const int tile = geometry_.tile > 0
                         ? geometry_.tile
                         : (!source_.isEmpty() && viewSize_.width() > 0 ? source_.width() / viewSize_.width() : 32);
    const QSize scene = source_.isEmpty() ? viewSize_ * tile : source_.size();
    return mapPresentation(size(), scene, tile, settings_);
}
QSize MapWidget::presentedViewSize() const { return presentation().destination.size().toSize(); }
QPointF MapWidget::presentedCenter() const { return presentation().destination.center(); }
QPointF MapWidget::sceneToWidget(QPointF scenePixel) const {
    const auto placement = presentation();
    return placement.destination.topLeft() + scenePixel * placement.scale;
}
QImage MapWidget::screenshot(QString* error) {
    if (error) error->clear();
    auto fail = [&](const QString& why) -> QImage {
        if (error) *error = why;
        return {};
    };
    // inputPlan_ is installed only after a complete composition and cleared on
    // resource/session replacement or rejected frames. Never read stale pixels.
    if (!inputPlan_ || !sceneTexture_ || !resourceRhi_ || viewSize_.isEmpty())
        return fail(QStringLiteral("no complete map frame to capture"));
    if (resourceRhi_->isRecordingFrame()) return fail(QStringLiteral("map frame recording is in progress"));
    QRhiCommandBuffer* cb = nullptr;
    if (resourceRhi_->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
        return fail(QStringLiteral("cannot begin screenshot readback"));
    QRhiReadbackResult result;
    bool completed = false;
    result.completed = [&] { completed = true; };
    auto* updates = resourceRhi_->nextResourceUpdateBatch();
    updates->readBackTexture(QRhiReadbackDescription(sceneTexture_.get()), &result);
    cb->resourceUpdate(updates);
    // Offscreen submission waits for readbacks: the result and callback can
    // safely live on this stack. Only an explicit screenshot pays this cost.
    const auto status = resourceRhi_->endOffscreenFrame();
    if (status != QRhi::FrameOpSuccess || !completed || result.format != QRhiTexture::RGBA8 ||
        result.pixelSize.isEmpty() ||
        result.data.size() != qint64(result.pixelSize.width()) * result.pixelSize.height() * 4)
        return fail(QStringLiteral("map screenshot readback failed"));
    // Scene rendering already corrects framebuffer Y orientation on OpenGL.
    // Copy before the readback storage dies; native pixels have DPR 1.
    return QImage(reinterpret_cast<const uchar*>(result.data.constData()), result.pixelSize.width(),
                  result.pixelSize.height(), QImage::Format_RGBA8888)
        .copy();
}
void MapWidget::setViewSize(QSize size) {
    if (size.width() <= 0 || size.height() <= 0) size = QSize(0, 0);
    if (size == viewSize_) return;
    viewSize_ = size;
    update();
}
void MapWidget::setMailbox(std::shared_ptr<MapMailbox> mailbox) {
    cancelGestures();
    leaveHover();
    inputSurface_ = std::make_shared<const uint8_t>(0);
    inputGeometry_ = {};
    inputView_ = {};
    inputSource_ = {};
    inputDestination_ = {};
    inputPlan_.reset();
    mailbox_ = std::move(mailbox);
    renderedSequence_ = 0;
    pendingTiming_ = submittedTiming_ = {};
    requestMapFrame();
}
void MapWidget::requestMapFrame() {
    if (!mailbox_ || !mailbox_->newerThan(renderedSequence_)) return;
    // Without vsync (Vulkan on Wayland, app/main.cpp) nothing holds redraws to the display: the worker publishes up to
    // its own rate (100 a second), and every frame past the screen's refresh is drawn and never seen, which with a
    // software device is CPU spent for nothing. Redraw at most once per refresh; the newest frame waits for the next.
    if (QSurfaceFormat::defaultFormat().swapInterval() != 0) {
        update();
        return;
    }
    const QScreen* display = screen();
    const double hz = display && display->refreshRate() > 0 ? display->refreshRate() : 60;
    const int64_t now = MapMetrics::nowNs();
    const int64_t wait = lastRedrawNs_ + int64_t(1e9 / hz) - now;
    if (wait <= 0) {
        lastRedrawNs_ = now;
        update();
    } else if (!redrawQueued_) {
        redrawQueued_ = true;
        QTimer::singleShot(std::chrono::milliseconds((wait + 999'999) / 1'000'000), Qt::PreciseTimer, this, [this] {
            redrawQueued_ = false;
            requestMapFrame();
        });
    }
}
void MapWidget::applyFrame(const QImage& terrain, const QRect& source, MapMetrics::FrameTiming timing) {
    if (image_.cacheKey() != terrain.cacheKey()) {
        image_ = terrain;
        imageDirty_ = true;
    }
    source_ = source;
    pendingTiming_ = timing;
}
void MapWidget::setInputHandler(QString control, bool defaultMap, std::function<void(const MapPointer&)> handler) {
    cancelGestures();
    leaveHover();
    inputSurface_ = std::make_shared<const uint8_t>(0);
    control_ = std::move(control);
    defaultMap_ = defaultMap;
    input_ = std::move(handler);
}
std::optional<MapPointer> MapWidget::pointerAt(QPointF position, QPoint global, Qt::KeyboardModifiers mods,
                                               Qt::MouseButton button) const {
    if (!inputPlan_) return {};
    auto p = mapPointerAtPresentation(position, inputDestination_, inputView_, inputSource_, inputGeometry_, control_,
                                      defaultMap_, {}, inputPlan_);
    if (!p) return {};
    p->surface = inputSurface_;
    p->global = global;
    p->click.button = button == Qt::LeftButton     ? "left"
                      : button == Qt::RightButton  ? "right"
                      : button == Qt::MiddleButton ? "middle"
                                                   : "";
    p->click.mods = {bool(mods & Qt::ControlModifier), bool(mods & Qt::ShiftModifier), bool(mods & Qt::AltModifier)};
    return p;
}
void MapWidget::refreshHover() {
    // Stock defers hover during a button gesture; Drag/Drop themselves update
    // server hover ownership. A popup must not manufacture Exit/Enter callbacks.
    if (!hoverInside_ || !input_ || !presses_.isEmpty() || QApplication::activePopupWidget()) return;
    const auto global = QCursor::pos();
    auto p = pointerAt(mapFromGlobal(global), global, QApplication::keyboardModifiers(), Qt::NoButton);
    if (!p) {
        leaveHover();
        return;
    }
    // Empty space inside the map, where nothing is drawn, is a pick naming no atom, with the control and screen-loc, as
    // over the letterbox: no turf without an icon is named (stock 516.1689, tests/data/hover-world extra void1).
    // Every pick goes to the session, which alone keeps what the pointer was last over (MapHover) and reports only
    // what changes it.
    p->kind = MapPointer::Hover;
    input_(*p);
}
void MapWidget::popupClosing() {
    closedPopupTimer_.invalidate();
    if (QApplication::mouseButtons() & Qt::RightButton) closedPopupTimer_.start();
}
void MapWidget::popupClosed() {
    // The pointer is picked again as soon as the menu closes (mapMenuClosed has stock's rule).
    if (!input_) return;
    const auto buttons = QApplication::mouseButtons();
    middleFromMenu_ = (buttons & Qt::MiddleButton) && !presses_.contains(int(Qt::MiddleButton));
    const auto global = QCursor::pos();
    const QPoint local = mapFromGlobal(global);
    // Every map hears of the menu closing; the one under the pointer reports.
    bool overMap = false;
    for (auto* w = QApplication::widgetAt(global); w && !overMap; w = w->parentWidget())
        overMap = dynamic_cast<MapWidget*>(w);
    const auto closed =
        mapMenuClosed(buttons & Qt::LeftButton, buttons & Qt::RightButton, buttons & Qt::MiddleButton, overMap);
    if (closed == MapMenuClosed::Nothing || !isVisible() || !rect().contains(local)) return;
    auto p = pointerAt(local, global, QApplication::keyboardModifiers(),
                       closed == MapMenuClosed::PickRight    ? Qt::RightButton
                       : closed == MapMenuClosed::PickMiddle ? Qt::MiddleButton
                                                             : Qt::NoButton);
    if (!p) {
        // Over this map, outside its picture: what a move there would report.
        sendUnpicked(MapPointer::Leave);
        return;
    }
    hoverInside_ = true;
    p->kind = MapPointer::Hover;
    input_(*p);
}
void MapWidget::leaveHover() {
    if (!presses_.isEmpty() || QApplication::activePopupWidget()) return;
    sendUnpicked(MapPointer::Leave);
}
void MapWidget::sendUnpicked(MapPointer::Kind kind) {
    if (!input_) return;
    MapPointer p;
    p.kind = kind;
    p.session = inputGeometry_.session;
    p.z = inputGeometry_.z;
    p.surface = inputSurface_;
    p.fromDefaultMap = defaultMap_;
    p.click.over = p.click.loc = proto::enc::nullRef();
    input_(p);
}
bool MapWidget::event(QEvent* e) {
#ifdef Q_OS_ANDROID
    const QEvent::Type t = e->type();
    const bool important = t == QEvent::Show || t == QEvent::Hide || t == QEvent::Resize ||
                           t == QEvent::PlatformSurface || t == QEvent::WindowActivate ||
                           t == QEvent::WindowDeactivate;
    const bool frequent = t == QEvent::Paint || t == QEvent::UpdateRequest || t == QEvent::UpdateLater;
    bool traceEvent = important;
    if (!important && frequent) {
        ++g_androidFrequentEventCount;
        traceEvent = g_androidFrequentEventCount <= 20 || (g_androidFrequentEventCount % 60 == 0);
    }
    struct AndroidEventScope {
        bool on;
        ~AndroidEventScope() {
            if (on) fugue::app::androidDiagCheckpoint(QStringLiteral("[android] MapWidget event exit"));
        }
    } androidEventScope{traceEvent};
    if (traceEvent)
        fugue::app::androidDiagCheckpoint(QStringLiteral("[android] MapWidget event enter type=%1 %2")
                                              .arg(int(t))
                                              .arg(QString::fromLatin1(androidEventName(int(t)))));
#endif
#ifdef Q_OS_ANDROID
    if (e->type() == QEvent::TouchBegin || e->type() == QEvent::TouchUpdate ||
        e->type() == QEvent::TouchEnd || e->type() == QEvent::TouchCancel) {
        touchEvent(static_cast<QTouchEvent*>(e));
        return true;
    }
#endif
    if (e->type() == QEvent::FocusOut || e->type() == QEvent::WindowDeactivate || e->type() == QEvent::UngrabMouse)
        cancelGestures();
    return QRhiWidget::event(e);
}
void MapWidget::cancelGestures() {
#ifdef Q_OS_ANDROID
    resetTouchState();
#endif
    const auto presses = std::exchange(presses_, {});
    if (!presses.isEmpty()) hoverArmed_ = false;
    for (const auto& press : presses)
        if (input_) {
            auto p = *press.source;
            p.kind = MapPointer::Up;
            p.source = press.source;
            p.outside = true;
            p.click.over = p.click.loc = proto::enc::nullRef();
            p.screen = false;
            p.haveAtomKey = false;
            p.targetIdentity = 0;
            p.visHit.reset();
            p.imageId = 0;
            p.imageIdentity = 0;
            input_(p);  // balance Down, never synthesize Click/Drop on cancellation
        }
}
std::optional<MapPointer> MapWidget::gesturePointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods,
                                                    Qt::MouseButton button, const MapPointer& source) const {
    if (source.session != inputGeometry_.session || source.z != inputGeometry_.z) return {};
    if (rect().contains(position.toPoint()))
        return pointerAt(position, global, mods, button);
    auto p = source;
    p.outside = true;
    p.click.over = p.click.loc = proto::enc::nullRef();
    p.screen = false;
    p.haveAtomKey = false;
    p.targetIdentity = 0;
    p.visHit.reset();
    p.imageId = 0;
    p.imageIdentity = 0;
    p.global = global;
    p.click.locStr.clear();
    p.click.control.clear();
    p.click.mods = {bool(mods & Qt::ControlModifier), bool(mods & Qt::ShiftModifier),
                    bool(mods & Qt::AltModifier)};
    for (auto* w = QApplication::widgetAt(p.global); w && w->window() == window(); w = w->parentWidget()) {
        const auto control = w->property("fugueControl").toString();
        if (!control.isEmpty()) {
            p.click.control = control.toStdString();
            // Another map is a map, not just a control: what is under the pointer there is the target, and its empty
            // area is named by the map's full id as the location (stock 516.1689: a drag released on a second map's
            // empty area reaches MouseUp and MouseDrop with that map as over_control).
            if (auto* other = dynamic_cast<MapWidget*>(w); other && other != this) {
                if (auto hit = other->pointerAt(other->mapFromGlobal(p.global), p.global, mods, button);
                    hit && !hit->renderedScene.isEmpty())
                    return hit;
                p.click.locStr = p.click.control;  // a map with no picture: all of it is its empty area
            }
            break;
        }
    }
    return p;
}
void MapWidget::moveGestures(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButtons buttons) {
    for (auto it = presses_.begin(); it != presses_.end();) {
        auto& press = it.value();
        if (!(buttons & Qt::MouseButton(it.key()))) {
            ++it;
            continue;
        }
        auto p = gesturePointer(position, global, mods, Qt::MouseButton(it.key()), *press.source);
        if (!p) {  // the scene changed under the button: no drag steps, the release ends it (mouseReleaseEvent)
            ++it;
            continue;
        }
        // Straight from the map to outside every window, the step still names the last cell dragged over, with the
        // press's pixel in it (stock 516.1689: "screen-loc=9:16,12:16").
        if (p->outside && p->click.control.empty() && !press.last.outside &&
            press.last.click.control == press.source->click.control) {
            p->click.screenX = press.last.click.screenX;
            p->click.screenY = press.last.click.screenY;
            p->dragCell = true;
        }
        // Stock reports target transitions, not a pixel-distance threshold or
        // every icon-coordinate change. A return to the source remains a drag.
        if (!sameMapTarget(press.last, *p)) {
            press.dragged = true;
            press.last = *p;
            p->kind = MapPointer::Drag;
            p->source = press.source;
            if (input_) input_(*p);
        }
        ++it;
    }
}
void MapWidget::pressPointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButton button) {
    if (!input_ ||
        (button != Qt::LeftButton && button != Qt::RightButton && button != Qt::MiddleButton))
        return;
    // A right press while the middle button is held does nothing, nor does its release: no MouseDown, no menu (stock
    // 516.1689, tests/data/hover-world round3 mmidbefore).
    if (button == Qt::RightButton && presses_.contains(int(Qt::MiddleButton))) return;
    if (button == Qt::MiddleButton) middleFromMenu_ = false;
    setFocus(Qt::MouseFocusReason);
    if (auto p = pointerAt(position, global, mods, button);
        p && (!p->backgroundHidden || (button == Qt::RightButton && p->insideScene))) {
        // A menu-only footprint has no alpha hit. The worker still rejects its
        // Down/Up and popup-disabled Click; popup candidates validate separately.
        p->kind = MapPointer::Down;
        // The popup's own mouse grab delivers the press that closed it right after it hides.
        p->closedPopup =
            button == Qt::RightButton && closedPopupTimer_.isValid() && closedPopupTimer_.elapsed() < 250;
        closedPopupTimer_.invalidate();
        presses_[int(button)] = {std::make_shared<const MapPointer>(*p), *p};
        input_(*p);
    }
}
bool MapWidget::releasePointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButton button) {
    const int key = int(button);
    // The middle press the verb menu took is released as if pressed where it is released.
    if (input_ && button == Qt::MiddleButton && !presses_.contains(key) &&
        std::exchange(middleFromMenu_, false))
        if (auto p = pointerAt(position, global, mods, button); p && !p->backgroundHidden) {
            p->kind = MapPointer::Down;
            presses_[key] = {std::make_shared<const MapPointer>(*p), *p};
        }
    if (!input_ || !presses_.contains(key)) return false;
    const auto press = presses_.take(key);
    // Stock 516.1689 forgets what the pointer was over at any release, click or drop: the next move reports the atom
    // under it again, even the same one at the same pixel, and leaving before any move reports nothing.
    // The session forgets at the Up it gets, or at a bare Released when the release names nothing.
    hoverArmed_ = false;
    bool upSent = false;
    if (auto p = gesturePointer(position, global, mods, button, *press.source)) {
        upSent = true;
        p->source = press.source;
        p->kind = MapPointer::Up;
        input_(*p);
        if (press.dragged || !sameMapTarget(*press.source, *p)) {
            p->kind = MapPointer::Drop;
            input_(*p);
        } else if (!p->outside) {
            p->kind = press.dbl ? MapPointer::DoubleClick : MapPointer::Click;
            input_(*p);
        }
    } else if (press.source->session == inputGeometry_.session &&
               rect().contains(position.toPoint())) {
        // The map moved to another z under the held button. The release is then an ordinary one on what is under the
        // pointer now, and a click on it (stock 516.1689: pressed on an obj whose MouseDown moves the mob to another z,
        // the release reaches MouseUp and Click of the turf there). Nothing of the old scene is named.
        if (auto p = pointerAt(position, global, mods, button); p && !p->backgroundHidden) {
            upSent = true;
            p->kind = MapPointer::Up;
            input_(*p);
            p->kind = MapPointer::Click;
            input_(*p);
        }
    }
    if (!upSent) sendUnpicked(MapPointer::Released);
    return true;
}
void MapWidget::mouseMoveEvent(QMouseEvent* e) {
    moveGestures(e->position(), e->globalPosition().toPoint(), e->modifiers(), e->buttons());
    hoverInside_ = rect().contains(e->position().toPoint());
    hoverArmed_ = hoverInside_;
    if (hoverInside_)
        refreshHover();
    else
        leaveHover();
    e->accept();
}
void MapWidget::enterEvent(QEnterEvent* e) {
    QRhiWidget::enterEvent(e);
    hoverInside_ = hoverArmed_ = true;
    refreshHover();
}
void MapWidget::leaveEvent(QEvent* e) {
    hoverInside_ = false;
    // Stock 516.1689 (tests/data/hover-world extra m2jump, st1, m2vis): a control the pointer leaves says so after the
    // control it went to has reported. Straight from one map onto another, the second names its atom and then the
    // leave of the first clears the record the session's maps share: the server exits that atom at once and enters it
    // again at the next move. Qt delivers this leave before the other map's enter and move, hence the delay.
    QTimer::singleShot(0, this, [this] {
        if (!hoverInside_) leaveHover();
    });
    QRhiWidget::leaveEvent(e);
}
void MapWidget::hideEvent(QHideEvent* e) {
    cancelGestures();
    hoverInside_ = false;
    leaveHover();
    QRhiWidget::hideEvent(e);
}
void MapWidget::mousePressEvent(QMouseEvent* e) {
    if (!input_ ||
        (e->button() != Qt::LeftButton && e->button() != Qt::RightButton && e->button() != Qt::MiddleButton)) {
        QRhiWidget::mousePressEvent(e);
        return;
    }
    pressPointer(e->position(), e->globalPosition().toPoint(), e->modifiers(), e->button());
    e->accept();
}
void MapWidget::mouseDoubleClickEvent(QMouseEvent* e) {
    mousePressEvent(e);
    if (auto it = presses_.find(int(e->button())); it != presses_.end()) it->dbl = true;
}
void MapWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (!releasePointer(e->position(), e->globalPosition().toPoint(), e->modifiers(), e->button())) {
        QRhiWidget::mouseReleaseEvent(e);
        return;
    }
    e->accept();
}
void MapWidget::wheelEvent(QWheelEvent* e) {
    Qt::MouseButton button = e->buttons() & Qt::LeftButton     ? Qt::LeftButton
                             : e->buttons() & Qt::RightButton  ? Qt::RightButton
                             : e->buttons() & Qt::MiddleButton ? Qt::MiddleButton
                                                               : Qt::NoButton;
    auto p = pointerAt(e->position(), e->globalPosition().toPoint(), e->modifiers(), button);
    if (!input_ || !p) {
        e->ignore();
        return;
    }
    // Retain sub-notch deltas from high-resolution wheels. Pixel-only touchpads
    // use 40 logical pixels per notch; do not mix angle and pixel deltas.
    wheelRemainder_ += !e->angleDelta().isNull() ? QPointF(e->angleDelta()) / 120.0 : QPointF(e->pixelDelta()) / 40.0;
    int x = std::clamp(int(std::trunc(wheelRemainder_.x())), -64, 64);
    int y = std::clamp(int(std::trunc(wheelRemainder_.y())), -64, 64);
    wheelRemainder_ -= QPointF(x, y);
    p->kind = MapPointer::Wheel;
    while (x || y) {
        // One report per notch, with Windows' own delta of 120 (stock 516.1689: MouseWheel gets delta_y 120).
        const int stepX = x ? (x > 0 ? 1 : -1) : 0, stepY = y ? (y > 0 ? 1 : -1) : 0;
        p->dx = 120.0f * stepX;
        p->dy = 120.0f * stepY;
        input_(*p);
        x -= stepX;
        y -= stepY;
    }
    if (e->phase() == Qt::ScrollEnd) wheelRemainder_ = {};
    e->accept();
}
bool MapWidget::clickAt(QPointF position, Qt::MouseButton button, Qt::KeyboardModifiers mods) {
    if (!input_ || (button != Qt::LeftButton && button != Qt::RightButton && button != Qt::MiddleButton)) return false;
    if (presses_.contains(int(button))) return false;  // the mouse already holds it
    // Route synthetic device input through the ordinary mouse handlers.
    const QPointF global = mapToGlobal(position.toPoint());
    QMouseEvent press(QEvent::MouseButtonPress, position, global, button, button, mods);
    mousePressEvent(&press);
    if (!presses_.contains(int(button))) return false;
    QMouseEvent release(QEvent::MouseButtonRelease, position, global, button, Qt::NoButton, mods);
    mouseReleaseEvent(&release);

    return true;
}
bool MapWidget::wheelAt(QPointF position, int notches, Qt::KeyboardModifiers mods) {
    if (!input_ || notches == 0) return false;
    auto p = pointerAt(position, mapToGlobal(position.toPoint()), mods, Qt::NoButton);
    if (!p) return false;
    p->kind = MapPointer::Wheel;
    p->dx = 0;
    p->dy = 120.0f * (notches > 0 ? 1 : -1);
    for (int i = 0; i < std::abs(notches); ++i) input_(*p);

    return true;
}
void MapWidget::contextMenuEvent(QContextMenuEvent* e) {
    e->accept();
}  // worker handles the rendered right-button Click on release
#ifdef Q_OS_ANDROID
void MapWidget::resetTouchState() {
    if (touchTimer_) touchTimer_->stop();
    touchMode_ = TouchMode::None;
    touchId_ = -1;
    pinchId1_ = pinchId2_ = -1;
    pinchLastDist_ = 0;
    pinchAccum_ = 1.0;
}
void MapWidget::touchLongPress() {
    if (!input_ || touchMode_ != TouchMode::Pending) return;
    const qreal dx = touchLastPos_.x() - touchStartPos_.x();
    const qreal dy = touchLastPos_.y() - touchStartPos_.y();
    if (std::hypot(dx, dy) >= 12.0) return;
    touchMode_ = TouchMode::LongPressed;
    fugue::app::androidDiagCheckpoint(QStringLiteral("[android] map long-press x=%1 y=%2")
                                          .arg(qRound(touchStartPos_.x()))
                                          .arg(qRound(touchStartPos_.y())));
    pressPointer(touchStartPos_, touchStartGlobal_, Qt::NoModifier, Qt::RightButton);
    if (presses_.contains(int(Qt::RightButton)))
        releasePointer(touchStartPos_, touchStartGlobal_, Qt::NoModifier, Qt::RightButton);
}
void MapWidget::emitPinchNotches(QPointF centroid, QPointF global, Qt::KeyboardModifiers mods) {
    int emitted = 0;
    auto emitNotch = [&](int direction) {
        if (input_) {
            if (auto p = pointerAt(centroid, global.toPoint(), mods, Qt::NoButton)) {
                p->kind = MapPointer::Wheel;
                p->dx = 0;
                p->dy = qreal(direction) * 120.0f;
                input_(*p);
            }
        }
        fugue::app::androidDiagCheckpoint(QStringLiteral("[android] map pinch n=%1 dy=%2 x=%3 y=%4")
                                              .arg(direction > 0 ? 1 : -1)
                                              .arg(direction * 120)
                                              .arg(qRound(centroid.x()))
                                              .arg(qRound(centroid.y())));
    };
    while (pinchAccum_ >= 1.25 && emitted < 8) {
        emitNotch(1);
        pinchAccum_ /= 1.25;
        ++emitted;
    }
    while (pinchAccum_ <= 0.8 && emitted < 8) {
        emitNotch(-1);
        pinchAccum_ /= 0.8;
        ++emitted;
    }
    pinchAccum_ = std::clamp(pinchAccum_, 0.8 / 1.25, 1.25 * 1.25);
}
void MapWidget::touchEvent(QTouchEvent* event) {
    const QEvent::Type type = event->type();
    if (type == QEvent::TouchCancel) {
        fugue::app::androidDiagCheckpoint(QStringLiteral("[android] map touch cancel"));
        cancelGestures();
        event->accept();
        return;
    }
    const auto points = event->points();
    QList<QEventPoint> active;
    active.reserve(points.size());
    for (const QEventPoint& pt : points)
        if (pt.state() != QEventPoint::Released) active.append(pt);
    std::sort(active.begin(), active.end(), [](const QEventPoint& a, const QEventPoint& b) { return a.id() < b.id(); });

    auto beginPinch = [&](const QList<QEventPoint>& pair) {
        if (touchTimer_) touchTimer_->stop();
        if (!presses_.isEmpty()) cancelGestures();
        resetTouchState();
        touchMode_ = TouchMode::Pinching;
        if (pair.size() >= 2) {
            pinchId1_ = pair.at(0).id();
            pinchId2_ = pair.at(1).id();
            pinchLastDist_ = std::hypot(pair.at(0).position().x() - pair.at(1).position().x(),
                                        pair.at(0).position().y() - pair.at(1).position().y());
            pinchAccum_ = 1.0;
        }
    };

    if (type == QEvent::TouchBegin) {
        cancelGestures();  // start clean: balances any stale press and resets touch state
        hoverInside_ = hoverArmed_ = false;
        if (active.size() >= 2) {
            beginPinch(active);
        } else if (!active.isEmpty()) {
            const QEventPoint& pt = active.first();
            touchId_ = pt.id();
            touchStartPos_ = touchLastPos_ = pt.position();
            touchStartGlobal_ = touchLastGlobal_ = pt.globalPosition().toPoint();
            touchMode_ = TouchMode::Pending;
            if (touchTimer_) touchTimer_->start();
        }
        event->accept();
        return;
    }

    if (type == QEvent::TouchEnd) {
        if (touchMode_ == TouchMode::Pinching || touchMode_ == TouchMode::Suppressed) {
            if (active.isEmpty())
                resetTouchState();
            else if (active.size() < 2 && touchMode_ == TouchMode::Pinching) {
                touchMode_ = TouchMode::Suppressed;
                pinchLastDist_ = 0;
            }
            event->accept();
            return;
        }
        if (touchMode_ == TouchMode::None) {
            event->accept();
            return;
        }
        const QEventPoint* released = nullptr;
        for (const QEventPoint& pt : points)
            if (pt.id() == touchId_) {
                released = &pt;
                break;
            }
        bool primaryStillActive = false;
        for (const QEventPoint& pt : active)
            if (pt.id() == touchId_) {
                primaryStillActive = true;
                break;
            }
        if (primaryStillActive) {
            event->accept();
            return;
        }
        const QPointF endPos = released ? released->position() : touchLastPos_;
        const QPoint endGlobal = released ? released->globalPosition().toPoint() : touchLastGlobal_;
        const auto mods = event->modifiers();
        if (touchTimer_) touchTimer_->stop();
        if (touchMode_ == TouchMode::Pending) {
            fugue::app::androidDiagCheckpoint(QStringLiteral("[android] map tap x=%1 y=%2")
                                                  .arg(qRound(touchStartPos_.x()))
                                                  .arg(qRound(touchStartPos_.y())));
            pressPointer(touchStartPos_, touchStartGlobal_, mods, Qt::LeftButton);
            if (presses_.contains(int(Qt::LeftButton)))
                releasePointer(endPos, endGlobal, mods, Qt::LeftButton);
        } else if (touchMode_ == TouchMode::Dragging) {
            releasePointer(endPos, endGlobal, mods, Qt::LeftButton);
        }
        const bool leftover = !active.isEmpty();
        resetTouchState();
        if (leftover) touchMode_ = TouchMode::Suppressed;
        event->accept();
        return;
    }

    // TouchUpdate: a second finger starts or continues a pinch.
    if (active.size() >= 2 && touchMode_ != TouchMode::Pinching) {
        beginPinch(active);
        event->accept();
        return;
    }
    if (touchMode_ == TouchMode::Pinching) {
        if (active.size() < 2) {
            touchMode_ = active.isEmpty() ? TouchMode::None : TouchMode::Suppressed;
            pinchLastDist_ = 0;
            event->accept();
            return;
        }
        const QEventPoint* a = nullptr;
        const QEventPoint* b = nullptr;
        for (const QEventPoint& pt : active) {
            if (pt.id() == pinchId1_) a = &pt;
            if (pt.id() == pinchId2_) b = &pt;
        }
        if (!a || !b) {
            pinchId1_ = active.at(0).id();
            pinchId2_ = active.at(1).id();
            pinchLastDist_ = std::hypot(active.at(0).position().x() - active.at(1).position().x(),
                                        active.at(0).position().y() - active.at(1).position().y());
            pinchAccum_ = 1.0;
            event->accept();
            return;
        }
        const QPointF centroid = (a->position() + b->position()) / 2.0;
        const QPointF globalCentroid = (a->globalPosition() + b->globalPosition()) / 2.0;
        const qreal dist =
            std::hypot(a->position().x() - b->position().x(), a->position().y() - b->position().y());
        if (pinchLastDist_ > 0 && dist > 0) {
            pinchAccum_ *= dist / pinchLastDist_;
            emitPinchNotches(centroid, globalCentroid, event->modifiers());
        }
        pinchLastDist_ = dist;
        event->accept();
        return;
    }
    if (touchMode_ != TouchMode::Pending && touchMode_ != TouchMode::Dragging) {
        event->accept();
        return;
    }
    const QEventPoint* primary = nullptr;
    for (const QEventPoint& pt : active)
        if (pt.id() == touchId_) {
            primary = &pt;
            break;
        }
    if (!primary) {
        event->accept();
        return;
    }
    touchLastPos_ = primary->position();
    touchLastGlobal_ = primary->globalPosition().toPoint();
    const auto mods = event->modifiers();
    if (touchMode_ == TouchMode::Pending) {
        const qreal dx = touchLastPos_.x() - touchStartPos_.x();
        const qreal dy = touchLastPos_.y() - touchStartPos_.y();
        if (std::hypot(dx, dy) >= 12.0) {  // ~12 dp: Android logical pixels are density-independent
            if (touchTimer_) touchTimer_->stop();
            pressPointer(touchStartPos_, touchStartGlobal_, mods, Qt::LeftButton);
            if (auto it = presses_.find(int(Qt::LeftButton)); it != presses_.end()) it->dragged = true;
            touchMode_ = TouchMode::Dragging;
            fugue::app::androidDiagCheckpoint(QStringLiteral("[android] map drag x=%1 y=%2")
                                                  .arg(qRound(touchStartPos_.x()))
                                                  .arg(qRound(touchStartPos_.y())));
            moveGestures(touchLastPos_, touchLastGlobal_, mods, Qt::LeftButton);
        }
    } else {
        moveGestures(touchLastPos_, touchLastGlobal_, mods, Qt::LeftButton);
    }
    event->accept();
}
#endif
void MapWidget::releaseResources() {
    resourceRhi_ = nullptr;
    spriteRenderer_.reset();
    inputPlan_.reset();
    inputDestination_ = {};
    presentPipeline_.reset();
    for (auto& binding : presentBindings_) binding.reset();
    presentUniforms_.reset();
    linearSampler_.reset();
    sceneTarget_.reset();
    scenePass_.reset();
    sceneTexture_.reset();
    pipeline_.reset();
    bindings_.reset();
    uniforms_.reset();
    sampler_.reset();
    texture_.reset();
    imageDirty_ = true;
}
void MapWidget::notify(const QString& text, bool error) {
    if (!notice || !shownNotices_.insert(text).second) return;
    QTimer::singleShot(0, this, [this, text, error] {
        if (notice) notice(text, error);
    });
}
void MapWidget::initFailed(const char* step) {
    releaseResources();
    qWarning("MapWidget: initialisation failed at %s (backend %s)", step, rhi() ? rhi()->backendName() : "none");
    notify(QStringLiteral("The map could not be drawn: graphics set-up failed at %1 (%2). Try FUGUE_GPU_BACKEND "
                          "with another backend, e.g. opengl-llvmpipe.")
               .arg(QString::fromLatin1(step),
                    rhi() ? QString::fromLatin1(rhi()->backendName()) : QStringLiteral("no device")),
           true);
}
void MapWidget::initialize(QRhiCommandBuffer*) {
#ifdef Q_OS_ANDROID
    AndroidMapScope androidTrace("MapWidget initialize");
#endif
    // QRhiWidget also calls initialize on output resize/DPR changes. Only its
    // presentation pass depends on that output; keep native scene/icon resources.
    if (resourceRhi_ == rhi() && presentPipeline_) {
        presentPipeline_->setSampleCount(sampleCount());
        presentPipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        if (presentPipeline_->create()) return;
    }
    releaseResources();
    // The backend and device actually created (FUGUE_GPU_BACKEND only asks).
    if (rhi() && drawsInSoftware(rhi()->driverInfo()))
        notify(QStringLiteral("The map is drawn in software (%1, %2) and may be slow.%3")
                   .arg(QString::fromLatin1(rhi()->backendName()), QString::fromLatin1(rhi()->driverInfo().deviceName),
                        qEnvironmentVariableIsSet("FUGUE_GPU_FALLBACK")
                            ? QStringLiteral(" No hardware graphics backend worked on this machine.")
                            : QString()),
               false);
    if (std::getenv("FUGUE_FRAME_TRACE") && rhi())
        std::fprintf(stderr, "[render-trace] backend=%s device=%s\n", rhi()->backendName(),
                     rhi()->driverInfo().deviceName.constData());
    if (!ensureScene(source_.isEmpty() ? QSize(1, 1) : source_.size())) {
        initFailed("scene render target");
        return;
    }
    uniforms_.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    if (!uniforms_->create()) {
        initFailed("uniform buffer");
        return;
    }
    texture_.reset(rhi()->newTexture(QRhiTexture::RGBA8, image_.isNull() ? QSize(1, 1) : image_.size()));
    sampler_.reset(rhi()->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                     QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!texture_->create() || !sampler_->create()) {
        initFailed("scene-sized texture or sampler");
        return;
    }
    bindings_.reset(rhi()->newShaderResourceBindings());
    bindings_->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, uniforms_.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, texture_.get(),
                                                   sampler_.get())});
    if (!bindings_->create()) {
        initFailed("texture bindings");
        return;
    }
    pipeline_.reset(rhi()->newGraphicsPipeline());
    pipeline_->setShaderStages({{QRhiShaderStage::Vertex, shader(":/map/shaders/grid.vert.qsb")},
                                {QRhiShaderStage::Fragment, shader(":/map/shaders/grid.frag.qsb")}});
    pipeline_->setVertexInputLayout(QRhiVertexInputLayout{});
    pipeline_->setShaderResourceBindings(bindings_.get());
    pipeline_->setSampleCount(1);
    pipeline_->setRenderPassDescriptor(scenePass_.get());
    if (!pipeline_->create()) {
        initFailed("grid pipeline");
        return;
    }
    spriteRenderer_ = std::make_unique<SpriteRenderer>();
    if (!spriteRenderer_->initialize(rhi(), scenePass_.get(), 1)) {
        spriteRenderer_.reset();
        initFailed("sprite renderer");
        return;
    }
    presentUniforms_.reset(rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 64));
    linearSampler_.reset(rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                           QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!presentUniforms_->create() || !linearSampler_->create()) {
        initFailed("present uniforms or sampler");
        return;
    }
    for (int i = 0; i < 2; ++i) {
        presentBindings_[i].reset(rhi()->newShaderResourceBindings());
        presentBindings_[i]->setBindings(
            {QRhiShaderResourceBinding::uniformBuffer(
                 0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                 presentUniforms_.get()),
             QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, sceneTexture_.get(),
                                                       i ? linearSampler_.get() : sampler_.get())});
        if (!presentBindings_[i]->create()) {
            releaseResources();
            return;
        }
    }
    presentPipeline_.reset(rhi()->newGraphicsPipeline());
    presentPipeline_->setShaderStages({{QRhiShaderStage::Vertex, shader(":/map/shaders/grid.vert.qsb")},
                                       {QRhiShaderStage::Fragment, shader(":/map/shaders/grid.frag.qsb")}});
    presentPipeline_->setVertexInputLayout(QRhiVertexInputLayout{});
    presentPipeline_->setShaderResourceBindings(presentBindings_[0].get());
    presentPipeline_->setSampleCount(sampleCount());
    presentPipeline_->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    if (!presentPipeline_->create()) {
        initFailed("present pipeline");
        return;
    }
    resourceRhi_ = rhi();
}
bool MapWidget::ensureScene(QSize size) {
    const int limit = rhi()->resourceLimit(QRhi::TextureSizeMax);
    if (size.isEmpty() || size.width() > limit || size.height() > limit ||
        uint64_t(size.width()) * size.height() > 128ull * 1024 * 1024)
        return false;
    if (sceneTexture_ && sceneTexture_->pixelSize() == size && sceneTarget_) return true;
    sceneTarget_.reset();
    if (!sceneTexture_)
        sceneTexture_.reset(rhi()->newTexture(QRhiTexture::RGBA8, size, 1,
                                              QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    else
        sceneTexture_->setPixelSize(size);
    if (!sceneTexture_->create()) return false;
    sceneTarget_.reset(rhi()->newTextureRenderTarget({sceneTexture_.get()}));
    if (!scenePass_) scenePass_.reset(sceneTarget_->newCompatibleRenderPassDescriptor());
    sceneTarget_->setRenderPassDescriptor(scenePass_.get());
    if (!sceneTarget_->create()) {
        sceneTarget_.reset();
        return false;
    }
    for (auto& binding : presentBindings_)
        if (binding && !binding->create()) return false;
    return true;
}
void MapWidget::render(QRhiCommandBuffer* cb) {
    ++paints_;
#ifdef Q_OS_ANDROID
    const int androidRenderNo = ++g_androidRenderCount;
    const bool androidTraceRender = androidRenderNo <= 30 || (androidRenderNo % 60 == 0);
    struct AndroidRenderScope {
        bool on;
        ~AndroidRenderScope() {
            if (on) fugue::app::androidDiagCheckpoint(QStringLiteral("[android] MapWidget render exit"));
        }
    } androidRenderScope{androidTraceRender};
    if (androidTraceRender)
        fugue::app::androidDiagCheckpoint(
            QStringLiteral("[android] MapWidget render #%1 enter").arg(androidRenderNo));
#endif
    // Even if the GUI notification has not run yet, use the newest complete frame
    // available now, not the one that originally requested this redraw.
    if (mailbox_) {
        if (auto latest = mailbox_->forRender(renderedSequence_)) {
            renderedSequence_ = latest->sequence;
            applyFrame(latest->terrain, latest->source, latest->timing);
            sprites_ = latest->sprites;
            // Another session ends every held button. Another z of the same session keeps them: their release is an
            // ordinary one on the new scene (mouseReleaseEvent), and they report no drag in between.
            if (geometry_.session != latest->geometry.session) cancelGestures();
            if (geometry_.session != latest->geometry.session || geometry_.z != latest->geometry.z)
                wheelRemainder_ = {};
            geometry_ = latest->geometry;
        }
    }
    const int64_t renderStart = MapMetrics::nowNs();
    const QSize wanted = image_.isNull() ? QSize(1, 1) : image_.size();
    bool resourcesReady = pipeline_ && presentPipeline_ && !viewSize_.isEmpty() && !source_.isEmpty();
    if (resourcesReady && texture_->pixelSize() != wanted) {
        texture_->setPixelSize(wanted);
        resourcesReady = texture_->create() && bindings_->create();
        imageDirty_ = true;
    }
    resourcesReady = resourcesReady && ensureScene(source_.size());
    const auto placement = presentation();
    resourcesReady = resourcesReady && !placement.destination.isEmpty();
    const QSize pixels = renderTarget()->pixelSize();
    QRhiResourceUpdateBatch* updates = nullptr;
    if (resourcesReady) {
        const float textureW = float(std::max(1, image_.width()));
        const float textureH = float(std::max(1, image_.height()));
        const float viewData[] = {
            0,
            0,
            1,
            1,
            source_.x() / textureW,
            source_.y() / textureH,
            source_.width() / textureW,
            source_.height() / textureH,
            rhi()->isYUpInFramebuffer() == rhi()->isYUpInNDC() ? 1.0f : 0.0f,  // as SpriteRenderer
            0,
            0,
            0,
            0,
            0,
            0,
            0};
        const auto& dest = placement.destination;
        const float presentData[] = {
            float(dest.x() / width()),
            float(dest.y() / height()),
            float(dest.width() / width()),
            float(dest.height() / height()),
            0,
            0,
            1,
            1,
            rhi()->isYUpInNDC() ? 0.0f : 1.0f,  // Vulkan's clip space points down
            0,
            0,
            0,
            placement.sharpen ? float(dest.width() * pixels.width() / width() / source_.width()) : 0,
            placement.sharpen ? float(dest.height() * pixels.height() / height() / source_.height()) : 0,
            float(source_.width()),
            float(source_.height())};
        updates = rhi()->nextResourceUpdateBatch();
        updates->updateDynamicBuffer(uniforms_.get(), 0, sizeof(viewData), viewData);
        updates->updateDynamicBuffer(presentUniforms_.get(), 0, sizeof(presentData), presentData);
        if (imageDirty_) {
            QImage upload = image_;
            if (upload.isNull()) {
                upload = QImage(1, 1, QImage::Format_RGBA8888);
                upload.fill(Qt::black);
            }
            updates->uploadTexture(texture_.get(), upload);
            metrics_->uploaded(uint64_t(upload.sizeInBytes()));
            imageDirty_ = false;
        }
        if (spriteRenderer_)
            metrics_->uploaded(
                spriteRenderer_->prepare(updates, sprites_, source_,
                                         mapWorldClip(placement, size(), source_.size(), geometry_.hud, geometry_.tile),
                                         mapWorldView(source_.size(), geometry_.hud, geometry_.tile)));
    }
    if (spriteRenderer_ && updates) {
        spriteRenderer_->renderOffscreen(cb, updates);
        updates = nullptr;
    }
    // Unsupported compositions, or a frame whose surfaces or buffers fail, are not presented; a sprite whose resource
    // failed is skipped and the rest is shown.
    const bool complete = resourcesReady && spriteRenderer_ && spriteRenderer_->ready();
    if (complete) {
        cb->beginPass(sceneTarget_.get(), Qt::black, {1.0f, 0}, updates);
        updates = nullptr;
        cb->setGraphicsPipeline(pipeline_.get());
        const QRhiViewport sceneViewport(0, 0, float(source_.width()), float(source_.height()));
        cb->setViewport(sceneViewport);
        cb->setShaderResources(bindings_.get());
        cb->draw(3);
        spriteRenderer_->draw(cb, sceneViewport);
        cb->endPass();
    }
    cb->beginPass(renderTarget(), Qt::black, {1.0f, 0}, updates);
    if (complete) {
        cb->setGraphicsPipeline(presentPipeline_.get());
        cb->setViewport(QRhiViewport(0, 0, float(pixels.width()), float(pixels.height())));
        cb->setShaderResources(presentBindings_[placement.linear ? 1 : 0].get());
        cb->draw(3);
    }
    cb->endPass();
    inputDestination_ = complete ? placement.destination : QRectF();
    inputPlan_ = complete ? spriteRenderer_->preparedPlan() : nullptr;
    if (complete) {
        inputGeometry_ = geometry_;
        inputSource_ = source_;
        // A server view notification can precede its worker frame. Input follows
        // the scene actually composed, not that pending requested tile count.
        inputView_ =
            geometry_.tile > 0 ? QSize(source_.width() / geometry_.tile, source_.height() / geometry_.tile) : viewSize_;
        if (presentationChanged) presentationChanged();
        submittedTiming_ = pendingTiming_;
        submittedTiming_.render = renderStart;
        pendingTiming_ = {};
        // Final timestamp before returning to Qt. The following interval includes
        // Qt's compositor/submission work, not just a guaranteed VSync wait.
        submittedTiming_.recorded = MapMetrics::nowNs();
    }
}
}  // namespace fugue::shell
