// A GamepadTarget that writes down what the gamepad asked for.
#pragma once
#include <QStringList>
#include <utility>
#include "shell/gamepadrouter.h"

namespace gamepadfixture {

struct Recorder : fugue::shell::GamepadTarget {
    QStringList log;
    void directionKey(int key, bool pressed) override {
        const char* name = key == Qt::Key_Up      ? "up"
                           : key == Qt::Key_Down  ? "down"
                           : key == Qt::Key_Left  ? "left"
                                                  : "right";
        log << QString(name) + (pressed ? " down" : " up");
    }
    void clickMap(Qt::MouseButton b) override {
        log << (b == Qt::LeftButton ? "left click" : b == Qt::RightButton ? "right click" : "middle click");
    }
    void zoomMap(int notch) override { log << QString("zoom %1").arg(notch); }
    void toggleClientMenu() override { log << "menu"; }
    QStringList take() { return std::exchange(log, {}); }
};

}  // namespace gamepadfixture
