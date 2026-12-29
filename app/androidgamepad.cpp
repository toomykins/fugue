#include "app/androidgamepad.h"
#include "app/androidback.h"

#ifdef Q_OS_ANDROID
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QWidget>
#include <QtCore/qjniobject.h>
#include <QtCore/qjnienvironment.h>
#include <android/keycodes.h>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <utility>
#include "app/androiddiag.h"
#include "shell/androidpopups.h"
#include "shell/focusfilter.h"
#include "shell/gamepadmap.h"
#include "shell/mapwidget.h"
#include "shell/skinwindow.h"

namespace fugue::app {
namespace {

namespace gamepad = shell::gamepad;

constexpr const char* kJavaClass = "io/github/toomykins/fugue/FugueGamepadInput";

class AndroidGamepad;

// g_gamepad is created/destroyed on the Qt GUI thread and read by JNI callbacks on the Android UI thread. Every
// access goes through gamepadMutex(); queued work holds a QPointer so it never dereferences a destroyed tracker.
// The mutex is never destroyed: the Android UI thread keeps delivering gamepad events while the activity closes, after
// static destruction began, and a lock on a destroyed std::mutex aborts the process.
std::mutex& gamepadMutex() {
    static std::mutex* m = new std::mutex;  // intentionally leaked
    return *m;
}
AndroidGamepad* g_gamepad = nullptr;

QString jstringToQString(JNIEnv* env, jstring s) {
    if (!s) return {};
    const jsize len = env->GetStringLength(s);
    QString out(len, Qt::Uninitialized);
    if (len > 0) env->GetStringRegion(s, 0, len, reinterpret_cast<jchar*>(out.data_ptr().data()));
    return out;
}

int qtKeyForDirection(int bit) {
    switch (bit) {
        case gamepad::Up: return Qt::Key_Up;
        case gamepad::Down: return Qt::Key_Down;
        case gamepad::Left: return Qt::Key_Left;
        case gamepad::Right: return Qt::Key_Right;
        default: return 0;
    }
}

int directionBitsForKeyCode(int keyCode) {
    switch (keyCode) {
        case AKEYCODE_DPAD_UP: return gamepad::Up;
        case AKEYCODE_DPAD_DOWN: return gamepad::Down;
        case AKEYCODE_DPAD_LEFT: return gamepad::Left;
        case AKEYCODE_DPAD_RIGHT: return gamepad::Right;
        case AKEYCODE_DPAD_UP_LEFT: return gamepad::Up | gamepad::Left;
        case AKEYCODE_DPAD_UP_RIGHT: return gamepad::Up | gamepad::Right;
        case AKEYCODE_DPAD_DOWN_LEFT: return gamepad::Down | gamepad::Left;
        case AKEYCODE_DPAD_DOWN_RIGHT: return gamepad::Down | gamepad::Right;
        default: return 0;
    }
}

bool isMappedButton(int keyCode) {
    return keyCode == AKEYCODE_BUTTON_A || keyCode == AKEYCODE_BUTTON_B || keyCode == AKEYCODE_BUTTON_X ||
           keyCode == AKEYCODE_BUTTON_Y || keyCode == AKEYCODE_BUTTON_START || keyCode == AKEYCODE_BUTTON_SELECT;
}

void logGamepad(const QString& line) { androidDiagCheckpoint(QStringLiteral("[android] gamepad ") + line); }

class AndroidGamepad : public QObject {
public:
    AndroidGamepad(shell::FocusFilter* filter, shell::SkinWindow* window) : filter_(filter), window_(window) {
        clock_.start();
        if (qApp) {
            QObject::connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
                if (s != Qt::ApplicationActive) releaseAll();
            });
        }
    }

    void start() {
        QJniObject::callStaticMethod<void>(kJavaClass, "start", "()V");
        logGamepad(QStringLiteral("manager started path=android-inputdevice-listener"));
    }

    void stop() {
        releaseAll();
        QJniObject::callStaticMethod<void>(kJavaClass, "stop", "()V");
    }

    void onConnected(int deviceId) {
        if (connected_.contains(deviceId)) return;
        connected_.append(deviceId);
        if (activeDevice_ < 0) {
            activeDevice_ = deviceId;
        }
    }

    void onDisconnected(int deviceId) {
        const bool wasConnected = connected_.removeAll(deviceId) > 0;
        if (!wasConnected) return;
        const bool wasActive = activeDevice_ == deviceId;
        if (wasActive) {
            releaseAll();
            activeDevice_ = -1;
        }
        if (wasActive && !connected_.isEmpty()) {
            activeDevice_ = connected_.first();
        }
    }

    void onKey(int deviceId, int keyCode, int action) {
        if (deviceId != activeDevice_) return;
        if (action != 0 && action != 1) return;  // ACTION_DOWN / ACTION_UP
        const bool down = action == 0;
        const int dirBits = directionBitsForKeyCode(keyCode);
        if (dirBits) {
            if (down)
                heldDirectionKeys_.insert(keyCode);
            else
                heldDirectionKeys_.remove(keyCode);
            updateDirections();
            return;
        }
        if (!isMappedButton(keyCode)) return;
        if (down) {
            if (heldButtons_.contains(keyCode)) return;
            heldButtons_.insert(keyCode);
            pressButton(keyCode);
        } else {
            if (!heldButtons_.remove(keyCode)) return;
        }
    }

    void onMotion(int deviceId, double lx, double ly, double rx, double ry, double hatX, double hatY) {
        if (deviceId != activeDevice_) return;
        int hat = 0;
        if (hatY < -0.5) hat |= gamepad::Up;
        else if (hatY > 0.5) hat |= gamepad::Down;
        if (hatX < -0.5) hat |= gamepad::Left;
        else if (hatX > 0.5) hat |= gamepad::Right;
        if (hat != hatBits_) {
            hatBits_ = hat;
            updateDirections();
        }
        const int stick = gamepad::quantizeStick(lx, ly, stickBits_);
        if (stick != stickBits_) {
            stickBits_ = stick;
            updateDirections();
        }
        const int notch = zoom_.update(ry, clock_.elapsed());
        if (notch != 0) zoomMap(notch);
    }

private:
    void updateDirections() {
        int keyBits = 0;
        for (int key : heldDirectionKeys_) keyBits |= directionBitsForKeyCode(key);
        const int combined = keyBits | hatBits_ | stickBits_;
        if (combined == heldDirBits_) return;
        const auto changes = gamepad::directionChanges(heldDirBits_, combined);
        for (const auto& change : changes)
            if (!change.pressed) emitDirection(change.direction, false);
        for (const auto& change : changes)
            if (change.pressed) emitDirection(change.direction, true);
        heldDirBits_ = combined;
    }

    void emitDirection(int bit, bool pressed) {
        if (!filter_) return;
        const int key = qtKeyForDirection(bit);
        if (!key) return;
        if (pressed)
            filter_->virtualKeyPress(key, Qt::NoModifier);
        else
            filter_->virtualKeyRelease(key, Qt::NoModifier);
    }

    void pressButton(int keyCode) {
        switch (keyCode) {
            case AKEYCODE_BUTTON_A:
                clickMap(Qt::LeftButton);
                break;
            case AKEYCODE_BUTTON_B:
                clickMap(Qt::RightButton);
                break;
            case AKEYCODE_BUTTON_X:
                clickMap(Qt::MiddleButton);
                break;
            case AKEYCODE_BUTTON_Y:
                break;
            case AKEYCODE_BUTTON_START:
                if (window_) window_->toggleClientMenu();
                break;
            case AKEYCODE_BUTTON_SELECT:
                break;
            default:
                break;
        }
    }

    shell::MapWidget* defaultMap() const {
        if (!window_) return nullptr;
        auto* mw = dynamic_cast<shell::MapWidget*>(window_->map());
        // Only the visible default map with a presented scene may receive synthesized gamepad clicks/zoom; during a
        // skin rebuild the default map can be hidden or have no scene, so no-op (logged by the callers) instead.
        if (!mw || !mw->isVisible() || mw->presentedViewSize().isEmpty()) return nullptr;
        return mw;
    }

    static QPointF mapCenter(shell::MapWidget* map) {
        const QSize view = map->presentedViewSize();
        if (!view.isEmpty()) {
            const QPointF local = map->sceneToWidget(QPointF(view.width() / 2.0, view.height() / 2.0));
            if (map->rect().contains(local.toPoint())) return local;
        }
        return QPointF(map->rect().center());
    }

    void clickMap(Qt::MouseButton button) {
        shell::MapWidget* map = defaultMap();
        if (!map) {
            return;
        }
        const QPointF local = mapCenter(map);
        map->clickAt(local, button, Qt::NoModifier);
    }

    void zoomMap(int notch) {
        shell::MapWidget* map = defaultMap();
        if (!map) {
            return;
        }
        const QPointF local = mapCenter(map);
        map->wheelAt(local, notch, Qt::NoModifier);
    }

    void releaseAll() {
        const int dirs = heldDirBits_;
        if (dirs || stickBits_ || hatBits_ || !heldDirectionKeys_.isEmpty()) {
            heldDirectionKeys_.clear();
            hatBits_ = 0;
            stickBits_ = 0;
            updateDirections();
        }
        heldButtons_.clear();
        zoom_.reset();
    }

    shell::FocusFilter* filter_ = nullptr;
    shell::SkinWindow* window_ = nullptr;
    QList<int> connected_;
    int activeDevice_ = -1;
    QSet<int> heldDirectionKeys_;
    QSet<int> heldButtons_;
    int hatBits_ = 0;
    int stickBits_ = 0;
    int heldDirBits_ = 0;
    gamepad::ZoomRepeat zoom_;
    QElapsedTimer clock_;
};

template <typename Fn>
void postToGamepad(Fn&& fn) {
    std::lock_guard<std::mutex> lock(gamepadMutex());
    if (!g_gamepad) return;
    const QPointer<AndroidGamepad> guard(g_gamepad);
    QMetaObject::invokeMethod(
        g_gamepad,
        [guard, fn = std::forward<Fn>(fn)]() mutable {
            AndroidGamepad* gamepad = guard.data();
            if (gamepad) fn(gamepad);
        },
        Qt::QueuedConnection);
}

jboolean JNICALL jniHasOpenPopup(JNIEnv*, jclass) { return shell::androidHasOpenPopup() ? JNI_TRUE : JNI_FALSE; }

// Android UI thread: only decides and queues. The close itself (closedByPlayer -> on-close) runs on the Qt GUI thread.
jboolean JNICALL jniBackPressed(JNIEnv*, jclass) { return androidBackHandle() ? JNI_TRUE : JNI_FALSE; }

void JNICALL jniConnected(JNIEnv*, jclass, jint deviceId, jstring) {
    postToGamepad([deviceId](AndroidGamepad* g) { g->onConnected(int(deviceId)); });
}

void JNICALL jniDisconnected(JNIEnv*, jclass, jint deviceId) {
    postToGamepad([deviceId](AndroidGamepad* g) { g->onDisconnected(int(deviceId)); });
}

void JNICALL jniKey(JNIEnv*, jclass, jint deviceId, jint keyCode, jint action) {
    postToGamepad([deviceId, keyCode, action](AndroidGamepad* g) {
        g->onKey(int(deviceId), int(keyCode), int(action));
    });
}

void JNICALL jniMotion(JNIEnv*, jclass, jint deviceId, jfloat lx, jfloat ly, jfloat rx, jfloat ry, jfloat hatX,
                       jfloat hatY) {
    postToGamepad([deviceId, lx, ly, rx, ry, hatX, hatY](AndroidGamepad* g) {
        g->onMotion(int(deviceId), double(lx), double(ly), double(rx), double(ry), double(hatX), double(hatY));
    });
}

const JNINativeMethod kNativeMethods[] = {
    {const_cast<char*>("nativeBackPressed"), const_cast<char*>("()Z"), reinterpret_cast<void*>(jniBackPressed)},
    {const_cast<char*>("nativeHasOpenPopup"), const_cast<char*>("()Z"), reinterpret_cast<void*>(jniHasOpenPopup)},
    {const_cast<char*>("nativeOnGamepadConnected"), const_cast<char*>("(ILjava/lang/String;)V"),
     reinterpret_cast<void*>(jniConnected)},
    {const_cast<char*>("nativeOnGamepadDisconnected"), const_cast<char*>("(I)V"),
     reinterpret_cast<void*>(jniDisconnected)},
    {const_cast<char*>("nativeOnGamepadKey"), const_cast<char*>("(III)V"), reinterpret_cast<void*>(jniKey)},
    {const_cast<char*>("nativeOnGamepadMotion"), const_cast<char*>("(IFFFFFF)V"),
     reinterpret_cast<void*>(jniMotion)},
};

void registerNativeMethodsOnce() {
    static bool attempted = false;
    if (attempted) return;
    attempted = true;
    QJniEnvironment env;
    const bool ok = env.registerNativeMethods(
        kJavaClass, kNativeMethods, int(sizeof(kNativeMethods) / sizeof(kNativeMethods[0])));
    if (!ok) logGamepad(QStringLiteral("native callback registration failed for %1").arg(QString::fromLatin1(kJavaClass)));
}

}  // namespace

void startAndroidGamepad(shell::FocusFilter* filter, shell::SkinWindow* window) {
    std::lock_guard<std::mutex> lock(gamepadMutex());
    if (g_gamepad) return;
    registerNativeMethodsOnce();
    g_gamepad = new AndroidGamepad(filter, window);
    g_gamepad->start();
}

void stopAndroidGamepad() {
    AndroidGamepad* old = nullptr;
    {
        std::lock_guard<std::mutex> lock(gamepadMutex());
        old = g_gamepad;
        g_gamepad = nullptr;
    }
    if (!old) return;
    old->stop();
    delete old;
}

}  // namespace fugue::app
#endif
