// Turns gamepad state into client actions, whatever supplies the state. A device backend (shell/sdlgamepad.h on the
// desktop) reports connections, buttons, the d-pad and the stick axes here; the router picks the active pad, applies
// the mapping of shell/gamepadmap.h and drives a GamepadTarget:
//   left stick and d-pad   arrow keys, which run the skin's movement macros
//   right stick, vertical  map zoom
//   A, B, X                left, right, middle click on the centre of the map
//   START                  the client menu
#pragma once
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <Qt>
#include "shell/gamepadmap.h"

namespace fugue::shell {

class GamepadTarget {
public:
    virtual ~GamepadTarget() = default;
    virtual void directionKey(int qtKey, bool pressed) = 0;
    virtual void clickMap(Qt::MouseButton button) = 0;
    virtual void zoomMap(int notch) = 0;
    virtual void toggleClientMenu() = 0;
};

class GamepadRouter : public QObject {
    Q_OBJECT
public:
    enum class Button { A, B, X, Y, Start, Select };

    // Follows the application's activation: a pad is ignored, and what it holds released, while no window of the
    // application is active. Device backends see pads whatever has the focus.
    explicit GamepadRouter(GamepadTarget* target, QObject* parent = nullptr);

    void onConnected(int device);
    void onDisconnected(int device);
    void onButton(int device, Button button, bool down);
    // The d-pad as gamepad::Direction bits.
    void onDpad(int device, int bits);
    // Stick axes in -1..1, y positive down. Call it on a steady tick while a pad is held: the zoom repeats from it.
    void onSticks(int device, double leftX, double leftY, double rightY);
    void setActive(bool active);

    int activeDevice() const { return activeDevice_; }

private:
    void updateDirections();
    void releaseAll();

    GamepadTarget* target_;
    QList<int> connected_;
    int activeDevice_ = -1;
    bool active_ = true;
    int dpadBits_ = 0;
    int stickBits_ = 0;
    int heldDirBits_ = 0;
    int heldButtons_ = 0;
    gamepad::ZoomRepeat zoom_;
    QElapsedTimer clock_;
};

}  // namespace fugue::shell
