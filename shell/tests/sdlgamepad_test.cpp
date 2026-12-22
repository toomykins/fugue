// SdlGamepad (shell/sdlgamepad.h) against an SDL virtual gamepad, through a real GamepadRouter into a recorder: no
// controller is needed. Each test polls the backend itself instead of waiting on its timer.
#include <SDL3/SDL.h>
#include <QtTest>
#include "tests/testmain.h"
#include "shell/gamepadrouter.h"
#include "shell/sdlgamepad.h"
#include "shell/tests/gamepadfixture.h"

using namespace fugue::shell;
using gamepadfixture::Recorder;

namespace {
struct VirtualPad {
    SDL_JoystickID id = 0;
    SDL_Joystick* joystick = nullptr;
    bool attach() {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
        desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1;
        desc.name = "Fugue test pad";
        id = SDL_AttachVirtualJoystick(&desc);
        joystick = id ? SDL_OpenJoystick(id) : nullptr;
        return joystick;
    }
    void axis(SDL_GamepadAxis a, double v) { SDL_SetJoystickVirtualAxis(joystick, a, Sint16(v * 32767)); }
    void button(SDL_GamepadButton b, bool down) { SDL_SetJoystickVirtualButton(joystick, b, down); }
    ~VirtualPad() {
        if (joystick) SDL_CloseJoystick(joystick);
        if (id) SDL_DetachVirtualJoystick(id);
    }
};
}  // namespace

class SdlGamepadTest : public QObject {
    Q_OBJECT
    Recorder target;
    GamepadRouter* router = nullptr;
    SdlGamepad* backend = nullptr;
    VirtualPad* pad = nullptr;
private slots:
    void init() {
        // Only the virtual pad: a controller plugged into the test machine must not become the active one.
        for (const char* hint :
             {SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI, SDL_HINT_XINPUT_ENABLED,
              SDL_HINT_JOYSTICK_DIRECTINPUT, SDL_HINT_JOYSTICK_IOKIT, SDL_HINT_JOYSTICK_MFI})
            SDL_SetHint(hint, "0");
        router = new GamepadRouter(&target);
        router->setActive(true);
        backend = new SdlGamepad(router);
        QVERIFY(backend->start());
        pad = new VirtualPad;
        QVERIFY2(pad->attach(), SDL_GetError());
        backend->poll();
        if (router->activeDevice() != int(pad->id)) QSKIP("a physical pad is the active one");
        target.take();
    }
    void cleanup() {
        delete pad;
        delete backend;
        delete router;
        target.take();
    }
    void leftStickAndDpadPressArrowKeys() {
        pad->axis(SDL_GAMEPAD_AXIS_LEFTX, 1.0);
        backend->poll();

        QCOMPARE(target.take(), QStringList({"right down"}));
        pad->axis(SDL_GAMEPAD_AXIS_LEFTX, 0.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"right up"}));
        pad->axis(SDL_GAMEPAD_AXIS_LEFTY, -1.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"up down"}));
        pad->axis(SDL_GAMEPAD_AXIS_LEFTY, 0.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"up up"}));
        pad->button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left down"}));
        pad->button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left up"}));
    }
    void rightStickZoomsAndFaceButtonsClick() {
        pad->axis(SDL_GAMEPAD_AXIS_RIGHTY, -1.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"zoom 1"}));
        pad->axis(SDL_GAMEPAD_AXIS_RIGHTY, 0.0);
        backend->poll();
        pad->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
        backend->poll();
        pad->button(SDL_GAMEPAD_BUTTON_SOUTH, false);
        pad->button(SDL_GAMEPAD_BUTTON_EAST, true);
        pad->button(SDL_GAMEPAD_BUTTON_WEST, true);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left click", "right click", "middle click"}));
    }
    void startTogglesTheMenu() {
        pad->button(SDL_GAMEPAD_BUTTON_START, true);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"menu"}));
    }
    void aWindowThatIsNotActiveGetsNothing() {
        pad->axis(SDL_GAMEPAD_AXIS_LEFTX, 1.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"right down"}));
        router->setActive(false);
        QCOMPARE(target.take(), QStringList({"right up"}));
        pad->axis(SDL_GAMEPAD_AXIS_LEFTY, 1.0);
        pad->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
        pad->button(SDL_GAMEPAD_BUTTON_START, true);
        backend->poll();
        QCOMPARE(target.take(), QStringList());
        pad->axis(SDL_GAMEPAD_AXIS_LEFTX, 0.0);
        pad->axis(SDL_GAMEPAD_AXIS_LEFTY, 0.0);
        router->setActive(true);
        pad->button(SDL_GAMEPAD_BUTTON_SOUTH, false);
        backend->poll();
        pad->button(SDL_GAMEPAD_BUTTON_SOUTH, true);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left click"}));
    }
    void pollsFastOnlyWhileAPadIsAttached() {
        QCOMPARE(backend->pollInterval(), 16);
        SDL_CloseJoystick(std::exchange(pad->joystick, nullptr));
        SDL_DetachVirtualJoystick(std::exchange(pad->id, 0));
        backend->poll();
        QCOMPARE(backend->pollInterval(), 250);
    }
    void unpluggingReleasesWhatWasHeld() {
        pad->axis(SDL_GAMEPAD_AXIS_LEFTX, -1.0);
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left down"}));
        SDL_CloseJoystick(std::exchange(pad->joystick, nullptr));
        SDL_DetachVirtualJoystick(std::exchange(pad->id, 0));
        backend->poll();
        QCOMPARE(target.take(), QStringList({"left up"}));
        QCOMPARE(router->activeDevice(), -1);
    }
};

int FUGUE_TEST_ENTRY(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    SdlGamepadTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "sdlgamepad_test.moc"
