// The GamepadTarget of the client window: directions go to the focus filter as held keys, clicks and zoom to the
// default map's centre, START to the client menu.
#pragma once
#include <QPointer>
#include "shell/gamepadrouter.h"

namespace fugue::shell {

class FocusFilter;
class MapWidget;
class SkinWindow;

class WindowGamepadTarget : public GamepadTarget {
public:
    WindowGamepadTarget(FocusFilter* filter, SkinWindow* window);
    void directionKey(int qtKey, bool pressed) override;
    void clickMap(Qt::MouseButton button) override;
    void zoomMap(int notch) override;
    void toggleClientMenu() override;

private:
    MapWidget* map() const;

    QPointer<FocusFilter> filter_;
    QPointer<SkinWindow> window_;
};

}  // namespace fugue::shell
