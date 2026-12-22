#include "shell/gamepadrouter.h"
#include <QGuiApplication>

namespace fugue::shell {
namespace {

int qtKeyForDirection(int bit) {
    switch (bit) {
        case gamepad::Up: return Qt::Key_Up;
        case gamepad::Down: return Qt::Key_Down;
        case gamepad::Left: return Qt::Key_Left;
        case gamepad::Right: return Qt::Key_Right;
        default: return 0;
    }
}

}  // namespace

GamepadRouter::GamepadRouter(GamepadTarget* target, QObject* parent) : QObject(parent), target_(target) {
    clock_.start();
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        active_ = app->applicationState() == Qt::ApplicationActive;
        connect(app, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState s) { setActive(s == Qt::ApplicationActive); });
    }
}

void GamepadRouter::onConnected(int device) {
    if (connected_.contains(device)) return;
    connected_.append(device);
    if (activeDevice_ < 0) activeDevice_ = device;
}

void GamepadRouter::onDisconnected(int device) {
    if (connected_.removeAll(device) == 0) return;
    if (device != activeDevice_) return;
    releaseAll();
    activeDevice_ = connected_.isEmpty() ? -1 : connected_.first();
}

void GamepadRouter::onButton(int device, Button button, bool down) {
    if (device != activeDevice_ || !active_) return;
    const int bit = 1 << int(button);
    if (!down) {
        heldButtons_ &= ~bit;
        return;
    }
    if (heldButtons_ & bit) return;
    heldButtons_ |= bit;
    switch (button) {
        case Button::A: target_->clickMap(Qt::LeftButton); break;
        case Button::B: target_->clickMap(Qt::RightButton); break;
        case Button::X: target_->clickMap(Qt::MiddleButton); break;
        case Button::Start: target_->toggleClientMenu(); break;
        case Button::Y:
        case Button::Select: break;
    }
}

void GamepadRouter::onDpad(int device, int bits) {
    if (device != activeDevice_ || !active_) return;
    dpadBits_ = bits;
    updateDirections();
}

void GamepadRouter::onSticks(int device, double leftX, double leftY, double rightY) {
    if (device != activeDevice_ || !active_) return;
    stickBits_ = gamepad::quantizeStick(leftX, leftY, stickBits_);
    updateDirections();
    if (const int notch = zoom_.update(rightY, clock_.elapsed())) target_->zoomMap(notch);
}

void GamepadRouter::setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    if (!active) releaseAll();
}

void GamepadRouter::updateDirections() {
    const int combined = dpadBits_ | stickBits_;
    if (combined == heldDirBits_) return;
    const auto changes = gamepad::directionChanges(heldDirBits_, combined);
    heldDirBits_ = combined;
    for (const auto& change : changes)
        if (!change.pressed) target_->directionKey(qtKeyForDirection(change.direction), false);
    for (const auto& change : changes)
        if (change.pressed) target_->directionKey(qtKeyForDirection(change.direction), true);
}

void GamepadRouter::releaseAll() {
    dpadBits_ = 0;
    stickBits_ = 0;
    updateDirections();
    heldButtons_ = 0;
    zoom_.reset();
}

}  // namespace fugue::shell
