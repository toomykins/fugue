#include "shell/webviewbridge.h"
#include "shell/compactmode.h"
#include "shell/statbrowsercompact.h"
#include <QRegularExpression>

namespace fugue::shell {

QString fugueScriptTag(const QString& javascript) {
    QString js = javascript;
    js.replace(QStringLiteral("</script"), QStringLiteral("<\\/script"), Qt::CaseInsensitive);
    return QStringLiteral("<script>") + js + QStringLiteral("</script>");
}

QString fugueBridgeScript(const QString& bridgeUrl, const QString& host, quint64 document) {
    return QString(R"JS((function () {
  'use strict';
  if (location.host !== '%1') return;                 // a foreign page in a subframe gets nothing
  if (window.__fugueBridge) return; window.__fugueBridge = 1;
  if (!location.pathname.startsWith('%4')) return;
  var BR = '%2', DOC = '%3';
  function scoped(url) { return String(url) + (String(url).includes('?') ? '&' : '?') + '__fugueDocument=' + DOC; }
  function post(url) {
    try {
      var x = new XMLHttpRequest();
      x.open('POST', BR, true);
      x.onload = function () { var t = x.responseText; if (t) { try { (0, eval)(t); } catch (e) {} } };
      x.send(scoped(url));
    } catch (e) {}
  }
  window.cef_to_byond = post;
  function hubCall(op, key, value) {
    return new Promise(function (resolve) {
      var cbs = window.Byond && window.Byond.__callbacks__;
      if (!cbs) { resolve(null); return; }
      var i = cbs.length; cbs.push(resolve);
      post('byond://hubStorage?op=' + encodeURIComponent(op) + '&key=' + encodeURIComponent(key == null ? '' : key) +
           '&value=' + encodeURIComponent(value == null ? '' : value) + '&callback=Byond.__callbacks__[' + i + ']');
    });
  }
  window.hubStorage = {
    getItem: function (k) { return hubCall('get', k); }, setItem: function (k, v) { return hubCall('set', k, v); },
    removeItem: function (k) { return hubCall('remove', k); }, clear: function () { return hubCall('clear'); }
  };
  // The native uppercase API is independent of tgui's mixed-case Byond helper.
  // Serialize requests so winset/hide and geometry queries retain page order.
  var tail = Promise.resolve(), serial = 0;
  window.__fugueCallbacks = Object.create(null);
  function request(url, answer) {
    return tail = tail.catch(function () {}).then(function () {
      return new Promise(function (resolve, reject) {
        var key = 'c' + (++serial), x = new XMLHttpRequest();
        if (answer) {
          window.__fugueCallbacks[key] = resolve;
          url += '&callback=__fugueCallbacks.' + key;
        }
        x.open('POST', BR, true); x.timeout = 10000;
        function clean() { delete window.__fugueCallbacks[key]; }
        x.onload = function () {
          try { if (answer) { if (!x.responseText) throw new Error('Stale browser document'); (0, eval)(x.responseText); } else resolve(); }
          catch (e) { reject(e); } finally { clean(); }
        };
        x.onerror = x.ontimeout = function () { clean(); reject(new Error('Browser bridge unavailable')); };
        x.send(scoped(url));
      });
    });
  }
  function property(k) { return String(k).replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); }); }
  // An object value is a size or position {x, y}, or a colour {value}.
  function wsval(k, v) {
    if (v == null) return '';
    if (typeof v === 'object') {
      if ('value' in v) return String(v.value);
      if ('x' in v && 'y' in v) return v.x + (/size$/.test(k) ? 'x' : ',') + v.y;
    }
    return String(v);
  }
  function pairs(o) {
    return Object.keys(o || {}).map(function (k) {
      var key = property(k);
      return encodeURIComponent(key) + '=' + encodeURIComponent(wsval(key, o[k]));
    }).join('&');
  }
  var queued = 0;
  function bounded(url, answer) {
    if (queued >= 256 || url.length > 65536) return Promise.reject(new Error('Browser bridge queue full'));
    queued++;
    return request(url, answer).finally(function () { queued--; });
  }
  window.BYOND = {
    winget: function (id, props) {
      return bounded('byond://winget?id=' + encodeURIComponent(id || '') + '&property=' +
        encodeURIComponent((Array.isArray(props) ? props : [props]).map(property).join(';')), true);
    },
    winset: function (id, props) { return bounded('byond://winset?id=' + encodeURIComponent(id || '') + '&' + pairs(props), false); },
    command: function (c) { return window.BYOND.winset(null, { command: c }); },
    topic: function (params) {
      return bounded('byond://?' + Object.keys(params || {}).map(function (k) {
        return encodeURIComponent(k) + '=' + encodeURIComponent(params[k] == null ? '' : params[k]);
      }).join('&'), false);
    }
  };
  // Synchronous, shared by trusted pages at this private world origin. This is
  // session caching, not hubStorage's asynchronous, persisted account store.
  window.domainStorage = window.localStorage;
  document.dispatchEvent(new Event('byond-ready')); window.dispatchEvent(new Event('byond-ready'));
  if (window.top !== window) return;
  // READY: queued BEHIND the page's own ready handlers (jQuery runs them in registration order; this fires from
  // DOMContentLoaded, which is before jQuery's own listener, so jQuery(fn) lands after everything the page registered
  // while parsing). NOT the load event: load waits for every subresource, and on a cold join a chat page's fonts
  // and stylesheets are still arriving.
  function ready() { post('byond://__ready'); }
  document.addEventListener('DOMContentLoaded', function () { if (window.jQuery) window.jQuery(ready); else ready(); });
})();)JS")
               .arg(host, bridgeUrl, QString::number(document), bridgeUrl.section("/__bridge", 0, 0) + '/') +
           statTabsCompactScript(compact::pagesActive(), compact::pagesStatusOffered(), compact::pageStatCollapsed());  // empty unless compact mode is on offer (shell/compactmode.h)
}

QString fugueBridgeSnippet(const QString& bridgeUrl, const QString& host, quint64 document) {
#ifdef Q_OS_ANDROID
    // Android tells every page it runs on a 1x display. vg's NanoUI reports window.devicePixelRatio to the server
    // (nanoui_dpr, layout_default.tmpl) and caches it as client.dpiScale, after which every NanoUI and datum/browser
    // window is requested multiplied by it; tgui and tooltip.js also convert winset/winget geometry with it. This
    // client's BYOND-facing pixels are dp (client dpi = 1), so the page must say 1 as well (BrowseHost::byondDpr is 1).
    // CSS px, layout and media queries are untouched; only JS-sized canvases render at 1x instead of the screen density.
    static const QString dpr = fugueScriptTag(QStringLiteral(
        "try{Object.defineProperty(window,'devicePixelRatio',{get:function(){return 1;},configurable:true});}catch(e){}"));
    return dpr + fugueScriptTag(fugueBridgeScript(bridgeUrl, host, document));
#else
    return fugueScriptTag(fugueBridgeScript(bridgeUrl, host, document));
#endif
}

QString insertHtmlSnippet(const QString& html, const QString& snippet) {
    if (snippet.isEmpty()) return html;
    QString text = html;
    const QRegularExpression head(QStringLiteral("<head\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    const auto hm = head.match(text);
    if (hm.hasMatch()) {
        text.insert(hm.capturedEnd(), snippet);
        return text;
    }
    const QRegularExpression doctype(QStringLiteral("<!doctype\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    const auto dm = doctype.match(text);
    if (dm.hasMatch())
        text.insert(dm.capturedEnd(), snippet);
    else
        text.prepend(snippet);
    return text;
}

}  // namespace fugue::shell
