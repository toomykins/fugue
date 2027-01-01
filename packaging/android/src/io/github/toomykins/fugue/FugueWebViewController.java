package io.github.toomykins.fugue;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.Uri;
import android.os.Looper;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.ConsoleMessage;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Native Android WebView wrapper for Fugue's browser panes.
 *
 * <p>Creation and every WebView mutation are marshalled to the Android UI thread; server callbacks are native methods
 * that the C++ side posts back to the Qt GUI thread before touching any Qt object. Navigation policy here mirrors
 * shell/browserpane.cpp: byond:// and local-origin query navigations are intercepted and reported, external links are
 * reported (and only opened by the native side for a click gesture), and file:/javascript: are blocked.
 */
public final class FugueWebViewController {
    private static final String TAG = "FugueWebViewController";
    private static final long CREATE_TIMEOUT_SECONDS = 5;
    private static final int CREATE_PENDING = 0, CREATE_DONE = 1, CREATE_CANCELLED = 2;

    private final Activity mActivity;
    private final long mNativeId;
    private volatile WebView mWebView;
    private volatile String mLocalBase;
    private volatile boolean mDestroyed;

    private FugueWebViewController(Activity activity, long nativeId) {
        mActivity = activity;
        mNativeId = nativeId;
    }

    /**
     * Creates the controller and its WebView on the Android UI thread. Called on that thread it builds the view
     * directly (waiting for itself would deadlock); from any other it waits a bounded time, and a view that is
     * only finished after the wait gave up is destroyed at once instead of leaking.
     */
    public static FugueWebViewController create(Activity activity, long nativeId) {
        if (activity == null) {
            Log.e(TAG, "create: null activity");
            return null;
        }
        if (Looper.myLooper() == Looper.getMainLooper()) {
            try {
                FugueWebViewController controller = new FugueWebViewController(activity, nativeId);
                controller.initOnUiThread();
                return controller;
            } catch (Throwable t) {
                Log.e(TAG, "create failed", t);
                return null;
            }
        }
        final FugueWebViewController[] result = new FugueWebViewController[1];
        final Throwable[] failure = new Throwable[1];
        final CountDownLatch ready = new CountDownLatch(1);
        final AtomicInteger state = new AtomicInteger(CREATE_PENDING);
        activity.runOnUiThread(() -> {
            try {
                if (state.get() == CREATE_CANCELLED) return;
                FugueWebViewController controller = new FugueWebViewController(activity, nativeId);
                controller.initOnUiThread();
                if (state.compareAndSet(CREATE_PENDING, CREATE_DONE)) {
                    result[0] = controller;
                } else {
                    Log.e(TAG, "create finished after the caller gave up: view destroyed");
                    controller.destroy();
                }
            } catch (Throwable t) {
                failure[0] = t;
                Log.e(TAG, "create failed", t);
            } finally {
                ready.countDown();
            }
        });
        try {
            if (!ready.await(CREATE_TIMEOUT_SECONDS, TimeUnit.SECONDS)
                    && state.compareAndSet(CREATE_PENDING, CREATE_CANCELLED)) {
                Log.e(TAG, "create timed out waiting for Android UI thread");
                return null;
            }
            ready.await();  // timed out only as the view finished: the UI thread is done with it
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            if (!state.compareAndSet(CREATE_PENDING, CREATE_CANCELLED) && result[0] != null) {
                result[0].destroy();  // the view was finished just before the interrupt: nobody will use it
            }
            Log.e(TAG, "create interrupted", e);
            return null;
        }
        if (failure[0] != null) {
            Log.e(TAG, "create failed: " + failure[0]);
            return null;
        }
        return result[0];
    }

    public WebView getWebView() {
        return mWebView;
    }

    private void initOnUiThread() {
        WebView view = new WebView(mActivity);
        view.setLayoutParams(new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        WebSettings settings = view.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setMediaPlaybackRequiresUserGesture(false);
        settings.setCacheMode(WebSettings.LOAD_NO_CACHE);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setJavaScriptCanOpenWindowsAutomatically(false);
        settings.setSupportMultipleWindows(false);
        view.setBackgroundColor(Color.WHITE);
        view.setFocusable(true);
        view.setFocusableInTouchMode(true);
        view.setClickable(true);
        view.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest request) {
                if (request == null || request.getUrl() == null) return true;
                return handleNavigation(request.getUrl().toString(), request.isForMainFrame(),
                        request.isRedirect(), request.hasGesture());
            }

            @Override
            @SuppressWarnings("deprecation")
            public boolean shouldOverrideUrlLoading(WebView v, String url) {
                // Legacy overload: only old WebView providers call it; treat as a gesture-less main-frame navigation.
                return handleNavigation(url, true, false, false);
            }

            @Override
            public void onPageStarted(WebView v, String url, Bitmap favicon) {
                if (url != null) nativeOnPageStarted(mNativeId, url);
            }

            @Override
            public void onPageFinished(WebView v, String url) {
                if (url != null) {
                    nativeOnUrlChanged(mNativeId, url);
                    nativeOnPageFinished(mNativeId, url);
                }
            }

            @Override
            public void doUpdateVisitedHistory(WebView v, String url, boolean isReload) {
                if (url != null) nativeOnUrlChanged(mNativeId, url);
            }

            @Override
            public void onReceivedError(WebView v, WebResourceRequest request, WebResourceError error) {
                if (request == null || !request.isForMainFrame()) return;
                String url = request.getUrl() == null ? "" : request.getUrl().toString();
                int code = error == null ? 0 : error.getErrorCode();
                String desc = error == null || error.getDescription() == null ? "" : error.getDescription().toString();
                nativeOnReceivedError(mNativeId, code, desc, url);
            }
        });
        view.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onReceivedTitle(WebView v, String title) {
                nativeOnReceivedTitle(mNativeId, title == null ? "" : title);
            }

            @Override
            public boolean onConsoleMessage(ConsoleMessage message) {
                if (message != null) {
                    nativeOnConsoleMessage(mNativeId, message.message() == null ? "" : message.message(),
                            message.sourceId() == null ? "" : message.sourceId(), message.lineNumber());
                }
                return false;
            }
        });
        view.setOnFocusChangeListener((v, hasFocus) -> nativeOnFocusChanged(mNativeId, hasFocus));
        mWebView = view;
    }

    private boolean handleNavigation(String url, boolean mainFrame, boolean redirect, boolean gesture) {
        if (url == null) return true;
        Uri uri = Uri.parse(url);
        String scheme = uri.getScheme() == null ? "" : uri.getScheme().toLowerCase();
        if (scheme.equals("byond")) {
            nativeOnByondLink(mNativeId, url);
            return true;
        }
        if (!mainFrame) return false;  // subframes follow the page's origin rules (byond:// excepted above)
        if (scheme.equals("about") || scheme.equals("data") || scheme.equals("blob")) return false;
        String base = mLocalBase;
        if (base != null && !base.isEmpty() && url.startsWith(base) && scheme.equals("http")) {
            if (hasNonInternalQuery(url)) {
                nativeOnLocalQuery(mNativeId, url);
                return true;
            }
            if (hasInternalQuery(url))
                return false;  // our own pane/document page load: let LocalOrigin serve it with the injected bridge
            // A page-initiated navigation to a local-origin URL without our internal parameters (e.g. <a href="self.html">):
            // cancel the raw navigation and let C++ re-issue it with a fresh document id so LocalOrigin injects the bridge
            // before the new page's scripts, just like WebEngine's DocumentCreation script. Served assets also pass through
            // C++ and are loaded unchanged when they are not a published page.
            nativeOnLocalNavigate(mNativeId, url);
            return true;
        }
        if (scheme.equals("http") || scheme.equals("https") || scheme.equals("mailto") || scheme.equals("ftp")) {
            nativeOnExternalLink(mNativeId, url, gesture);
            return true;
        }
        nativeOnBlockedNavigation(mNativeId, url);
        return true;
    }

    private static boolean hasNonInternalQuery(String url) {
        int q = url.indexOf('?');
        if (q < 0 || q == url.length() - 1) return false;
        String hash = url.indexOf('#') >= 0 ? url.substring(url.indexOf('#')) : "";
        String query = url.substring(q + 1, hash.isEmpty() ? url.length() : url.length() - hash.length());
        if (query.isEmpty()) return false;
        for (String part : query.split("&")) {
            if (part.isEmpty()) continue;
            int eq = part.indexOf('=');
            String key = Uri.decode(eq < 0 ? part : part.substring(0, eq));
            if (key.equals("__fuguePane") || key.equals("__fugueDocument")) continue;
            return true;
        }
        return false;
    }

    private static boolean hasInternalQuery(String url) {
        int q = url.indexOf('?');
        if (q < 0 || q == url.length() - 1) return false;
        String hash = url.indexOf('#') >= 0 ? url.substring(url.indexOf('#')) : "";
        String query = url.substring(q + 1, hash.isEmpty() ? url.length() : url.length() - hash.length());
        if (query.isEmpty()) return false;
        for (String part : query.split("&")) {
            if (part.isEmpty()) continue;
            int eq = part.indexOf('=');
            String key = Uri.decode(eq < 0 ? part : part.substring(0, eq));
            if (key.equals("__fuguePane") || key.equals("__fugueDocument")) return true;
        }
        return false;
    }

    private void runOnUi(Runnable task) {
        if (mDestroyed) return;
        if (Looper.myLooper() == Looper.getMainLooper()) {
            try {
                task.run();
            } catch (Throwable t) {
                Log.e(TAG, "UI task failed", t);
            }
            return;
        }
        mActivity.runOnUiThread(() -> {
            try {
                task.run();
            } catch (Throwable t) {
                Log.e(TAG, "UI task failed", t);
            }
        });
    }

    public void setLocalOrigin(String base) {
        mLocalBase = base;
    }

    public void loadUrl(String url) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view == null || mDestroyed) return;
            if (url == null || url.isEmpty()) return;
            try {
                view.loadUrl(url);
            } catch (Throwable t) {
                Log.e(TAG, "loadUrl failed", t);
                nativeOnReceivedError(mNativeId, 0, "loadUrl failed: " + t, url);
            }
        });
    }

    public void loadHtml(String html, String baseUrl) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view == null || mDestroyed) return;
            try {
                String base = baseUrl == null || baseUrl.isEmpty() ? null : baseUrl;
                view.loadDataWithBaseURL(base, html == null ? "" : html, "text/html", "utf-8", null);
            } catch (Throwable t) {
                Log.e(TAG, "loadHtml failed", t);
                nativeOnReceivedError(mNativeId, 0, "loadHtml failed: " + t, "");
            }
        });
    }

    public void evaluateJavascript(String script, long requestId) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view == null || mDestroyed) {
                nativeOnJsResult(mNativeId, requestId, "null");
                return;
            }
            try {
                view.evaluateJavascript(script == null ? "" : script, value -> {
                    try {
                        nativeOnJsResult(mNativeId, requestId, value == null ? "null" : value);
                    } catch (Throwable t) {
                        Log.e(TAG, "JS result callback failed", t);
                    }
                });
            } catch (Throwable t) {
                Log.e(TAG, "evaluateJavascript failed", t);
                nativeOnConsoleMessage(mNativeId, "evaluateJavascript failed: " + t, TAG, 0);
                nativeOnJsResult(mNativeId, requestId, "null");
            }
        });
    }

    public void setBackgroundColor(int color) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view != null && !mDestroyed) view.setBackgroundColor(color);
        });
    }

    public void setInputEnabled(boolean enabled) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view == null || mDestroyed) return;
            view.setClickable(enabled);
            view.setFocusable(enabled);
            view.setFocusableInTouchMode(enabled);
            if (!enabled && view.hasFocus()) view.clearFocus();
        });
    }

    public void setVisible(boolean visible) {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view != null && !mDestroyed) view.setVisibility(visible ? View.VISIBLE : View.INVISIBLE);
        });
    }

    public void pause() {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view != null && !mDestroyed) view.onPause();
        });
    }

    public void resume() {
        runOnUi(() -> {
            WebView view = mWebView;
            if (view != null && !mDestroyed) view.onResume();
        });
    }

    public void destroy() {
        runOnUi(() -> {
            WebView view = mWebView;
            mDestroyed = true;
            if (view == null) return;
            try {
                view.stopLoading();
                view.setWebChromeClient(null);
                view.setWebViewClient(new WebViewClient());
                view.setOnFocusChangeListener(null);
                view.removeAllViews();
                view.destroy();
            } catch (Throwable t) {
                Log.e(TAG, "destroy failed", t);
            } finally {
                mWebView = null;
            }
        });
    }

    private native void nativeOnByondLink(long nativeId, String url);
    private native void nativeOnLocalQuery(long nativeId, String url);
    private native void nativeOnLocalNavigate(long nativeId, String url);
    private native void nativeOnExternalLink(long nativeId, String url, boolean gesture);
    private native void nativeOnBlockedNavigation(long nativeId, String url);
    private native void nativeOnPageStarted(long nativeId, String url);
    private native void nativeOnPageFinished(long nativeId, String url);
    private native void nativeOnReceivedError(long nativeId, int code, String description, String url);
    private native void nativeOnReceivedTitle(long nativeId, String title);
    private native void nativeOnUrlChanged(long nativeId, String url);
    private native void nativeOnConsoleMessage(long nativeId, String message, String source, int line);
    private native void nativeOnJsResult(long nativeId, long requestId, String jsonResult);
    private native void nativeOnFocusChanged(long nativeId, boolean focused);
}
