#include "shell/gamepadwindow.h"
#include "shell/focusfilter.h"
#include "shell/mapwidget.h"
#include "shell/skinwindow.h"

namespace fugue::shell {

WindowGamepadTarget::WindowGamepadTarget(FocusFilter* filter, SkinWindow* window) : filter_(filter), window_(window) {}

void WindowGamepadTarget::directionKey(int qtKey, bool pressed) {
    if (!filter_) return;
    if (pressed)
        filter_->virtualKeyPress(qtKey);
    else
        filter_->virtualKeyRelease(qtKey);
}

// Only the visible default map with a presented scene takes gamepad clicks and zoom: during a skin rebuild the map
// can be hidden or have no scene yet.
MapWidget* WindowGamepadTarget::map() const {
    if (!window_) return nullptr;
    auto* map = dynamic_cast<MapWidget*>(window_->map());
    return map && map->isVisible() && !map->presentedViewSize().isEmpty() ? map : nullptr;
}

static QPointF mapCenter(MapWidget* map) {
    // The presented size is in widget pixels already, so it is added to where the scene starts, not scaled again.
    const QSize view = map->presentedViewSize();
    const QPointF local = map->sceneToWidget({0, 0}) + QPointF(view.width() / 2.0, view.height() / 2.0);
    return map->rect().contains(local.toPoint()) ? local : QPointF(map->rect().center());
}

void WindowGamepadTarget::clickMap(Qt::MouseButton button) {
    if (MapWidget* m = map()) m->clickAt(mapCenter(m), button);
}

void WindowGamepadTarget::zoomMap(int notch) {
    if (MapWidget* m = map()) m->wheelAt(mapCenter(m), notch);
}

void WindowGamepadTarget::toggleClientMenu() {
    if (window_) window_->toggleClientMenu();
}

}  // namespace fugue::shell
