// QRhi presentation and picking of immutable worker frames (terrain, HUD and images).
#pragma once
#include <QElapsedTimer>
#include <QRhiWidget>
#include <QImage>
#include <memory>
#include <set>
#include <functional>
#include <QHash>
#include <QSet>
#include "shell/mapmetrics.h"
#include "shell/mapmailbox.h"
#include "shell/mappresentation.h"

class QLabel;
class QTimer;
class QTouchEvent;
class QRhi;
class QRhiBuffer;
class QRhiTexture;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiGraphicsPipeline;
class QRhiTextureRenderTarget;
class QRhiRenderPassDescriptor;

namespace fugue::shell {
#ifdef Q_OS_MACOS
// Whether this Mac has a Metal device, asked as Qt asks before it settles on Metal (shell/gpubackend.h).
bool metalAvailable();
#endif
// Linux start-up probe (shell/gpubackend.h GpuProbe): whether a child process can create a QRhi device on a backend.
// The child is this executable with FUGUE_GPU_PROBE=1, which main() hands to gpuProbeChild first thing.
int gpuProbeChild(int& argc, char** argv);
bool gpuBackendWorks(const QByteArray& backend);
class SpriteRenderer;
class MapWidget : public QRhiWidget {
public:
    explicit MapWidget(QWidget* parent = nullptr);
    ~MapWidget() override;
    void setViewSize(QSize size);
    void setMailbox(std::shared_ptr<MapMailbox> mailbox);
    void requestMapFrame();
    void setInputHandler(QString control, bool defaultMap, std::function<void(const MapPointer&)> handler);
    void setMetrics(std::shared_ptr<MapMetrics> metrics) { metrics_ = std::move(metrics); }
    void setMetricsVisible(bool visible);
    bool metricsVisible() const;
    QSize viewSize() const { return viewSize_; }
    QSize sceneSize() const { return source_.size(); }
    // The graphics backend the widget is drawing with ("D3D11", "OpenGL", "Metal", "Vulkan"); empty before its
    // first frame.
    QString createdBackend() const;
    void setPresentationSettings(MapPresentationSettings settings);
    MapPresentationSettings presentationSettings() const { return settings_; }
    QSize presentedViewSize() const;
    // Where a pixel of the presented scene is in the widget (the FUGUE_AUTO_RIGHTCLICK dev hook).
    QPointF sceneToWidget(QPointF scenePixel) const;
    // The middle of the presented scene, in widget coordinates.
    QPointF presentedCenter() const;
    // Synthetic pointer helpers for desktop and Android gamepad backends; use the normal mouse event path.
    // `wheelAt` sends one notch per unit (positive zooms in); false when input was not accepted.

    bool clickAt(QPointF position, Qt::MouseButton button, Qt::KeyboardModifiers mods = Qt::NoModifier);
    bool wheelAt(QPointF position, int notches, Qt::KeyboardModifiers mods = Qt::NoModifier);
    // Explicit GUI-thread capture of the last complete native MAP composition.
    // Call outside render()/frameSubmitted (e.g. a queued client command). No
    // worker frame is consumed, redraw requested or timing sample recorded.
    QImage screenshot(QString* error = nullptr);
    std::function<void()> presentationChanged;
    // A line for the player (error: the map cannot be drawn), each text once, called from the event loop.
    std::function<void(const QString& text, bool error)> notice;

    // The verb popup closed. It swallowed the pointer's motion, so what is under the pointer is reported now, with
    // right=1 or middle=1 while that button is still down; a right press, when it is what closed the menu, sends no
    // MouseDown. A middle press the menu took is released here as a click (middleFromMenu_).
    void popupClosing();  // as it hides: notes a right button that is down
    void popupClosed();   // once it is hidden: the hover report
protected:
    bool event(QEvent*) override;
    void initialize(QRhiCommandBuffer*) override;
    void render(QRhiCommandBuffer*) override;
    void releaseResources() override;
    void notify(const QString& text, bool error);
    void initFailed(const char* step);  // releases, logs and tells the player
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void hideEvent(QHideEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;

private:
    void refreshHover();
    void leaveHover();
    void cancelGestures();
    std::optional<MapPointer> gesturePointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods,
                                             Qt::MouseButton button, const MapPointer& source) const;
    void moveGestures(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButtons buttons);
    void pressPointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButton button);
    bool releasePointer(QPointF position, QPoint global, Qt::KeyboardModifiers mods, Qt::MouseButton button);
#ifdef Q_OS_ANDROID
    void touchEvent(QTouchEvent* event);
    void touchLongPress();
    void emitPinchNotches(QPointF centroid, QPointF global, Qt::KeyboardModifiers mods);
    void resetTouchState();
    enum class TouchMode { None, Pending, Dragging, LongPressed, Pinching, Suppressed };
    TouchMode touchMode_ = TouchMode::None;
    int touchId_ = -1;
    int pinchId1_ = -1, pinchId2_ = -1;
    QPointF touchStartPos_, touchLastPos_;
    QPoint touchStartGlobal_, touchLastGlobal_;
    qreal pinchLastDist_ = 0, pinchAccum_ = 1.0;
    QTimer* touchTimer_ = nullptr;
#endif
    bool hoverInside_ = false, hoverQueued_ = false;
    // The pointer has moved over the map since the last button release: only then is a still pointer picked again
    // when the map changes (stock 516.1689, tests/data/hover-world).
    bool hoverArmed_ = false;
    // A pointer event that names nothing on the map: the pointer left it (Leave) or a release with nothing under it
    // that belongs to the press (Released).
    void sendUnpicked(MapPointer::Kind);
    QElapsedTimer closedPopupTimer_;  // running: the verb menu just closed under a held right button
    // The verb menu closed with the middle button held, its press taken by the menu: stock 516.1689 sends MouseUp and
    // Click where that button is released, with no MouseDown (tests/data/hover-world round3 mmidheld).
    bool middleFromMenu_ = false;
    void refreshMetrics();
    void placeMetrics();
    QLabel* overlay_ = nullptr;
    std::set<QString> shownNotices_;
    std::shared_ptr<MapMetrics> metrics_ = std::make_shared<MapMetrics>();
    void applyFrame(const QImage& terrain, const QRect& source, MapMetrics::FrameTiming timing);
    std::shared_ptr<MapMailbox> mailbox_;
    uint64_t renderedSequence_ = 0;
    uint64_t paints_ = 0, planRefusalsTotal_ = 0;  // render() calls, for the map diagnostics (shell/mapdiag.h)
    int64_t lastRedrawNs_ = 0;  // requestMapFrame's redraw cap without vsync
    bool redrawQueued_ = false;
    MapMetrics::FrameTiming pendingTiming_, submittedTiming_;
    std::optional<MapPointer> pointerAt(QPointF position, QPoint global, Qt::KeyboardModifiers mods,
                                        Qt::MouseButton button) const;
    QString control_;
    bool defaultMap_ = true;
    std::function<void(const MapPointer&)> input_;
    std::shared_ptr<const uint8_t> inputSurface_ = std::make_shared<const uint8_t>(0);
    struct Press {
        std::shared_ptr<const MapPointer> source;
        MapPointer last;
        bool dragged = false, dbl = false;
    };
    QHash<int, Press> presses_;
    QPointF wheelRemainder_;
    MapGeometry geometry_, inputGeometry_;
    QRect inputSource_;
    QSize inputView_;
    QRectF inputDestination_;
    MapPresentationSettings settings_;
    MapPresentation presentation() const;
    bool ensureScene(QSize size);
    QSize viewSize_{0, 0};
    QImage image_;
    MapSprites sprites_;
    std::shared_ptr<const CompositionPlan> inputPlan_;
    std::unique_ptr<SpriteRenderer> spriteRenderer_;
    QRect source_;
    bool imageDirty_ = true;
    QRhi* resourceRhi_ = nullptr;
    std::unique_ptr<QRhiTexture> sceneTexture_;
    std::unique_ptr<QRhiTextureRenderTarget> sceneTarget_;
    std::unique_ptr<QRhiRenderPassDescriptor> scenePass_;
    std::unique_ptr<QRhiBuffer> presentUniforms_;
    std::unique_ptr<QRhiSampler> linearSampler_;
    std::unique_ptr<QRhiShaderResourceBindings> presentBindings_[2];
    std::unique_ptr<QRhiGraphicsPipeline> presentPipeline_;
    std::unique_ptr<QRhiTexture> texture_;
    std::unique_ptr<QRhiSampler> sampler_;
    std::unique_ptr<QRhiBuffer> uniforms_;
    std::unique_ptr<QRhiShaderResourceBindings> bindings_;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline_;
};
}  // namespace fugue::shell
