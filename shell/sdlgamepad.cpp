#include "shell/sdlgamepad.h"
#include <SDL3/SDL.h>
#include <QGuiApplication>
#include <algorithm>
#include <cstdio>
#include <utility>

namespace fugue::shell {
namespace {

using Button = GamepadRouter::Button;

double axisValue(SDL_Gamepad* pad, SDL_GamepadAxis axis) {
    return std::clamp(SDL_GetGamepadAxis(pad, axis) / 32767.0, -1.0, 1.0);
}

// Positions, not labels: SOUTH is A on an Xbox pad and B on a Nintendo one, as on the pad the player holds.
bool faceButton(Uint8 sdl, Button& out) {
    switch (sdl) {
        case SDL_GAMEPAD_BUTTON_SOUTH: out = Button::A; return true;
        case SDL_GAMEPAD_BUTTON_EAST: out = Button::B; return true;
        case SDL_GAMEPAD_BUTTON_WEST: out = Button::X; return true;
        case SDL_GAMEPAD_BUTTON_NORTH: out = Button::Y; return true;
        case SDL_GAMEPAD_BUTTON_START: out = Button::Start; return true;
        case SDL_GAMEPAD_BUTTON_BACK: out = Button::Select; return true;
        default: return false;
    }
}

int dpadBit(Uint8 sdl) {
    switch (sdl) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return gamepad::Up;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return gamepad::Down;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return gamepad::Left;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return gamepad::Right;
        default: return 0;
    }
}

constexpr int kFastMs = 16;
constexpr int kIdleMs = 250;

}  // namespace

SdlGamepad::SdlGamepad(GamepadRouter* router, QObject* parent) : QObject(parent), router_(router) {
    timer_.setInterval(kIdleMs);
    connect(&timer_, &QTimer::timeout, this, &SdlGamepad::poll);
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        active_ = app->applicationState() == Qt::ApplicationActive;
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
            active_ = s == Qt::ApplicationActive;
            setPollRate();
        });
    }
}

SdlGamepad::~SdlGamepad() {
    if (!started_) return;
    for (SDL_Gamepad* pad : std::as_const(pads_)) SDL_CloseGamepad(pad);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

bool SdlGamepad::start() {
    if (started_) return true;
    // Without it SDL drops a pad's events while none of its own windows has the focus, which is always.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // SDL would take over SIGINT and SIGTERM, which the client handles itself.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "[gamepad] SDL: %s\n", SDL_GetError());
        return false;
    }
    started_ = true;
    SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_AXIS_MOTION, false);  // the sticks are read on the tick
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; ++i) addPad(ids[i]);
        SDL_free(ids);
    }
    timer_.start();
    return true;
}

void SdlGamepad::setPollRate() {
    const int ms = !pads_.isEmpty() && active_ ? kFastMs : kIdleMs;
    if (timer_.interval() != ms) timer_.setInterval(ms);
}

void SdlGamepad::addPad(quint32 id) {
    if (pads_.contains(id)) return;
    SDL_Gamepad* pad = SDL_OpenGamepad(id);
    if (!pad) return;
    pads_.insert(id, pad);
    int bits = 0;
    for (SDL_GamepadButton b : {SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
                                SDL_GAMEPAD_BUTTON_DPAD_RIGHT})
        if (SDL_GetGamepadButton(pad, b)) bits |= dpadBit(b);
    dpad_.insert(id, bits);
    router_->onConnected(int(id));
    router_->onDpad(int(id), bits);
    setPollRate();
}

void SdlGamepad::removePad(quint32 id) {
    SDL_Gamepad* pad = pads_.take(id);
    if (!pad) return;
    dpad_.remove(id);
    router_->onDisconnected(int(id));
    SDL_CloseGamepad(pad);
    setPollRate();
}

void SdlGamepad::poll() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_EVENT_GAMEPAD_ADDED: addPad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: removePad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP: {
                const quint32 id = e.gbutton.which;
                Button button;
                // The event's own state, not the pad's now: a tap that is over by the time of the tick still counts.
                if (const int bit = dpadBit(e.gbutton.button); bit && pads_.contains(id)) {
                    int& bits = dpad_[id];
                    bits = e.gbutton.down ? bits | bit : bits & ~bit;
                    router_->onDpad(int(id), bits);
                } else if (faceButton(e.gbutton.button, button)) {
                    router_->onButton(int(id), button, e.gbutton.down);
                }
                break;
            }
            default: break;
        }
    }
    const int active = router_->activeDevice();
    if (SDL_Gamepad* pad = pads_.value(quint32(active), nullptr))
        router_->onSticks(active, axisValue(pad, SDL_GAMEPAD_AXIS_LEFTX), axisValue(pad, SDL_GAMEPAD_AXIS_LEFTY),
                          axisValue(pad, SDL_GAMEPAD_AXIS_RIGHTY));
}

}  // namespace fugue::shell
