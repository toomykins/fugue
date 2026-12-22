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

void WindowGamepadTarget::clickMap(Qt::MouseButton button) {
    if (MapWidget* m = map()) m->clickAt(m->presentedCenter(), button);
}

void WindowGamepadTarget::zoomMap(int notch) {
    if (MapWidget* m = map()) m->wheelAt(m->presentedCenter(), notch);
}

void WindowGamepadTarget::toggleClientMenu() {
    if (window_) window_->toggleClientMenu();
}

}  // namespace fugue::shell
