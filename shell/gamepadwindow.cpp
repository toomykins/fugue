#include "shell/gamepadwindow.h"
#include <QApplication>
#include "shell/focusfilter.h"
#include "shell/mapwidget.h"
#include "shell/skinwindow.h"

namespace fugue::shell {
namespace {

// A modal dialog owns the input, so the pad does nothing while one is open. A popup menu owns it too, but a pad
// has no pointer to click away with: `close` (B, START) closes it, and everything else is swallowed. Releases are
// not gated, so that a direction held when the popup opened still ends.
bool blocked(bool close = false) {
    if (QApplication::activeModalWidget()) return true;
    if (QWidget* popup = QApplication::activePopupWidget()) {
        if (close) popup->close();
        return true;
    }
    return false;
}

}  // namespace

WindowGamepadTarget::WindowGamepadTarget(FocusFilter* filter, SkinWindow* window) : filter_(filter), window_(window) {}

void WindowGamepadTarget::directionKey(int qtKey, bool pressed) {
    if (!filter_) return;
    if (!pressed)
        filter_->virtualKeyRelease(qtKey);
    else if (!blocked())
        filter_->virtualKeyPress(qtKey);
}

// Only the visible default map with a presented scene takes gamepad clicks and zoom: during a skin rebuild the map
// can be hidden or have no scene yet.
MapWidget* WindowGamepadTarget::map() const {
    if (!window_) return nullptr;
    auto* map = dynamic_cast<MapWidget*>(window_->map());
    return map && map->isVisible() && !map->presentedViewSize().isEmpty() ? map : nullptr;
}

void WindowGamepadTarget::clickMap(Qt::MouseButton button) {
    if (blocked(button == Qt::RightButton)) return;
    if (MapWidget* m = map()) m->clickAt(m->presentedCenter(), button);
}

void WindowGamepadTarget::zoomMap(int notch) {
    if (blocked()) return;
    if (MapWidget* m = map()) m->wheelAt(m->presentedCenter(), notch);
}

void WindowGamepadTarget::toggleClientMenu() {
    if (blocked(true)) return;
    if (window_) window_->toggleClientMenu();
}

}  // namespace fugue::shell
