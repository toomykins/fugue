// SDL3 gamepad backend (built when SDL3 is found, FUGUE_GAMEPAD in shell/CMakeLists.txt): reports SDL's gamepads to a
// GamepadRouter. Only SDL's gamepad subsystem runs, so there is no SDL window or video and nothing takes the focus.
// SDL reports pads whatever has the focus; the router ignores them while the application is inactive.
#pragma once
#include <QHash>
#include <QObject>
#include <QTimer>
#include "shell/gamepadrouter.h"

struct SDL_Gamepad;

namespace fugue::shell {

class SdlGamepad : public QObject {
public:
    explicit SdlGamepad(GamepadRouter* router, QObject* parent = nullptr);
    ~SdlGamepad() override;
    // Starts SDL's gamepad subsystem and the poll timer; false, with SDL's error on stderr, if SDL cannot.
    bool start();
    // One pass, as the timer makes it: SDL's pending events, then the active pad's sticks.
    void poll();

private:
    void addPad(quint32 id);
    void removePad(quint32 id);
    void dpadChanged(quint32 id);

    GamepadRouter* router_;
    QTimer timer_;
    QHash<quint32, SDL_Gamepad*> pads_;
    bool started_ = false;
};

}  // namespace fugue::shell
