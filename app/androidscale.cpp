// Android-only: fullscreen-aware window metrics before QApplication, native-density policy, immersive fullscreen and explicit window fill.
// See app/androidscale.h.
#include "app/androidscale.h"

#ifdef Q_OS_ANDROID
#include <QByteArray>
#include <QEvent>
#include <QGuiApplication>
#include <QInputMethod>
#include <QMetaObject>
#include <QJniEnvironment>
#include <QJniObject>
#include <QPointer>
#include <QScreen>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include "app/androiddiag.h"
#include "shell/imeinset.h"
#include "shell/skinwindow.h"

namespace fugue::app {
namespace {

struct FitState {
    bool measured = false;
    int usablePxW = 0, usablePxH = 0;  // oriented landscape: longest/shortest side
    int fullPxW = 0, fullPxH = 0;
    int cutL = 0, cutT = 0, cutR = 0, cutB = 0;
    int sysL = 0, sysT = 0, sysR = 0, sysB = 0;
    int contentW = 0, contentH = 0;
    double density = 0.0;
    double logicalW = 0.0, logicalH = 0.0;  // usable dp (longest/shortest side)
    double fullLogicalW = 0.0, fullLogicalH = 0.0;
    double fit = 1.0;
    QString path;
};
FitState g_fit;

struct AndroidMetrics {
    int usableW = 0, usableH = 0;
    int fullW = 0, fullH = 0;
    double density = 0.0;
    int cutL = 0, cutT = 0, cutR = 0, cutB = 0;
    int sysL = 0, sysT = 0, sysR = 0, sysB = 0;
    int contentW = 0, contentH = 0;
    QString path;
};

AndroidMetrics readAndroidMetrics() {
    AndroidMetrics m;
    QString text;
    // Java helper finds QtActivity through QtNative.activity() (app class, reflection allowed) with ActivityThread
    // fallbacks, and uses WindowMetrics/WindowInsets on API 30+ with a DisplayMetrics fallback on older devices.
    QJniObject result = QJniObject::callStaticObjectMethod("io/github/toomykins/fugue/FugueAndroidMetrics",
                                                         "usableMetrics", "()Ljava/lang/String;");
    if (result.isValid() && result.object()) text = result.toString();
    if (!text.isEmpty()) {
        const QStringList parts = text.split(',');
        if (parts.size() >= 12) {
            m.usableW = parts.at(0).toInt();
            m.usableH = parts.at(1).toInt();
            m.fullW = parts.at(2).toInt();
            m.fullH = parts.at(3).toInt();
            m.density = parts.at(4).toDouble();
            m.cutL = parts.at(5).toInt();
            m.cutT = parts.at(6).toInt();
            m.cutR = parts.at(7).toInt();
            m.cutB = parts.at(8).toInt();
            m.contentW = parts.at(9).toInt();
            m.contentH = parts.at(10).toInt();
            m.path = parts.at(11);
            if (parts.size() >= 16) {
                m.sysL = parts.at(12).toInt();
                m.sysT = parts.at(13).toInt();
                m.sysR = parts.at(14).toInt();
                m.sysB = parts.at(15).toInt();
            }
            if (m.usableW > 0 && m.usableH > 0 && m.density > 0.0 && m.fullW > 0 && m.fullH > 0) return m;
        }
    }
    // Fallback if the Java helper class is unavailable: full DisplayMetrics (same as the old code; no inset knowledge).
    QJniObject app = QJniObject::callStaticObjectMethod("android/app/ActivityThread", "currentApplication",
                                                       "()Landroid/app/Application;");
    if (app.isValid() && app.object()) {
        QJniObject res = app.callObjectMethod("getResources", "()Landroid/content/res/Resources;");
        if (res.isValid() && res.object()) {
            QJniObject dm = res.callObjectMethod("getDisplayMetrics", "()Landroid/util/DisplayMetrics;");
            if (dm.isValid() && dm.object()) {
                m.fullW = m.usableW = dm.getField<int>("widthPixels");
                m.fullH = m.usableH = dm.getField<int>("heightPixels");
                m.density = double(dm.getField<float>("density"));
                m.path = QStringLiteral("displaymetrics-cpp-fallback");
                if (m.usableW > 0 && m.usableH > 0 && m.density > 0.0) return m;
            }
        }
    }
    return {};
}

}  // namespace

void androidApplyFitScale() {
    const QByteArray preset = qgetenv("QT_SCALE_FACTOR");
    if (!preset.isEmpty()) {
        bool ok = false;
        const double value = preset.toDouble(&ok);
        g_fit.fit = ok && value > 0 ? value : 1.0;
        androidDiagCheckpoint(QStringLiteral("[android] scale setup: QT_SCALE_FACTOR=%1 preset by environment; not overridden")
                                  .arg(QString::fromLatin1(preset)));
        return;
    }

    const AndroidMetrics m = readAndroidMetrics();
    if (m.usableW <= 0 || m.usableH <= 0 || m.fullW <= 0 || m.fullH <= 0 || m.density <= 0.0) {
        androidDiagCheckpoint(QStringLiteral("[android] scale setup: display/window metrics unavailable; QT_SCALE_FACTOR left unset"));
        return;
    }

    // The activity is sensorLandscape, but orient by longest/shortest side so a pre-rotation reading is still landscape.
    // The game runs edge to edge into the display cutout (layoutInDisplayCutoutMode shortEdges/always), so the usable
    // area is the whole display: the measured full size, the laid-out content size and usable+cutout, whichever is
    // largest (WindowMetrics can report the size without the cutout strip). The cutout is logged, not subtracted.
    const int cutW = m.usableW + m.cutL + m.cutR, cutH = m.usableH + m.cutT + m.cutB;
    const int fullW = std::max({std::max(m.fullW, m.fullH), std::max(m.contentW, m.contentH), std::max(cutW, cutH)});
    const int fullH = std::max({std::min(m.fullW, m.fullH), std::min(m.contentW, m.contentH), std::min(cutW, cutH)});
    const int usableW = fullW;
    const int usableH = fullH;
    const double logicalW = double(usableW) / m.density;
    const double logicalH = double(usableH) / m.density;
    const double fullLogicalW = double(fullW) / m.density;
    const double fullLogicalH = double(fullH) / m.density;
    const double fit = 1.0;  // native logical density: skin anchors adapt to the filled available window

    g_fit.measured = true;
    g_fit.usablePxW = usableW;
    g_fit.usablePxH = usableH;
    g_fit.fullPxW = fullW;
    g_fit.fullPxH = fullH;
    g_fit.cutL = m.cutL;
    g_fit.cutT = m.cutT;
    g_fit.cutR = m.cutR;
    g_fit.cutB = m.cutB;
    g_fit.sysL = m.sysL;
    g_fit.sysT = m.sysT;
    g_fit.sysR = m.sysR;
    g_fit.sysB = m.sysB;
    g_fit.contentW = m.contentW;
    g_fit.contentH = m.contentH;
    g_fit.density = m.density;
    g_fit.logicalW = logicalW;
    g_fit.logicalH = logicalH;
    g_fit.fullLogicalW = fullLogicalW;
    g_fit.fullLogicalH = fullLogicalH;
    g_fit.fit = fit;
    g_fit.path = m.path;

    // Do not set QT_SCALE_FACTOR: on Android the window fills the fullscreen display and the world skin's anchors
    // adapt at native density. Downscaling for height made all skin text tiny and left the desk-sized window in the
    // corner. Leave the environment untouched so Qt uses native logical density (factor 1.0). Fullscreen hides the
    // system bars, so usable differs from full only by the display-cutout insets; system bar insets are logged for
    // diagnostics but not subtracted.
    androidDiagCheckpoint(
        QStringLiteral("[android] scale setup: policy=native factor=%1 native=1 path=%2 fullPx=%3x%4 usablePx=%5x%6 "
                       "cutout=%7,%8,%9,%10 sys=%11,%12,%13,%14 content=%15x%16 density=%17 usableDp=%18x%19 "
                       "fullDp=%20x%21 fullscreen=immersive QT_SCALE_FACTOR=unset")
            .arg(fit, 0, 'f', 4)
            .arg(m.path)
            .arg(fullW)
            .arg(fullH)
            .arg(usableW)
            .arg(usableH)
            .arg(m.cutL)
            .arg(m.cutT)
            .arg(m.cutR)
            .arg(m.cutB)
            .arg(m.sysL)
            .arg(m.sysT)
            .arg(m.sysR)
            .arg(m.sysB)
            .arg(m.contentW)
            .arg(m.contentH)
            .arg(m.density, 0, 'f', 3)
            .arg(logicalW, 0, 'f', 1)
            .arg(logicalH, 0, 'f', 1)
            .arg(fullLogicalW, 0, 'f', 1)
            .arg(fullLogicalH, 0, 'f', 1));
}

void androidLogFitScale() {
    QScreen* scr = QGuiApplication::primaryScreen();
    if (!scr) {
        androidDiagCheckpoint(QStringLiteral("[android] scale active: no primary screen"));
        return;
    }
    const QRect g = scr->geometry();
    const QRect a = scr->availableGeometry();
    const double factor = qEnvironmentVariable("QT_SCALE_FACTOR").toDouble() > 0.05
                              ? qEnvironmentVariable("QT_SCALE_FACTOR").toDouble()
                              : 1.0;
    if (g_fit.measured) {
        const double expectedW = g_fit.logicalW / g_fit.fit;
        const double expectedH = g_fit.logicalH / g_fit.fit;
        const double expectedFullW = g_fit.fullLogicalW / g_fit.fit;
        const double expectedFullH = g_fit.fullLogicalH / g_fit.fit;
        const bool honored =
            std::abs(a.width() - expectedW) <= 2.0 && std::abs(a.height() - expectedH) <= 2.0;
        androidDiagCheckpoint(QStringLiteral("[android] scale active: policy=native fullscreen=immersive screen=%1x%2@%3,%4 "
                                             "avail=%5x%6@%7,%8 dpr=%9 logicalDpi=%10 factor=%11 path=%12 usablePx=%13x%14 "
                                             "fullPx=%15x%16 cutout=%17,%18,%19,%20 sys=%21,%22,%23,%24 content=%25x%26 "
                                             "usableDp=%27x%28 expectedAvail=%29x%30 expectedFull=%31x%32 honoredAvail=%33")
                                  .arg(g.width())
                                  .arg(g.height())
                                  .arg(g.x())
                                  .arg(g.y())
                                  .arg(a.width())
                                  .arg(a.height())
                                  .arg(a.x())
                                  .arg(a.y())
                                  .arg(scr->devicePixelRatio(), 0, 'f', 3)
                                  .arg(scr->logicalDotsPerInch(), 0, 'f', 1)
                                  .arg(factor, 0, 'f', 4)
                                  .arg(g_fit.path)
                                  .arg(g_fit.usablePxW)
                                  .arg(g_fit.usablePxH)
                                  .arg(g_fit.fullPxW)
                                  .arg(g_fit.fullPxH)
                                  .arg(g_fit.cutL)
                                  .arg(g_fit.cutT)
                                  .arg(g_fit.cutR)
                                  .arg(g_fit.cutB)
                                  .arg(g_fit.sysL)
                                  .arg(g_fit.sysT)
                                  .arg(g_fit.sysR)
                                  .arg(g_fit.sysB)
                                  .arg(g_fit.contentW)
                                  .arg(g_fit.contentH)
                                  .arg(g_fit.logicalW, 0, 'f', 1)
                                  .arg(g_fit.logicalH, 0, 'f', 1)
                                  .arg(expectedW, 0, 'f', 1)
                                  .arg(expectedH, 0, 'f', 1)
                                  .arg(expectedFullW, 0, 'f', 1)
                                  .arg(expectedFullH, 0, 'f', 1)
                                  .arg(honored ? 1 : 0));
    } else {
        androidDiagCheckpoint(QStringLiteral("[android] scale active: fullscreen=immersive screen=%1x%2@%3,%4 "
                                             "avail=%5x%6@%7,%8 dpr=%9 logicalDpi=%10 factor=%11")
                                  .arg(g.width())
                                  .arg(g.height())
                                  .arg(g.x())
                                  .arg(g.y())
                                  .arg(a.width())
                                  .arg(a.height())
                                  .arg(a.x())
                                  .arg(a.y())
                                  .arg(scr->devicePixelRatio(), 0, 'f', 3)
                                  .arg(scr->logicalDotsPerInch(), 0, 'f', 1)
                                  .arg(factor, 0, 'f', 4));
    }
}

void androidApplyFullscreen(const char* why) {
    QJniObject result = QJniObject::callStaticObjectMethod("io/github/toomykins/fugue/FugueAndroidFullscreen",
                                                         "applyFullscreen", "()Ljava/lang/String;");
    QString path = QStringLiteral("unavailable");
    if (result.isValid() && result.object()) {
        const QString text = result.toString();
        if (!text.isEmpty()) path = text;
    }
    androidDiagCheckpoint(QStringLiteral("[android] fullscreen applied (path=%1 why=%2)")
                              .arg(path)
                              .arg(QString::fromLatin1(why ? why : "unknown")));
}

void androidKeepFullscreen(QWidget* window) {
    androidApplyFullscreen("startup");
    if (!window) return;
    QObject::connect(qApp, &QGuiApplication::applicationStateChanged, window, [](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) androidApplyFullscreen("active");
    });
    // Settle pass: Java's FugueActivity re-applies on attach/resume/focus and at 0/300 ms; this 500 ms pass
    // catches any bars re-shown while Qt creates/paints its surface, then re-fits the window after the
    // fullscreen insets have settled.
    QPointer<QWidget> guard(window);
    QTimer::singleShot(500, window, [guard] {
        if (!guard) return;
        androidApplyFullscreen("settled");
        androidFillWindow(guard, "fullscreenSettled");
    });
}

void androidFillWindow(QWidget* window, const char* why) {
    if (!window || !window->isWindow()) return;
    QScreen* scr = window->screen() ? window->screen() : QGuiApplication::primaryScreen();
    if (!scr) return;
    const QRect full = scr->geometry();  // the whole display, display cutout included
    if (full.width() <= 0 || full.height() <= 0) return;
    const QRect avail = scr->availableGeometry();

    const QRect before = window->geometry();
    const bool wasFullScreen = window->isFullScreen();
    // The main window stays in Qt::WindowFullScreen for good. Qt's Android window (qandroidplatformwindow.cpp,
    // updateSystemUiVisibility) calls QtWindowInsetsController.showFullScreen on every show/raise of a window in that
    // state and showNormal otherwise; showNormal re-shows the system bars, restores decorFitsSystemWindows and sets
    // the cutout mode to NEVER (the black strip). Fullscreen also makes Qt size the window to platformScreen()->geometry().
    if (!wasFullScreen) window->setWindowState(window->windowState() | Qt::WindowFullScreen);
    QWindow* handle = window->windowHandle();
    if (handle && window->isVisible() && handle->geometry() != full)
        handle->setGeometry(full);  // belt and braces; a no-op when Qt already sized it
    const QRect after = window->geometry();

    static QString lastLog;
    const QString now =
        QStringLiteral("[android] window fill (%1): state=%2 fullScreen=%3 (was %4) screen=%5x%6@%7,%8 "
                       "avail=%9x%10@%11,%12 dpr=%13 target=full %14x%15@%16,%17 before=%18x%19@%20,%21 "
                       "after=%22x%23@%24,%25")
            .arg(QString::fromLatin1(why))
            .arg(int(window->windowState()))
            .arg(window->isFullScreen() ? QStringLiteral("yes") : QStringLiteral("NO"))
            .arg(wasFullScreen ? QStringLiteral("yes") : QStringLiteral("no"))
            .arg(full.width())
            .arg(full.height())
            .arg(full.x())
            .arg(full.y())
            .arg(avail.width())
            .arg(avail.height())
            .arg(avail.x())
            .arg(avail.y())
            .arg(scr->devicePixelRatio(), 0, 'f', 3)
            .arg(full.width())
            .arg(full.height())
            .arg(full.x())
            .arg(full.y())
            .arg(before.width())
            .arg(before.height())
            .arg(before.x())
            .arg(before.y())
            .arg(after.width())
            .arg(after.height())
            .arg(after.x())
            .arg(after.y());
    if (now != lastLog) {
        lastLog = now;
        androidDiagCheckpoint(now);
    }
}

namespace {
// Soft keyboard -> SkinWindow bottom inset. Signals (all feed imeSignal, which debounces):
//   source=insets  Java WindowInsets.Type.ime() on API 30+ (native px; also sees WebView text fields)
//   source=layout  Java visible-display-frame comparison on API 28-29 (native px)
//   source=qt      QInputMethod::keyboardRectangle(), raw NATIVE px (qandroidinputcontext.cpp keyboardRect() ->
//                  QtAndroidInput::softwareKeyboardRect(), no QHighDpi), converted here with the window's DPR
// The inset is the larger of the Java and Qt values; shell/imeinset.h holds the (tested) unit math.
struct ImeState {
    QPointer<shell::SkinWindow> win;
    int javaNative = 0;
    bool javaVisible = false;
    int javaSource = -1;
    QTimer* debounce = nullptr;
    QString pendingSource = QStringLiteral("qt");
    QString lastLog;
} g_ime;

constexpr const char* kImeClass = "io/github/toomykins/fugue/FugueImeInsets";

void imeApply() {
    shell::SkinWindow* w = g_ime.win.data();
    if (!w) return;
    QInputMethod* im = QGuiApplication::inputMethod();
    const double dpr = w->devicePixelRatioF();
    const bool qtVisible = im->isVisible();
    const QRectF kb = im->keyboardRectangle();  // native px
    const double windowTop = w->mapToGlobal(QPoint(0, 0)).y();
    const shell::imeinset::RectF raw{kb.x(), kb.y(), kb.width(), kb.height()};
    const shell::imeinset::RectF logical = shell::imeinset::nativeToLogical(raw, dpr);
    const int qtInset = shell::imeinset::insetFromKeyboardRect(qtVisible, raw, dpr, windowTop, w->height());
    const int javaInset = shell::imeinset::insetFromNativeBottom(g_ime.javaNative, g_ime.javaVisible, dpr, w->height());
    const int inset = shell::imeinset::combine(javaInset, qtInset);
    const int before = w->bottomInset();
    const bool apply = shell::imeinset::worthApplying(before, inset);
    const QString line =
        QStringLiteral("[android] IME source=%1 height=%2 (qt=%3 java=%4 javaSrc=%5) qtVisible=%6 rawRectPx=%7,%8 %9x%10 "
                       "logicalRect=%11,%12 %13x%14 javaPx=%15 dpr=%16 window=%17x%18@y%19 was=%20 applied=%21")
            .arg(g_ime.pendingSource)
            .arg(inset)
            .arg(qtInset)
            .arg(javaInset)
            .arg(g_ime.javaSource)
            .arg(qtVisible ? 1 : 0)
            .arg(raw.x, 0, 'f', 0)
            .arg(raw.y, 0, 'f', 0)
            .arg(raw.w, 0, 'f', 0)
            .arg(raw.h, 0, 'f', 0)
            .arg(logical.x, 0, 'f', 1)
            .arg(logical.y, 0, 'f', 1)
            .arg(logical.w, 0, 'f', 1)
            .arg(logical.h, 0, 'f', 1)
            .arg(g_ime.javaNative)
            .arg(dpr, 0, 'f', 3)
            .arg(w->width())
            .arg(w->height())
            .arg(int(windowTop))
            .arg(before)
            .arg(apply ? 1 : 0);
    if (line != g_ime.lastLog) {
        g_ime.lastLog = line;
        androidDiagCheckpoint(line);
    }
    if (apply) w->setBottomInset(inset);
}

void imeSignal(const QString& source) {
    shell::SkinWindow* w = g_ime.win.data();
    if (!w) return;
    g_ime.pendingSource = source;
    if (!g_ime.debounce) {
        g_ime.debounce = new QTimer(w);
        g_ime.debounce->setSingleShot(true);
        g_ime.debounce->setInterval(60);  // coalesce the burst a keyboard animation produces
        QObject::connect(g_ime.debounce, &QTimer::timeout, g_ime.debounce, [] { imeApply(); });
    }
    g_ime.debounce->start();
}

void JNICALL jniImeInset(JNIEnv*, jclass, jint px, jboolean visible, jint source) {
    if (!qApp) return;
    QMetaObject::invokeMethod(
        qApp,
        [px, visible, source] {
            g_ime.javaNative = int(px);
            g_ime.javaVisible = visible == JNI_TRUE;
            g_ime.javaSource = int(source);
            imeSignal(source == 0 ? QStringLiteral("insets") : QStringLiteral("layout"));
        },
        Qt::QueuedConnection);
}
}  // namespace

void androidWatchIme(shell::SkinWindow* window) {
    if (!window) return;
    g_ime.win = window;
    QInputMethod* im = QGuiApplication::inputMethod();
    // The window is fullscreen/edge to edge and the soft input mode is adjustNothing, so nothing resizes it for the
    // keyboard: the skin client is laid out above it. Qt's signal covers Qt widgets; the Java signal also covers WebView
    // text fields (Qt is not told about those keyboards).
    QObject::connect(im, &QInputMethod::keyboardRectangleChanged, window, [] { imeSignal(QStringLiteral("qt")); });
    QObject::connect(im, &QInputMethod::visibleChanged, window, [] {
        imeSignal(QStringLiteral("qt"));
        QJniObject::callStaticMethod<void>(kImeClass, "probe", "()V");  // API 28-29 layout probe / insets re-read
    });
    static const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeImeInset"), const_cast<char*>("(IZI)V"), reinterpret_cast<void*>(jniImeInset)}};
    QJniEnvironment env;
    if (!env.registerNativeMethods(kImeClass, methods, 1))
        androidDiagCheckpoint(QStringLiteral("[android] IME native registration failed for %1").arg(QString::fromLatin1(kImeClass)));
    QJniObject::callStaticMethod<void>(kImeClass, "flushPending", "()V");
}
namespace {
// Debug aid: Qt re-shows the system bars (showNormal) whenever a REGULAR top-level window (not Popup/Dialog/Sheet) is shown
// or raised without the fullscreen state. Log every such show so a phone log names the culprit.
class TopLevelWatch : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() != QEvent::Show) return false;
        auto* w = qobject_cast<QWidget*>(o);
        if (!w || !w->isWindow()) return false;
        const Qt::WindowFlags f = w->windowFlags();
        const bool nonRegular = (f & (Qt::Popup | Qt::Dialog | Qt::Sheet) & ~Qt::Window) != 0;
        if (nonRegular || w->isFullScreen()) return false;
        androidDiagCheckpoint(QStringLiteral("[android] regular top-level window shown WITHOUT FullScreen (Qt will "
                                             "showNormal -> bars): class=%1 name=%2 flags=0x%3 state=%4")
                                  .arg(QString::fromLatin1(w->metaObject()->className()))
                                  .arg(w->objectName())
                                  .arg(quint32(f), 0, 16)
                                  .arg(int(w->windowState())));
        return false;
    }
};
}  // namespace

void androidWatchTopLevelWindows() {
    if (!qApp) return;
    static TopLevelWatch* watch = new TopLevelWatch(qApp);
    qApp->installEventFilter(watch);
}
void androidKeepWindowFilled(QWidget* window) {
    if (!window) return;
    androidFillWindow(window, "startup");
    QPointer<QWidget> guard(window);
    QScreen* scr = QGuiApplication::primaryScreen();
    if (scr) {
        QObject::connect(scr, &QScreen::availableGeometryChanged, window,
                         [guard](const QRect&) {
                             if (guard) androidFillWindow(guard, "availableGeometryChanged");
                         });
        QObject::connect(scr, &QScreen::geometryChanged, window, [guard](const QRect&) {
            if (guard) androidFillWindow(guard, "geometryChanged");
        });
    }
    QTimer::singleShot(0, window, [guard] {
        if (guard) androidFillWindow(guard, "startupQueued");
    });
    QTimer::singleShot(150, window, [guard] {
        if (guard) androidFillWindow(guard, "startupSettled");
    });
}

}  // namespace fugue::app
#endif
