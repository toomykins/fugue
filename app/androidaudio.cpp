#include "app/androidaudio.h"
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QGuiApplication>
#include <QtCore/qcoreapplication_platform.h>
#include <QtCore/qjnienvironment.h>
#include <QtCore/qjniobject.h>
#include <jni.h>
#include "audio/gate.h"
#include "audio/note.h"

namespace fugue::app {
namespace {
constexpr const char* kJavaClass = "io/github/toomykins/fugue/FugueAudioFocus";

const char* stateName(int s) {
    switch (s) {
        case audio::kAppSuspended: return "suspended";
        case audio::kAppHidden: return "hidden";
        case audio::kAppInactive: return "inactive";
        case audio::kAppActive: return "active";
        default: return "?";
    }
}

// Runs on the AAudio output thread (or the thread closing the sink). QJniObject attaches the calling thread.
bool focusHook(bool acquire) {
    // The APPLICATION context, never the Activity: focus is keyed to the AudioManager instance, and an Activity that is
    // recreated would otherwise leak its request (abandon would go through a different manager and miss).
    QJniObject act = QNativeInterface::QAndroidApplication::context();
    if (!act.isValid()) return false;
    QJniObject ctx = act.callObjectMethod("getApplicationContext", "()Landroid/content/Context;");
    if (!ctx.isValid()) ctx = act;
    if (acquire) {
        const jboolean granted = QJniObject::callStaticMethod<jboolean>(
            kJavaClass, "request", "(Landroid/content/Context;)Z", ctx.object());
        audio::note(std::string("android focus: request -> ") + (granted ? "granted" : "refused"));
        return granted;
    }
    QJniObject::callStaticMethod<void>(kJavaClass, "abandon", "(Landroid/content/Context;)V", ctx.object());
    audio::note("android focus: abandoned");
    return true;
}

// AudioManager.AUDIOFOCUS_* codes go to the focus state machine (audio/gate.h), which decides what each means.
void JNICALL jniFocusChanged(JNIEnv*, jclass, jint change) {
    audio::PlayGate& g = audio::PlayGate::instance();
    g.focus().onFocusChange(int(change));
    audio::note("android focus: change " + std::to_string(int(change)) + " -> state " +
                std::to_string(int(g.focus().state())) + (g.shouldPlay() ? " (playing)" : " (paused)"));
}
const JNINativeMethod kNativeMethods[] = {
    {const_cast<char*>("nativeFocusChanged"), const_cast<char*>("(I)V"), reinterpret_cast<void*>(jniFocusChanged)},
};
}  // namespace

void androidInstallAudio() {
    static bool done = false;
    if (done || !qApp) return;
    done = true;
    QJniEnvironment env;
    if (!env.registerNativeMethods(kJavaClass, kNativeMethods, int(sizeof(kNativeMethods) / sizeof(kNativeMethods[0]))))
        audio::note("android focus: native callback registration failed (focus losses will not pause output)");
    audio::PlayGate& g = audio::PlayGate::instance();
    g.setAppState(int(QGuiApplication::applicationState()));
    g.setFocusHook(&focusHook);
    QObject::connect(qApp, &QGuiApplication::applicationStateChanged, qApp, [](Qt::ApplicationState s) {
        audio::PlayGate::instance().setAppState(int(s));
        audio::note(std::string("android app state -> ") + stateName(int(s)));
    });
}

}  // namespace fugue::app
#endif
