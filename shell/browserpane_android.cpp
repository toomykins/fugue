// FUGUE_HTML_BACKEND=androidwebview: BrowserPane/BrowserPage around a native android.webkit.WebView.
//
// The Java helper (packaging/android/src/io/github/toomykins/fugue/FugueWebViewController.java) owns the Android
// WebView and all WebView/Gradle Android UI-thread work; C++ wraps the Java View through QWindow::fromWinId and
// QWidget::createWindowContainer, like Qt's own Android WebView plugin, and routes navigation/evaluation/lifecycle
// through JNI. The LocalOrigin HTTP bridge is reused as-is; LocalOrigin injects the bridge script into served HTML
// because native WebView has no DocumentCreation user-script hook. Server callbacks from Java arrive on the Android UI
// thread and are posted to the Qt GUI thread before touching any Qt object.
#include "shell/browserpane.h"
#if FUGUE_HTML_WEBVIEW
#include "pager/redact.h"
#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMetaObject>
#include <QPalette>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSizePolicy>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>
#include <QtCore/qcoreapplication_platform.h>
#include <QtCore/qjniobject.h>
#include <QtCore/qjnienvironment.h>
#include <cstdio>
#include <exception>
#include <memory>
#include <utility>
#include "shell/localorigin.h"
#include "shell/webviewbridge.h"

namespace fugue::shell {

void registerSchemes() {}

namespace {

constexpr const char* kJavaClass = "io/github/toomykins/fugue/FugueWebViewController";
constexpr int kLogUrlMax = 200;

int gNextControllerId = 1;
QHash<int, BrowserPane*> gPanes;

void logBrowser(const QString& line) {
    // Every line through here: a world link's params and secret-named query values never reach fugue.log.
    std::fprintf(stderr, "[browser-android] %s\n",
                 QString::fromStdString(fugue::pager::redactSecretParams(line.toStdString())).toUtf8().constData());
}

QString jstringToQString(JNIEnv* env, jstring s) {
    if (!s) return {};
    const jsize len = env->GetStringLength(s);
    QString out(len, Qt::Uninitialized);
    if (len > 0) env->GetStringRegion(s, 0, len, reinterpret_cast<jchar*>(out.data_ptr().data()));
    return out;
}

struct QueryParts {
    bool hasInternal = false;
    int pane = 0;
    quint64 document = 0;
    QStringList remaining;
};
QueryParts queryParts(const QString& raw) {
    QueryParts out;
    for (const QString& part : raw.split('&', Qt::SkipEmptyParts)) {
        const int eq = part.indexOf('=');
        const QString key = QUrl::fromPercentEncoding(part.left(eq < 0 ? part.size() : eq).toUtf8());
        if (key == QStringLiteral("__fuguePane") || key == QStringLiteral("__fugueDocument")) {
            out.hasInternal = true;
            const QString val = eq < 0 ? QString() : QUrl::fromPercentEncoding(part.mid(eq + 1).toUtf8());
            if (key == QStringLiteral("__fuguePane"))
                out.pane = val.toInt();
            else
                out.document = val.toULongLong();
        } else {
            out.remaining.append(part);
        }
    }
    return out;
}

QString bridgeSnippet(LocalOrigin* origin, int pane, quint64 document) {
    if (!origin || pane <= 0) return {};
    const QString bridge = QString("/%1/__bridge?pane=%2").arg(origin->secret()).arg(pane);
    return fugueBridgeSnippet(bridge, QString("127.0.0.1:%1").arg(origin->port()), document);
}

QString stripInternalForDisplay(const QUrl& url, int* pane = nullptr, quint64* document = nullptr) {
    const QueryParts q = queryParts(url.query(QUrl::FullyEncoded));
    if (pane) *pane = q.pane;
    if (document) *document = q.document;
    return q.remaining.join('&');
}

QVariant parseJsResult(const QString& json) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(("[" + json + "]").toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && doc.isArray() && !doc.array().isEmpty())
        return doc.array().at(0).toVariant();
    return json;
}

template <typename Fn>
void postToPane(int paneId, Fn&& fn) {
    QCoreApplication* app = QCoreApplication::instance();
    if (!app) return;
    QMetaObject::invokeMethod(
        app,
        [paneId, fn = std::forward<Fn>(fn)]() mutable {
            if (BrowserPane* pane = gPanes.value(paneId, nullptr)) fn(pane);
        },
        Qt::QueuedConnection);
}

void registerNativeMethodsOnce();

}  // namespace

// Native callback implementations (Android UI thread -> Qt GUI thread). Friend of BrowserPane.
struct AndroidWebCallbacks {
    static void onByondLink(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativeByondLink(url); });
    }
    static void onLocalQuery(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativeLocalQuery(url); });
    }
    static void onLocalNavigate(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativeLocalNavigate(url); });
    }
    static void onExternalLink(int id, const QString& url, bool gesture) {
        postToPane(id, [url, gesture](BrowserPane* p) { p->nativeExternalLink(url, gesture); });
    }
    static void onBlockedNavigation(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativeBlockedNavigation(url); });
    }
    static void onPageStarted(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativePageStarted(url); });
    }
    static void onPageFinished(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativePageFinished(url); });
    }
    static void onReceivedError(int id, int code, const QString& desc, const QString& url) {
        postToPane(id, [code, desc, url](BrowserPane* p) { p->nativeReceivedError(code, desc, url); });
    }
    static void onReceivedTitle(int id, const QString& title) {
        postToPane(id, [title](BrowserPane* p) { p->nativeReceivedTitle(title); });
    }
    static void onUrlChanged(int id, const QString& url) {
        postToPane(id, [url](BrowserPane* p) { p->nativeUrlChanged(url); });
    }
    static void onConsoleMessage(int id, const QString& message, const QString& source, int line) {
        postToPane(id, [message, source, line](BrowserPane* p) { p->nativeConsoleMessage(message, source, line); });
    }
    static void onJsResult(int id, long long requestId, const QString& json) {
        postToPane(id, [requestId, json](BrowserPane* p) { p->nativeJsResult(requestId, json); });
    }
    static void onFocusChanged(int id, bool focused) {
        postToPane(id, [focused](BrowserPane* p) { p->nativeFocusChanged(focused); });
    }
};

namespace {
void JNICALL jniByondLink(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onByondLink(int(id), jstringToQString(env, url));
}
void JNICALL jniLocalQuery(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onLocalQuery(int(id), jstringToQString(env, url));
}
void JNICALL jniLocalNavigate(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onLocalNavigate(int(id), jstringToQString(env, url));
}
void JNICALL jniExternalLink(JNIEnv* env, jobject, jlong id, jstring url, jboolean gesture) {
    AndroidWebCallbacks::onExternalLink(int(id), jstringToQString(env, url), gesture != JNI_FALSE);
}
void JNICALL jniBlockedNavigation(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onBlockedNavigation(int(id), jstringToQString(env, url));
}
void JNICALL jniPageStarted(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onPageStarted(int(id), jstringToQString(env, url));
}
void JNICALL jniPageFinished(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onPageFinished(int(id), jstringToQString(env, url));
}
void JNICALL jniReceivedError(JNIEnv* env, jobject, jlong id, jint code, jstring desc, jstring url) {
    AndroidWebCallbacks::onReceivedError(int(id), int(code), jstringToQString(env, desc),
                                         jstringToQString(env, url));
}
void JNICALL jniReceivedTitle(JNIEnv* env, jobject, jlong id, jstring title) {
    AndroidWebCallbacks::onReceivedTitle(int(id), jstringToQString(env, title));
}
void JNICALL jniUrlChanged(JNIEnv* env, jobject, jlong id, jstring url) {
    AndroidWebCallbacks::onUrlChanged(int(id), jstringToQString(env, url));
}
void JNICALL jniConsoleMessage(JNIEnv* env, jobject, jlong id, jstring message, jstring source, jint line) {
    AndroidWebCallbacks::onConsoleMessage(int(id), jstringToQString(env, message), jstringToQString(env, source),
                                          int(line));
}
void JNICALL jniJsResult(JNIEnv* env, jobject, jlong id, jlong requestId, jstring json) {
    AndroidWebCallbacks::onJsResult(int(id), (long long)requestId, jstringToQString(env, json));
}
void JNICALL jniFocusChanged(JNIEnv* env, jobject, jlong id, jboolean focused) {
    Q_UNUSED(env);
    AndroidWebCallbacks::onFocusChanged(int(id), focused != JNI_FALSE);
}

const JNINativeMethod kNativeMethods[] = {
    {const_cast<char*>("nativeOnByondLink"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniByondLink)},
    {const_cast<char*>("nativeOnLocalQuery"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniLocalQuery)},
    {const_cast<char*>("nativeOnLocalNavigate"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniLocalNavigate)},
    {const_cast<char*>("nativeOnExternalLink"), const_cast<char*>("(JLjava/lang/String;Z)V"),
     reinterpret_cast<void*>(jniExternalLink)},
    {const_cast<char*>("nativeOnBlockedNavigation"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniBlockedNavigation)},
    {const_cast<char*>("nativeOnPageStarted"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniPageStarted)},
    {const_cast<char*>("nativeOnPageFinished"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniPageFinished)},
    {const_cast<char*>("nativeOnReceivedError"), const_cast<char*>("(JILjava/lang/String;Ljava/lang/String;)V"),
     reinterpret_cast<void*>(jniReceivedError)},
    {const_cast<char*>("nativeOnReceivedTitle"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniReceivedTitle)},
    {const_cast<char*>("nativeOnUrlChanged"), const_cast<char*>("(JLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniUrlChanged)},
    {const_cast<char*>("nativeOnConsoleMessage"), const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;I)V"),
     reinterpret_cast<void*>(jniConsoleMessage)},
    {const_cast<char*>("nativeOnJsResult"), const_cast<char*>("(JJLjava/lang/String;)V"),
     reinterpret_cast<void*>(jniJsResult)},
    {const_cast<char*>("nativeOnFocusChanged"), const_cast<char*>("(JZ)V"),
     reinterpret_cast<void*>(jniFocusChanged)},
};

void registerNativeMethodsOnce() {
    static bool attempted = false;
    static bool ok = false;
    if (attempted) return;
    attempted = true;
    QJniEnvironment env;
    ok = env.registerNativeMethods(kJavaClass, kNativeMethods, int(sizeof(kNativeMethods) / sizeof(kNativeMethods[0])));
    if (!ok) logBrowser(QStringLiteral("native callback registration failed for ") + QString::fromLatin1(kJavaClass));
}
}  // namespace

struct BrowserPane::Impl {
    int controllerId = 0;
    QJniObject controller;
    QJniObject webView;
    QWindow* foreignWindow = nullptr;
    QWidget* container = nullptr;
    bool inputEnabled = true;
    bool created = false;
    int consoleCount = 0;
    int showCount = 0;
    long long nextJsRequest = 1;
    QHash<long long, std::function<void(const QVariant&)>> jsCallbacks;
};

// ------------------------------------------------------------------------------------------------ BrowserPage

BrowserPage::BrowserPage(BrowserPane* owner) : QObject(owner), owner_(owner) {}

void BrowserPage::setBackgroundColor(const QColor& c) {
    if (background_ == c) return;
    background_ = c;
    if (owner_) owner_->applyBackgroundColor(c);
}

void BrowserPage::runJavaScript(const QString& js, const std::function<void(const QVariant&)>& cb) {
    if (owner_) owner_->runJavaScript(js, cb);
}

void BrowserPage::setTitle(const QString& t) {
    if (title_ == t) return;
    title_ = t;
    emit titleChanged(t);
}

void BrowserPage::setUrl(const QUrl& u) {
    if (url_ == u) return;
    url_ = u;
    emit urlChanged(u);
}

// ------------------------------------------------------------------------------------------------ BrowserPane

BrowserPane::BrowserPane(QWidget* parent, QWebEngineProfile*) : QWidget(parent), impl_(std::make_unique<Impl>()) {
    setObjectName("browserPane");
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    page_ = new BrowserPage(this);
    connect(page_, &BrowserPage::byondLink, this, &BrowserPane::byondLink);
    connect(page_, &BrowserPage::topicQuery, this, &BrowserPane::topicQuery);
    connect(page_, &BrowserPage::documentChanging, this, [this] { ready_ = false; });

    impl_->controllerId = gNextControllerId++;
    registerNativeMethodsOnce();
    if (!QNativeInterface::QAndroidApplication::isActivityContext()) {
        logBrowser(QStringLiteral("controller=%1 create skipped: Android context is not an Activity").arg(impl_->controllerId));
        return;
    }
    QJniObject activity = QNativeInterface::QAndroidApplication::context();
    QJniObject controller = QJniObject::callStaticObjectMethod(
        kJavaClass, "create",
        "(Landroid/app/Activity;J)Lio/github/toomykins/fugue/FugueWebViewController;", activity.object(),
        static_cast<jlong>(impl_->controllerId));
    {
        QJniEnvironment env;
        if (env.checkAndClearExceptions()) logBrowser(QStringLiteral("controller=%1 JNI exception creating WebView controller").arg(impl_->controllerId));
    }
    if (!controller.isValid()) {
        logBrowser(QStringLiteral("controller=%1 WebView controller creation failed").arg(impl_->controllerId));
        return;
    }
    impl_->controller = controller;
    impl_->webView = controller.callObjectMethod("getWebView", "()Landroid/webkit/WebView;");
    if (!impl_->webView.isValid() || !impl_->webView.object()) {
        logBrowser(QStringLiteral("controller=%1 WebView controller returned no WebView").arg(impl_->controllerId));
        return;
    }
    gPanes.insert(impl_->controllerId, this);
    impl_->foreignWindow = QWindow::fromWinId(reinterpret_cast<WId>(impl_->webView.object()));
    if (!impl_->foreignWindow) {
        logBrowser(QStringLiteral("controller=%1 QWindow::fromWinId failed for WebView").arg(impl_->controllerId));
        return;
    }
    impl_->container = QWidget::createWindowContainer(impl_->foreignWindow, this, Qt::Widget);
    if (!impl_->container) {
        logBrowser(QStringLiteral("controller=%1 createWindowContainer failed").arg(impl_->controllerId));
        return;
    }
    impl_->container->setFocusPolicy(Qt::StrongFocus);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(impl_->container);
    impl_->created = true;
    impl_->controller.callMethod<void>("setBackgroundColor", "(I)V", static_cast<jint>(QColor(Qt::white).rgba()));
    logBrowser(QStringLiteral("WebView created controller=%1 (pane assigned on attach)").arg(impl_->controllerId));
}

BrowserPane::~BrowserPane() {
    if (impl_) {
        if (impl_->controller.isValid()) {
            impl_->controller.callMethod<void>("destroy", "()V");
            impl_->controller = QJniObject();
        }
        gPanes.remove(impl_->controllerId);
    }
}

void BrowserPane::resizeEvent(QResizeEvent* e) { QWidget::resizeEvent(e); }

void BrowserPane::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (impl_ && impl_->controller.isValid()) {
        impl_->controller.callMethod<void>("resume", "()V");
        if (++impl_->showCount <= 4)
            logBrowser(QStringLiteral("pane=%1 shown (%2x%3)").arg(paneId_).arg(width()).arg(height()));
    }
}

void BrowserPane::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    // Do not call WebView.onPause() here: hidden skin browsers (vg's jukebox) keep running/media playing. The native
    // view visibility itself is managed by Qt's foreign-window container.
    if (impl_ && impl_->controller.isValid())
        logBrowser(QStringLiteral("pane=%1 hidden").arg(paneId_));
}

void BrowserPane::attachOrigin(LocalOrigin* o, int paneId) {
    origin_ = o;
    paneId_ = paneId;
    page_->setOrigin(o);
    if (o) {
        o->setInjector([o](int pane, quint64 document) { return bridgeSnippet(o, pane, document); });
        if (impl_ && impl_->controller.isValid())
            impl_->controller.callMethod<void>("setLocalOrigin", "(Ljava/lang/String;)V", o->base());
    }
    logBrowser(QStringLiteral("pane=%1 attached origin (listening=%2)").arg(paneId_).arg(o && o->listening()));
}

QString BrowserPane::safeUrl(const QUrl& url) const {
    if (origin_ && origin_->owns(url)) {
        QString s = QStringLiteral("origin/") + origin_->fileOf(url);
        const QString remaining = stripInternalForDisplay(url);
        if (!remaining.isEmpty()) s += QStringLiteral("?") + remaining;
        return s.left(kLogUrlMax);
    }
    return url.toString(QUrl::FullyEncoded).left(kLogUrlMax);
}

void BrowserPane::loadToJava(const QString& url) {
    if (!impl_ || !impl_->controller.isValid()) return;
    impl_->controller.callMethod<void>("loadUrl", "(Ljava/lang/String;)V", url);
}

void BrowserPane::setInputEnabledJava(bool enabled) {
    if (!impl_ || !impl_->controller.isValid()) return;
    impl_->controller.callMethod<void>("setInputEnabled", "(Z)V", static_cast<jboolean>(enabled ? 1 : 0));
}

void BrowserPane::setInputEnabled(bool enabled) {
    if (!impl_) return;
    if (impl_->inputEnabled == enabled) return;
    impl_->inputEnabled = enabled;
    setInputEnabledJava(enabled);
    logBrowser(QStringLiteral("pane=%1 input=%2").arg(paneId_).arg(enabled ? QStringLiteral("enabled")
                                                                          : QStringLiteral("disabled")));
}

void BrowserPane::applyBackgroundColor(const QColor& c) {
    if (!impl_ || !impl_->controller.isValid()) return;
    impl_->controller.callMethod<void>("setBackgroundColor", "(I)V", static_cast<jint>(c.rgba()));
}

void BrowserPane::showHtml(const QString& html) {
    QString page = html;
    if (origin_ && paneId_ > 0) page = insertHtmlSnippet(page, bridgeSnippet(origin_, paneId_, document_));
    logBrowser(QStringLiteral("pane=%1 showHtml %2 bytes document=%3").arg(paneId_).arg(page.toUtf8().size()).arg(document_));
    if (impl_ && impl_->controller.isValid()) {
        const QString base = origin_ ? origin_->base() : QString();
        impl_->controller.callMethod<void>("loadHtml", "(Ljava/lang/String;Ljava/lang/String;)V", page, base);
    }
}

void BrowserPane::openFile(const QString& file) {
    ready_ = false;
    if (document_) {
        pending_.clear();
        pendingChars_ = 0;
    }
    ++document_;
    if (!origin_) {
        logBrowser(QStringLiteral("pane=%1 openFile %2 skipped: no origin").arg(paneId_).arg(file));
        return;
    }
    const QString url = origin_->urlFor(file) + QStringLiteral("?__fuguePane=%1&__fugueDocument=%2")
                                               .arg(paneId_)
                                               .arg(document_);
    page_->setUrl(QUrl(url));
    logBrowser(QStringLiteral("pane=%1 document=%2 load file=%3").arg(paneId_).arg(document_).arg(file.left(kLogUrlMax)));
    loadToJava(url);
}

void BrowserPane::clear() { setUrl(QUrl(QStringLiteral("about:blank"))); }

void BrowserPane::setUrl(const QUrl& url) {
    const bool blank = url.toString() == QStringLiteral("about:blank");
    if (blank) {
        ready_ = false;
        pending_.clear();
        pendingChars_ = 0;
    }
    page_->setUrl(url);
    logBrowser(QStringLiteral("pane=%1 setUrl %2").arg(paneId_).arg(safeUrl(url)));
    loadToJava(url.toString(QUrl::FullyEncoded));
}

void BrowserPane::callPage(const QString& fn, const QStringList& args) {
    static const QRegularExpression identifier("^[A-Za-z_$][A-Za-z0-9_$]*$");
    const auto parts = fn.split('.');
    if (fn.size() > 128 || parts.size() > 8) return;
    QJsonArray path, a;
    for (const auto& part : parts) {
        if (!identifier.match(part).hasMatch() || part == "__proto__" || part == "prototype" || part == "constructor")
            return;
        path.append(part);
    }
    for (const QString& s : args) a.append(s);
    auto json = [](const QJsonArray& v) { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); };
    evalWhenReady(
        QString("(function(){const p=%1;let o=window;for(let i=0;i<p.length-1;i++){if(o==null)return;o=o[p[i]];}"
                "if(o==null)return;const f=o[p[p.length-1]];if(typeof f==='function')f.apply(o,%2);})()")
            .arg(json(path), json(a)));
}

void BrowserPane::evalWhenReady(const QString& js) {
    if (js.size() > (1 << 20) || pending_.size() >= 1024 || pendingChars_ + js.size() > (4 << 20)) return;
    pendingChars_ += js.size();
    pending_ << js;
    if (ready_) flush();
}

void BrowserPane::flush() {
    QStringList q;
    q.swap(pending_);
    pendingChars_ = 0;
    for (const QString& js : q) {
        page_->runJavaScript(js);
        callsRun_++;
    }
}

void BrowserPane::markReady() {
    if (ready_) return;
    ready_ = true;
    logBrowser(QStringLiteral("pane=%1 READY (queued calls=%2)").arg(paneId_).arg(pending_.size()));
    flush();
    emit becameReady();
}

void BrowserPane::runJavaScript(const QString& js, const std::function<void(const QVariant&)>& cb) {
    if (!impl_ || !impl_->controller.isValid()) {
        if (cb) cb(QVariant());
        return;
    }
    long long requestId = 0;
    if (cb) {
        requestId = impl_->nextJsRequest++;
        impl_->jsCallbacks.insert(requestId, cb);
    }
    impl_->controller.callMethod<void>("evaluateJavascript", "(Ljava/lang/String;J)V", js,
                                       static_cast<jlong>(requestId));
}

void BrowserPane::openFind() {
    static bool warned = false;
    if (!warned) {
        warned = true;
        logBrowser(QStringLiteral("find-in-page is not supported by the Android WebView backend yet"));
    }
}
void BrowserPane::closeFind() {}
void BrowserPane::findNext(bool) {}

void BrowserPane::nativeByondLink(const QString& url) {
    // Redacted before the cut: a token must never be half shown.
    logBrowser(QStringLiteral("pane=%1 byond intercept %2")
                   .arg(paneId_)
                   .arg(QString::fromStdString(fugue::pager::redactSecretParams(url.toStdString())).left(kLogUrlMax)));
    emit page_->byondLink(QUrl(url, QUrl::TolerantMode));
}

void BrowserPane::nativeLocalQuery(const QString& url) {
    const QUrl u(url, QUrl::TolerantMode);
    const QString remaining = stripInternalForDisplay(u);
    if (!origin_ || !origin_->owns(u)) {
        logBrowser(QStringLiteral("pane=%1 local query ignored (foreign url) %2").arg(paneId_).arg(safeUrl(u)));
        return;
    }
    if (remaining.isEmpty()) return;
    if (!origin_->hasPage(origin_->fileOf(u))) {
        logBrowser(QStringLiteral("pane=%1 local query ignored (no page) %2").arg(paneId_).arg(safeUrl(u)));
        return;
    }
    logBrowser(QStringLiteral("pane=%1 topic query %2").arg(paneId_).arg(remaining.left(kLogUrlMax)));
    emit page_->topicQuery("?" + remaining);
}

void BrowserPane::nativeLocalNavigate(const QString& url) {
    const QUrl u(url, QUrl::TolerantMode);
    if (!origin_ || !origin_->owns(u)) {
        logBrowser(QStringLiteral("pane=%1 local navigate ignored (foreign url) %2").arg(paneId_).arg(safeUrl(u)));
        return;
    }
    const QueryParts q = queryParts(u.query(QUrl::FullyEncoded));
    if (!q.remaining.isEmpty()) {
        // Defensive: a non-internal query on a published page is a Topic, never a page navigation.
        nativeLocalQuery(url);
        return;
    }
    const QString file = origin_->fileOf(u);
    if (origin_->hasPage(file)) {
        ready_ = false;
        ++document_;
        emit page_->documentChanging();
        QString target = origin_->urlFor(file) + QStringLiteral("?__fuguePane=%1&__fugueDocument=%2")
                                                  .arg(paneId_)
                                                  .arg(document_);
        if (u.hasFragment()) target += QStringLiteral("#") + u.fragment(QUrl::FullyEncoded);
        logBrowser(QStringLiteral("pane=%1 local navigate origin/%2 document=%3 (bridge re-injected)")
                       .arg(paneId_)
                       .arg(file.left(kLogUrlMax))
                       .arg(document_));
        page_->setUrl(QUrl(target));
        loadToJava(target);
    } else {
        // A served asset path (browse_rsc or an unknown file): keep the browser's resource request working unchanged.
        ready_ = false;
        emit page_->documentChanging();
        logBrowser(QStringLiteral("pane=%1 local navigate asset origin/%2").arg(paneId_).arg(file.left(kLogUrlMax)));
        page_->setUrl(u);
        loadToJava(u.toString(QUrl::FullyEncoded));
    }
}

void BrowserPane::nativeExternalLink(const QString& url, bool gesture) {
    const QUrl u(url, QUrl::TolerantMode);
    logBrowser(QStringLiteral("pane=%1 external link gesture=%2 %3")
                   .arg(paneId_)
                   .arg(gesture ? 1 : 0)
                   .arg(url.left(kLogUrlMax)));
    if (u.isLocalFile() || url.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        logBrowser(QStringLiteral("pane=%1 refused local file link").arg(paneId_));  // never hand a file to the viewer intent
        return;
    }
    static QElapsedTimer lastOpen;
    if (gesture && (!lastOpen.isValid() || lastOpen.elapsed() > 1000)) {
        lastOpen.restart();
        if (QDesktopServices::openUrl(u))
            logBrowser(QStringLiteral("pane=%1 opened external link").arg(paneId_));
        else
            logBrowser(QStringLiteral("pane=%1 could not open external link").arg(paneId_));
    } else {
        logBrowser(QStringLiteral("pane=%1 refused external navigation").arg(paneId_));
    }
}

void BrowserPane::nativeBlockedNavigation(const QString& url) {
    logBrowser(QStringLiteral("pane=%1 blocked navigation %2").arg(paneId_).arg(url.left(kLogUrlMax)));
}

void BrowserPane::nativePageStarted(const QString& url) {
    const QUrl u(url, QUrl::TolerantMode);
    logBrowser(QStringLiteral("pane=%1 page started %2").arg(paneId_).arg(safeUrl(u)));
    if (origin_ && origin_->owns(u)) emit page_->documentChanging();
    page_->setUrl(u);
}

void BrowserPane::nativePageFinished(const QString& url) {
    const QUrl u(url, QUrl::TolerantMode);
    logBrowser(QStringLiteral("pane=%1 page finished %2").arg(paneId_).arg(safeUrl(u)));
    page_->setUrl(u);
}

void BrowserPane::nativeReceivedError(int code, const QString& description, const QString& url) {
    logBrowser(QStringLiteral("pane=%1 page error code=%2 %3 (%4)")
                   .arg(paneId_)
                   .arg(code)
                   .arg(description.left(160))
                   .arg(safeUrl(QUrl(url, QUrl::TolerantMode))));
    if (mainFrameFailed) mainFrameFailed(code, url);
}

void BrowserPane::nativeReceivedTitle(const QString& title) {
    page_->setTitle(title);
    logBrowser(QStringLiteral("pane=%1 title \"%2\"").arg(paneId_).arg(title.left(120)));
}

void BrowserPane::nativeUrlChanged(const QString& url) {
    const QUrl u(url, QUrl::TolerantMode);
    if (page_->url() == u) return;
    page_->setUrl(u);
    logBrowser(QStringLiteral("pane=%1 url %2").arg(paneId_).arg(safeUrl(u)));
}

void BrowserPane::nativeConsoleMessage(const QString& message, const QString& source, int line) {
    if (!impl_) return;
    ++impl_->consoleCount;
    if (impl_->consoleCount > 30 && impl_->consoleCount % 100 != 0) return;
    std::fprintf(stderr, "[browser-android] pane=%d console %s (%s:%d)\n", paneId_,
                 message.left(400).toUtf8().constData(), source.left(120).toUtf8().constData(), line);
}

void BrowserPane::nativeJsResult(long long requestId, const QString& json) {
    if (!impl_ || requestId == 0) return;
    auto it = impl_->jsCallbacks.find(requestId);
    if (it == impl_->jsCallbacks.end()) return;
    auto cb = std::move(it.value());
    impl_->jsCallbacks.erase(it);
    try {
        cb(parseJsResult(json));
    } catch (const std::exception& e) {
        logBrowser(QStringLiteral("pane=%1 JS callback threw: %2").arg(paneId_).arg(QString::fromUtf8(e.what())));
    } catch (...) {
        logBrowser(QStringLiteral("pane=%1 JS callback threw").arg(paneId_));
    }
}

void BrowserPane::nativeFocusChanged(bool focused) {
    logBrowser(QStringLiteral("pane=%1 focus %2").arg(paneId_).arg(focused ? QStringLiteral("gained")
                                                                           : QStringLiteral("lost")));
    if (focused && impl_ && impl_->inputEnabled && isVisible() &&
        QApplication::focusWidget() != this) {
        setFocus(Qt::OtherFocusReason);
    }
}

}  // namespace fugue::shell
#endif
