#include "shell/statbrowsercompact.h"
#include "shell/compactmode.h"

namespace fugue::shell {
namespace {
// "%ON%" is replaced. No raw-string delimiter clash: the script never contains )JS".
const char* kScript = R"JS((function () {
if (window.top !== window || window.__fugueCompactTabs) return;
var ON = %ON%, STAT = %STAT%, PCOL = %PCOL%, panelMode = false, panelTimer = null, toggle = null, container = null, bar = null, label = null, overlay = null, observer = null, scheduled = false, labelClickHandler = null;
var SHORT = 32, MINTABS = 3, nativeOwnerWanted = false, nativeOwner = false, lastNativeLabel = null;
function norm(s) { return String(s == null ? '' : s).replace(/\s+/g, ' ').trim(); }
function shown(el) {
  if (!el || !el.getBoundingClientRect) return false;
  var cs = window.getComputedStyle(el);
  if (cs.display === 'none' || cs.visibility === 'hidden') return false;
  var r = el.getBoundingClientRect();
  return r.width > 0 && r.height > 0;
}
function cls(el) {
  var c = el.className;
  return (c && c.baseVal !== undefined ? c.baseVal : c) || '';
}
// A tab-like element: a short one-line label, with few descendants.
function tabLike(el) {
  if (el.id === 'fugue-compact-tabs' || el.id === 'fugue-compact-list') return false;
  var t = norm(el.textContent);
  if (t.length < 1 || t.length > SHORT) return false;
  if (el.querySelectorAll('*').length > 4) return false;
  if (el.querySelector('input,select,textarea,table,img')) return false;
  return true;
}
function signature(el) { return el.tagName + '|' + cls(el).replace(/\b(active|selected|current|checked|focus|hover)\b/gi, '').replace(/\s+/g, ' ').trim(); }
function isActive(el) {
  if (/\b(active|selected|current|checked)\b/i.test(cls(el))) return true;
  if (el.getAttribute && (el.getAttribute('aria-selected') === 'true' || el.getAttribute('aria-current') === 'page')) return true;
  var inner = el.querySelector && el.querySelector('.active,.selected,.current,[aria-selected="true"]');
  if (inner) return true;
  var kids = el.children;
  for (var i = 0; i < kids.length; i++) if (/\b(active|selected|current|checked)\b/i.test(cls(kids[i]))) return true;
  return false;
}
function tabsOf(c) {
  var out = [];
  if (c.classList && c.classList.contains('StatTabBackground')) {  // the tgui panel's strip: Buttons (wrap) or Tabs (scroll)
    var all = c.querySelectorAll('.Tabs__Tab, .Tabs__tab, .Button');
    for (var j = 0; j < all.length; j++) {
      if (!norm(all[j].textContent)) continue;
      var up = all[j].parentElement && all[j].parentElement.closest('.Tabs__tab');  // a Button inside a Tabs__tab is the same tab
      if (up && c.contains(up)) continue;
      out.push(all[j]);
    }
    return out;
  }
  if (hideEl && hideEl !== c && hideEl.contains(c) && c.children.length) {
    // The page wrapped its tabs in rows inside #menu: the list takes every tab of the same kind in all of them.
    var first = null;
    for (var f = 0; f < c.children.length && !first; f++) if (c.children[f].tagName !== 'SCRIPT' && c.children[f].tagName !== 'STYLE') first = c.children[f];
    if (first) {
      var sig = signature(first), every = hideEl.querySelectorAll(first.tagName);
      for (var m = 0; m < every.length; m++) if (signature(every[m]) === sig && tabLike(every[m])) out.push(every[m]);
      if (out.length) return out;
    }
  }
  for (var i = 0; i < c.children.length; i++) {
    var k = c.children[i];
    if (k.tagName === 'SCRIPT' || k.tagName === 'STYLE' || k.tagName === 'BR') continue;
    if (k.dataset && k.dataset.fugueTabsHidden) continue;
    out.push(k);
  }
  return out;
}
function score(c) {
  if (c === document.body || c === document.documentElement) return 0;
  var kids = tabsOf(c);
  if (kids.length < MINTABS) return 0;
  var like = kids.filter(tabLike);
  if (like.length < MINTABS || like.length < kids.length * 0.8) return 0;
  var counts = {}, best = 0;
  like.forEach(function (k) { var s = signature(k); counts[s] = (counts[s] || 0) + 1; if (counts[s] > best) best = counts[s]; });
  if (best < MINTABS || best < like.length * 0.7) return 0;
  var shownKids = like.filter(shown);
  if (shownKids.length < MINTABS && !container) return 0;
  var r = c.getBoundingClientRect();
  var limit = Math.max(120, window.innerHeight * 0.3);
  if (r.top > limit && c.id !== 'menu') return 0;  // a tab strip is at the top of the page
  var s = like.length;
  if (c.id === 'menu' || /tablist/i.test(c.getAttribute('role') || '')) s += 100;
  if (/\b(tabs?|menu|nav)\b/i.test(cls(c)) || /tabs?|menu|nav/i.test(c.id || '')) s += 20;
  return s;
}
// Only a recognised statbrowser page is ever touched. The tg / Bee statbrowser is a static page with
// <div id="menu"> (the tab strip: one div.button > a per tab) and <div id="statcontent">. tgui windows (#react-root),
// tgchat and any other page are skipped outright: there is no generic "list near the top" heuristic.
function foreign() {
  return !!(document.getElementById('react-root') || document.getElementById('chat') ||
    document.querySelector('.tgui, [class*="tgui-"], [class*="Chat"], #tgui-root, [data-tgui]'));
}
// Positive markers of the statbrowser: its #statcontent, or its #menu holding three or more .button tabs.
function panelEl() { return document.querySelector('.StatTabBackground'); }  // the tgui chat panel's stat tab strip (NSV, Bee)
function recognised() {
  if (panelEl()) return true;  // the one tgui page this script works with: its Stat strip is a CSS-only change (see installPanel)
  if (foreign()) return false;
  if (document.getElementById('statcontent')) return true;
  var m = document.getElementById('menu');
  return !!m && m.querySelectorAll('.button').length >= MINTABS;
}
// The tab container is looked for inside #menu only (the page's own strip may wrap its tabs in rows or a wrapper); #menu itself is
// what gets hidden. A page with a #statcontent and no #menu looks in the page's top-level blocks.
var hideEl = null;
function detect() {
  if (!recognised()) return null;
  var root = document.getElementById('menu'), cands;
  if (root) cands = [root].concat(Array.prototype.slice.call(root.querySelectorAll('div,ul,ol,nav,span,section')));
  else cands = Array.prototype.slice.call(document.querySelectorAll('div,ul,ol,nav,section,header'));
  var best = null, bestScore = 0;
  for (var i = 0; i < cands.length && i < 400; i++) {
    var s = score(cands[i]);
    if (s > bestScore) { best = cands[i]; bestScore = s; }  // the outermost on a tie
  }
  hideEl = best && root && root.contains(best) ? root : best;
  return best;
}
function buildBar() {
  var b = document.createElement('div');
  b.id = 'fugue-compact-tabs';
  b.style.cssText = 'position:static;z-index:2147483000;display:flex;box-sizing:border-box;padding:' +
    (panelMode ? '1px' : '0') + ';gap:4px;';
  var btn = document.createElement('button');
  btn.type = 'button';
  btn.style.cssText = 'display:block;flex:1 1 0;min-width:0;min-height:44px;box-sizing:border-box;margin:0;padding:6px 10px;text-align:left;font:inherit;font-size:15px;border:1px solid;border-radius:6px;';
  btn.addEventListener('click', function (e) { e.preventDefault(); openList(); });
  b.appendChild(btn);
  label = btn;
  labelTextNode = document.createTextNode('');
  labelText = null;
  btn.appendChild(labelTextNode);
  var ar = document.createElement('span');  // a drawn down triangle, built once: the glyph may be missing from a phone's fonts
  ar.style.cssText = 'display:inline-block;margin-left:8px;vertical-align:middle;border-left:6px solid transparent;border-right:6px solid transparent;border-top:8px solid currentColor;';
  btn.appendChild(ar);
  // Hide the status pane (the host collapses it).
  var t = document.createElement('button');
  t.type = 'button';
  t.id = 'fugue-compact-status-toggle';
  t.setAttribute('aria-label', 'Hide status');
  t.title = 'Hide status';
  var up = document.createElement('span');  // a drawn up triangle
  up.style.cssText = 'display:inline-block;vertical-align:middle;border-left:7px solid transparent;border-right:7px solid transparent;border-bottom:9px solid currentColor;';
  t.appendChild(up);
  t.style.cssText = 'display:none;flex:0 0 44px;min-height:44px;box-sizing:border-box;margin:0;padding:0;font:inherit;font-size:16px;border:1px solid;border-radius:6px;';
  t.addEventListener('click', function (e) { e.preventDefault(); if (panelMode) setPanelCollapsed(true, true); else tell('toggle-status'); });
  b.appendChild(t);
  toggle = t;
  // The same row while the stat part is collapsed: "▸ Status", tap to expand.
  var rs = document.createElement('button');
  rs.type = 'button';
  rs.id = 'fugue-compact-stat-show';
  rs.setAttribute('aria-label', 'Show status');
  rs.title = 'Show status';
  rs.style.cssText = 'display:none;flex:1 1 0;min-width:0;min-height:44px;box-sizing:border-box;margin:0;padding:6px 10px;text-align:left;font:inherit;font-size:15px;border:1px solid;border-radius:6px;';
  var rt = document.createElement('span');  // a drawn right triangle: tap to expand
  rt.style.cssText = 'display:inline-block;margin-right:8px;vertical-align:middle;border-left:9px solid currentColor;border-top:6px solid transparent;border-bottom:6px solid transparent;';
  rs.appendChild(rt);
  rs.appendChild(document.createTextNode('Status'));
  rs.addEventListener('click', function (e) { e.preventDefault(); setPanelCollapsed(false, true); });
  b.appendChild(rs);
  restoreBtn = rs;
  // The chat's tabs, as a dropdown beside it.
  var cb = document.createElement('button');
  cb.type = 'button';
  cb.id = 'fugue-compact-chat-tabs';
  cb.style.cssText = 'display:block;flex:1 1 0;min-width:0;min-height:44px;box-sizing:border-box;margin:0;padding:6px 10px;text-align:left;font:inherit;font-size:15px;border:1px solid;border-radius:6px;';
  cb.addEventListener('click', function (e) { e.preventDefault(); openChatList(); });
  b.appendChild(cb);
  chatBtn = cb;
  chatTextNode = document.createTextNode('');
  chatText = null;
  cb.appendChild(chatTextNode);
  var car = document.createElement('span');  // a drawn down triangle
  car.style.cssText = 'display:inline-block;margin-left:8px;vertical-align:middle;border-left:6px solid transparent;border-right:6px solid transparent;border-top:8px solid currentColor;';
  cb.appendChild(car);
  return b;
}
function current() {
  var tabs = tabsOf(container);
  for (var i = 0; i < tabs.length; i++) if (isActive(tabs[i])) return tabs[i];
  return null;
}
function refreshLabel() {
  if (!container || !label || !labelTextNode) return;
  var cur = current(), tabs = tabsOf(container);
  var text = cur ? norm(cur.textContent) : (tabs.length ? norm(tabs[0].textContent) : '');
  if (text !== labelText) {
    labelText = text;
    labelTextNode.nodeValue = text;
  }
  if (nativeOwner && text !== lastNativeLabel) {
    lastNativeLabel = text;
    tell('status-label:' + encodeURIComponent(text));
  }
}
)JS"
R"JS(
function tell(op) { try { window.cef_to_byond('byond://__fugue_compact?op=' + op); } catch (x) {} }
// A one-time diagnostic for Logs -> Copy: class/id names only, never text.
function pathOf(el) {
  var out = [];
  for (var a = el; a && a.nodeType === 1 && a !== document.documentElement && out.length < 8; a = a.parentElement) {
    var s = a.tagName.toLowerCase();
    if (a.id) s += '#' + a.id;
    if (a.className && typeof a.className === 'string' && a.className.trim())
      s += '.' + a.className.trim().split(/\s+/).slice(0, 5).join('.');
    out.push(s);
  }
  return out.join('<');
}
function chromeVersion() {
  var m = navigator.userAgent.match(/Chrome\/([0-9.]+)/);
  return m ? m[1] : 'na';
}
// The latest layout state for Logs -> Copy (the host keeps the last line as a section). Classes only, never text.
function flushDiag() {
  diagTimer = null;
  if (pendingDiag === lastDiag) return;
  lastDiag = pendingDiag;
  ++diags;
  tell('diag ' + encodeURIComponent(lastDiag));
}
function sendDiag() {
  if (!container) return;
  var cs = getComputedStyle(container);
  var sec = container.querySelector('.Section');
  var rules = -1;
  try { rules = panelStyle && panelStyle.sheet ? panelStyle.sheet.cssRules.length : -1; } catch (x) { rules = -2; }  // -2: a CSP-blocked sheet
  pendingDiag =
    (panelMode ? 'panel ' : 'menu ') + pathOf(container) +
    ' disp=' + cs.display + ' h=' + Math.round(container.getBoundingClientRect().height) +
    ' sheet=' + (panelStyle && document.documentElement.contains(panelStyle) ? 1 : 0) + ' rules=' + rules +
    ' tab=' + (sec ? getComputedStyle(sec).display : '-') +
    ' stack=' + (markedStack ? 1 : 0) + ' chat=' + (chatStrip() ? 1 : 0) + ' col=' + (PCOL ? 1 : 0) +
    ' ua=' + chromeVersion();
  if (pendingDiag === lastDiag) return;  // only a change is sent
  if (!lastDiag) { flushDiag(); return; }  // the first one goes out at once
  if (!diagTimer) diagTimer = setTimeout(flushDiag, 3000);  // then at most one per 3 s
}function closeList() { var was = !!overlay; if (overlay && overlay.parentNode) overlay.parentNode.removeChild(overlay); overlay = null; listSources = null; if (was) tell('list-closed'); return was; }
// Escape closes the list; the host calls __fugueCompactClose() for the Android Back key when it can.
document.addEventListener('keydown', function (e) { if (overlay && (e.key === 'Escape' || e.key === 'Esc')) { e.preventDefault(); e.stopPropagation(); closeList(); } }, true);
var listSources = null;  // what the open list was made from, for both dropdowns
function openListFor(sources, active) {
  closeList();
  if (!sources || !sources.length) return;
  listSources = sources;
  overlay = document.createElement('div');
  overlay.id = 'fugue-compact-list';
  overlay.style.cssText = 'position:fixed;left:0;top:0;right:0;bottom:0;z-index:2147483647;background:rgba(0,0,0,.45);';
  var bg = palette ? palette.bg : '#262626', fg = palette ? palette.fg : '#eee';
  var ac = palette ? palette.accent : '#3b6ea5', acf = palette ? palette.accentFg : '#fff';
  var panel = document.createElement('div');
  panel.style.cssText = 'position:absolute;left:8px;right:8px;top:8px;max-height:calc(100% - 16px);overflow-y:auto;-webkit-overflow-scrolling:touch;background:' + bg + ';color:' + fg + ';border:1px solid ' + fg + ';border-radius:8px;font-family:sans-serif;';
  sources.forEach(function (tab) {
    var row = document.createElement('div');
    var isCur = tab === active;
    row.textContent = tabLabel(tab);
    row.style.cssText = 'box-sizing:border-box;min-height:48px;line-height:48px;padding:0 16px;font-size:17px;border-bottom:1px solid ' + fg + ';' + (isCur ? 'background:' + ac + ';color:' + acf + ';font-weight:bold;' : '');
    row.addEventListener('click', function (e) {
      e.stopPropagation();
      closeList();
      tab.click();  // the page's own handler: its state stays the page's
      setTimeout(function () { refreshLabel(); refreshChat(); }, 50);
    });
    panel.appendChild(row);
  });
  overlay.addEventListener('click', closeList);
  overlay.appendChild(panel);
  document.body.appendChild(overlay);
  tell('list-open');  // the host's Back key closes the list before anything else
  var curRow = panel.children[sources.indexOf(active)];
  if (curRow && curRow.scrollIntoView) curRow.scrollIntoView({ block: 'center' });
}
function openList() { if (container) openListFor(tabsOf(container), current()); }
function openChatList() { var t = chatTabs(); openListFor(t, activeChat(t)); }
function uninstall() {
  closeList();
  nativeOwner = nativeOwnerWanted = false;
  lastNativeLabel = null;
  var h = hideEl || container;
  if (h && h.dataset && h.dataset.fugueTabsHidden) {
    h.style.display = h.dataset.fugueOldDisplay || '';
    delete h.dataset.fugueTabsHidden;
    delete h.dataset.fugueOldDisplay;
  }
  if (panelMode) {
    document.documentElement.classList.remove('fugue-compact-panel', 'fugue-stat-collapsed');
    unmarkStack();
    restoreForced();  // every property the strip, the chat row and the marks were given goes back to what it had
    if (panelTimer) { clearInterval(panelTimer); panelTimer = null; }
    if (diagTimer) { clearTimeout(diagTimer); diagTimer = null; }
    if (themeObserver) { themeObserver.disconnect(); themeObserver = null; }
    window.removeEventListener('resize', syncBar);
    window.removeEventListener('scroll', syncBar, { capture: true });
    if (panelStyle && panelStyle.parentNode) panelStyle.parentNode.removeChild(panelStyle);
    panelStyle = null;
    palette = null;  // the next install reads the colours again
    panelMode = false;
  }
  if (container && labelClickHandler) container.removeEventListener('click', labelClickHandler, true);
  if (bar && bar.parentNode) bar.parentNode.removeChild(bar);
  bar = null; label = null; labelTextNode = null; labelText = null; toggle = null; restoreBtn = null; chatBtn = null; chatTextNode = null; chatText = null; container = null; hideEl = null;
  if (observer) { observer.disconnect(); observer = null; }
}
)JS"
R"JS(// ---- The tgui chat panel (NSV, Bee): its Stat tabs, its chat tabs and its chat are one React page. One shared opaque row
// at the top replaces both tab strips: the stat dropdown and its collapse toggle on the left, the chat dropdown on the
// right. The row is ours (a body child over the strip's reserved 46 px row, outside every React node); the page's tab rows
// are hidden with inline styles set through CSSOM, which a page's style-src CSP does not block, and the stylesheet is only
// a helper, re-created if removed. A pick clicks the page's own button. Colours are read from the page itself, so any
// theme works. Every property forced this way is recorded and restored when compact mode goes off.
var panelStyle = null, markedStack = null, markedDrag = null, markedChat = null;
var forced = [], labelTextNode = null, labelText = null, pendingDiag = '', lastDiag = '', diagTimer = null;
var applies = 0, diags = 0, probed = false, palette = null, themeObserver = null, themeScheduled = false;
var chatBtn = null, restoreBtn = null, chatTextNode = null, chatText = null;
function ensureStyle() {
  if (panelStyle && panelStyle.parentNode && document.documentElement.contains(panelStyle)) return;
  panelStyle = document.createElement('style');
  panelStyle.id = 'fugue-compact-style';
  panelStyle.textContent =
    '.fugue-compact-panel .StatTabBackground{height:46px!important;min-height:46px!important;max-height:46px!important;overflow:hidden!important;padding:0!important;margin:0!important;border:0!important}' +
    '.fugue-compact-panel .StatTabBackground>*{display:none!important}' +  // no rows kept: the slot is the bar's one row
    '.fugue-stat-collapsed [data-fugue-stat="drag"]{display:none!important}';
  (document.head || document.documentElement).appendChild(panelStyle);
}
// CSSOM writes: a style-src CSP blocks style elements and attributes from markup, not these. Each forced property keeps
// what it had, so uninstall() puts the page back exactly.
function force(el, prop, val) {
  if (!el) return;
  if (el.style.getPropertyValue(prop) === val && el.style.getPropertyPriority(prop) === 'important') return;
  var known = false;
  for (var i = 0; i < forced.length; i++) if (forced[i].el === el && forced[i].prop === prop) { known = true; break; }
  if (!known) forced.push({ el: el, prop: prop, val: el.style.getPropertyValue(prop), prio: el.style.getPropertyPriority(prop) });
  el.style.setProperty(prop, val, 'important');
}
function release(el, prop) {
  for (var i = forced.length - 1; i >= 0; i--) {
    var f = forced[i];
    if (f.el !== el || f.prop !== prop) continue;
    if (f.val) f.el.style.setProperty(f.prop, f.val, f.prio); else f.el.style.removeProperty(f.prop);
    forced.splice(i, 1);
    return;
  }
  // No record: the page's own inline style is left alone (React may have set it).
}
function restoreForced() {
  for (var i = forced.length - 1; i >= 0; i--) {
    var f = forced[i];
    if (f.val) f.el.style.setProperty(f.prop, f.val, f.prio); else f.el.style.removeProperty(f.prop);
  }
  forced = [];
}
// ---- colours: read from the page, never from a theme class
function parseColor(s) {
  var m = String(s).match(/rgba?\(([^)]+)\)/);
  if (!m) return null;
  var p = m[1].split(',').map(function (x) { return parseFloat(x); });
  return { r: p[0] || 0, g: p[1] || 0, b: p[2] || 0, a: p.length > 3 ? p[3] : 1 };
}
function css(c) { return 'rgb(' + Math.round(c.r) + ',' + Math.round(c.g) + ',' + Math.round(c.b) + ')'; }
function luminance(c) {
  function ch(v) { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }
  return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b);
}
function contrast(a, b) {
  var l1 = luminance(a), l2 = luminance(b);
  if (l1 < l2) { var t = l1; l1 = l2; l2 = t; }
  return (l1 + 0.05) / (l2 + 0.05);
}
var BLACK = { r: 0, g: 0, b: 0 }, WHITE = { r: 255, g: 255, b: 255 };
function readable(bg) { return contrast(bg, BLACK) >= contrast(bg, WHITE) ? '#000' : '#fff'; }
// The first ancestor that is not transparent: a theme may paint the page far above the strip.
function opaqueBg(el) {
  for (var a = el; a && a.nodeType === 1; a = a.parentElement) {
    var c = parseColor(getComputedStyle(a).backgroundColor);
    if (c && c.a >= 0.9) return c;
  }
  return null;
}
function readPalette() {
  var sec = document.querySelector('.StatTabBackground .Section') || document.querySelector('.StatTabBackground') || container;
  var bg = opaqueBg(sec);
  // Last fallback only: the OS scheme, when the page paints nothing opaque at all.
  if (!bg) bg = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches ? { r: 32, g: 32, b: 32 } : { r: 238, g: 238, b: 238 };
  var active = document.querySelector('.StatTabBackground .Button--selected, .StatTabBackground .Tab--selected, .StatTabBackground .Tabs__Tab.Tab--selected, .StatTabBackground .Tabs__tab.Tab--selected, .StatTabBackground .selected');
  var acc = active ? parseColor(getComputedStyle(active).backgroundColor) : null;
  if (!acc || acc.a < 0.5) acc = bg;
  return { bg: css(bg), fg: readable(bg), accent: css(acc), accentFg: readable(acc) };
}
function applyPalette() {
  if (!panelMode) return;
  var p = readPalette();
  var key = p.bg + '|' + p.fg + '|' + p.accent + '|' + p.accentFg;
  if (palette && palette.key === key) return;  // nothing changed: no writes
  p.key = key;
  palette = p;
  if (bar) { bar.style.background = palette.bg; bar.style.color = palette.fg; }
  var items = [label, toggle, restoreBtn, chatBtn];
  for (var i = 0; i < items.length; i++) {
    if (!items[i]) continue;
    items[i].style.background = palette.accent;
    items[i].style.color = palette.accentFg;
    items[i].style.borderColor = palette.fg;
  }
}
function scheduleTheme() {
  if (themeScheduled) return;
  themeScheduled = true;
  setTimeout(function () { themeScheduled = false; applyPalette(); refreshLabel(); refreshChat(); }, 250);
}
// A theme switch is a class/style change on html, body or anything in the React root. Our own writes are on the bar
// (outside the root) and on the page's style attributes (not class), and the re-read changes no class, so it cannot loop.
function watchTheme() {
  if (themeObserver) return;
  themeObserver = new MutationObserver(scheduleTheme);
  var o = { attributes: true, attributeFilter: ['class', 'style'] };
  themeObserver.observe(document.documentElement, o);
  if (document.body) themeObserver.observe(document.body, o);
  var root = document.getElementById('react-root');
  if (root) themeObserver.observe(root, { attributes: true, attributeFilter: ['class'], subtree: true });
}
function layoutStrip(c) {
  if (!c) return;
  force(c, 'height', '46px'); force(c, 'min-height', '46px'); force(c, 'max-height', '46px');
  force(c, 'overflow', 'hidden'); force(c, 'padding', '0px'); force(c, 'margin', '0px'); force(c, 'border', '0px');
  for (var i = 0; i < c.children.length; i++) force(c.children[i], 'display', 'none');
}
function markStack(c) {
  // The panel's layout: the stat Stack/Flex, then the drag handle (thin, holding the divider and its number input), then the
  // chat (its own tab strip). An inner Stack inside the stat panel is skipped: what follows it is not a handle.
  // Anything else: the layout is left alone (the strip is still folded, the stat part just cannot be hidden).
  unmarkStack();
  var stack = null, drag = null, chat = null;
  for (var a = c.parentElement; a && a !== document.body; a = a.parentElement) {
    if (!(a.classList.contains('Stack') || a.classList.contains('Flex'))) continue;
    var d = a.nextElementSibling, ch = d && d.nextElementSibling;
    if (!d || !ch) continue;
    if (d.getBoundingClientRect().height > 24 || !d.querySelector('.Divider, input')) continue;
    if (!ch.querySelector('[class*="Chat"], .Tabs')) continue;
    stack = a; drag = d; chat = ch; break;
  }
  if (!stack) return false;
  markedStack = stack; markedDrag = drag; markedChat = chat;
  stack.setAttribute('data-fugue-stat', 'stack');
  drag.setAttribute('data-fugue-stat', 'drag');
  chat.setAttribute('data-fugue-stat', 'chat');
  return true;
}
function unmarkStack() {
  var m = document.querySelectorAll('[data-fugue-stat]');
  for (var i = 0; i < m.length; i++) m[i].removeAttribute('data-fugue-stat');
  if (markedStack) release(markedStack, 'display');
  if (markedDrag) release(markedDrag, 'display');
  if (markedChat) release(markedChat, 'height');
  markedStack = markedDrag = markedChat = null;
}
// ---- the chat's own tab strip, hidden and driven from the shared row
function chatStrip() {
  if (!markedChat) return null;  // no chat marked: never look at the stat strip's own tabs
  var all = markedChat.querySelectorAll('.Tabs');
  for (var i = 0; i < all.length; i++) {
    if (container && container.contains(all[i])) continue;
    if (all[i].querySelector('.Tabs__Tab, .Tabs__tab, .Tab')) return all[i];
  }
  return null;
}
// ChatTabs is a Flex holding the Tabs and, in its own Flex item, the "+" button: find that Flex, not just the Tabs' siblings.
function chatRoot(row) {
  for (var a = row.parentElement; a && a !== markedChat; a = a.parentElement)
    if (a.classList && a.classList.contains('Flex')) return a;
  return row.parentElement;
}
function chatPlus(row) {
  var root = chatRoot(row);
  if (!root) return null;
  var bs = root.querySelectorAll('.Button');
  for (var i = 0; i < bs.length; i++) if (!row.contains(bs[i])) return bs[i];
  return null;
}
function chatTabs() {
  var row = chatStrip(), out = [];
  if (!row) return out;
  var t = row.querySelectorAll('.Tabs__Tab, .Tabs__tab, .Tab');
  for (var i = 0; i < t.length; i++) out.push(t[i]);
  var plus = chatPlus(row);
  if (plus) out.push(plus);  // the "+" (new tab) is an entry too
  return out;
}
// A tab's own name: the text nodes directly in it (the unread badge is a child element, not part of the name).
function tabName(el) {
  var s = '';
  for (var i = 0; i < el.childNodes.length; i++)
    if (el.childNodes[i].nodeType === 3) s += el.childNodes[i].nodeValue;
  s = norm(s);
  return s || norm(el.textContent);  // a tab whose label is nested (Button__content)
}
function tabUnread(el) {
  for (var i = 0; i < el.children.length; i++) {
    var t = norm(el.children[i].textContent);
    if (/^\d+$/.test(t)) return t;  // the unread-count widget
  }
  return '';
}
function tabLabel(el) {
  var n = tabName(el), u = tabUnread(el);
  return (n || '+') + (u ? ' (' + u + ')' : '');
}
function chatTextOf(el) { return tabLabel(el); }
function activeChat(tabs) {
  for (var i = 0; i < tabs.length; i++)
    if (/\b(selected|active|current)\b/i.test(cls(tabs[i])) || tabs[i].querySelector('.selected, .active')) return tabs[i];
  return tabs.length ? tabs[0] : null;
}
// Hides only the tab strip and its "+": the ping/music/settings buttons are never touched.
function hideChatTabs() {
  var row = chatStrip();
  if (!row) return false;
  force(row, 'display', 'none');
  var plus = chatPlus(row);
  if (plus) force(plus, 'display', 'none');
  return true;
}
function refreshChat() {
  if (!chatBtn || !chatTextNode) return;
  if (!markedChat) { chatBtn.style.display = 'none'; return; }  // no chat row identified: no chat dropdown
  chatBtn.style.display = 'block';
  var tabs = chatTabs(), a = activeChat(tabs);
  var text = a ? chatTextOf(a) : 'Chat';
  if (text === chatText) return;
  chatText = text;
  chatTextNode.nodeValue = text;
}
function syncBar() {
  if (!panelMode || !bar) return;
  if (!container) { bar.style.display = 'none'; return; }
  var r = container.getBoundingClientRect();
  if (r.width <= 0 || r.height <= 0) { bar.style.display = 'none'; return; }
  bar.style.display = 'flex';
  bar.style.left = r.left + 'px';
  bar.style.top = r.top + 'px';
  bar.style.width = r.width + 'px';
}
function applyCollapse() {
  if (!markedStack) return false;
  if (PCOL) {
    // The strip's row stays (the shared row is drawn over it); the stat content and the drag handle go, the chat takes
    // everything under the row.
    force(markedStack, 'height', '46px');
    force(markedStack, 'overflow', 'hidden');
    force(markedDrag, 'display', 'none');
    force(markedChat, 'height', 'calc(100% - 46px)');
  } else {
    release(markedStack, 'height');
    release(markedStack, 'overflow');
    release(markedDrag, 'display');
    release(markedChat, 'height');
  }
  return true;
}
function setPanelCollapsed(on, tellHost) {
  PCOL = !!on;
  var ok = applyCollapse();
  if (PCOL && !ok) PCOL = false;  // nothing marked: nothing collapsed
  document.documentElement.classList.toggle('fugue-stat-collapsed', PCOL);
  if (label) label.style.display = PCOL ? 'none' : 'block';
  if (toggle) toggle.style.display = PCOL ? 'none' : (markedStack ? 'block' : 'none');
  if (restoreBtn) restoreBtn.style.display = PCOL ? 'block' : 'none';
  if (chatBtn) chatBtn.style.display = markedChat ? 'block' : 'none';
  if (tellHost) tell(PCOL ? 'panel-collapsed' : 'panel-shown');
  syncBar();
  sendDiag();
  return PCOL;
}
)JS"
R"JS(function installPanel() {
  var c = panelEl();
  if (!c || tabsOf(c).length < MINTABS) return false;
  container = c;
  panelMode = true;
  hideEl = null;
  ensureStyle();
  layoutStrip(c);
  markStack(c);
  document.documentElement.classList.add('fugue-compact-panel');
  bar = buildBar();
  bar.style.position = 'fixed';  // over the strip's one reserved row, outside every React node
  bar.style.zIndex = '2147482000';
  bar.style.left = '0';
  bar.style.top = '0';
  document.body.appendChild(bar);
  hideChatTabs();
  refreshLabel();
  refreshChat();
  applyPalette();
  watchTheme();
  observer = new MutationObserver(onMutations);
  observer.observe(c, { childList: true, subtree: true, attributes: true, characterData: true });
  observeMarks();
  window.addEventListener('resize', syncBar);
  window.addEventListener('scroll', syncBar, { capture: true, passive: true });
  panelTimer = setInterval(keepPanel, 1000);
  setPanelCollapsed(PCOL, false);
  syncBar();
  sendDiag();
  return true;
}
// Our own bar and the styles we write are not page activity; anything else is.
function onMutations(records) {
  for (var i = 0; i < records.length; i++) {
    var t = records[i].target;
    if (bar && (t === bar || bar.contains(t))) continue;
    schedule();
    return;
  }
}
// A re-render that overwrites a marked element's style is corrected at once, not up to a second later.
function observeMarks() {
  if (!observer) return;
  var o = { attributes: true, attributeFilter: ['style'] };
  if (markedStack) observer.observe(markedStack, o);
  if (markedDrag) observer.observe(markedDrag, o);
  if (markedChat) observer.observe(markedChat, o);
}
// Every second and on every page mutation: the page may drop the style element, re-render a strip, or reset a style.
function keepPanel() {
  if (!panelMode || !container) return;
  for (var f = forced.length - 1; f >= 0; f--)  // the page threw a node away: nothing to restore on it
    if (!document.documentElement.contains(forced[f].el)) forced.splice(f, 1);
  var repaired = false;
  if (!panelStyle || !document.documentElement.contains(panelStyle)) { ensureStyle(); repaired = true; }
  layoutStrip(container);
  if (bar && bar.parentNode !== document.body) { document.body.appendChild(bar); repaired = true; }
  if (!markedStack || !document.documentElement.contains(markedStack)) {
    markStack(container);
    observeMarks();
    repaired = true;
  }
  hideChatTabs();
  applyCollapse();
  if (PCOL && !markedStack) setPanelCollapsed(false, true);
  refreshChat();
  syncBar();
  if (repaired) sendDiag();
}
function apply() {
  ++applies;
  scheduled = false;
  if (!ON) { uninstall(); return; }
  if (container && (!document.documentElement.contains(container) || !bar || !document.documentElement.contains(bar))) uninstall();
  if (!container) { install(); return; }
  if (tabsOf(container).length < MINTABS) { uninstall(); return; }
  if (panelMode) keepPanel();
  refreshLabel();
}
function install() {
  if (panelEl()) return installPanel();
  var c = detect();
  if (!c) return false;
  container = c;
  var h = hideEl || c;
  h.dataset.fugueOldDisplay = h.style.display || '';
  h.dataset.fugueTabsHidden = '1';
  bar = buildBar();
  h.parentNode.insertBefore(bar, h);
  h.style.setProperty('display', 'none', 'important');
  nativeOwner = nativeOwnerWanted && !panelMode;
  if (nativeOwner) bar.style.display = 'none';
  if (toggle) toggle.style.display = STAT ? 'block' : 'none';
  if (chatBtn) chatBtn.style.display = 'none';
  refreshLabel();
  sendDiag();
  labelClickHandler = function () { setTimeout(refreshLabel, 0); };
  c.addEventListener('click', labelClickHandler, true);
  observer = new MutationObserver(function () { schedule(); });
  observer.observe(c, { childList: true, subtree: true, attributes: true, characterData: true });
  return true;
}

function schedule() { if (scheduled) return; scheduled = true; setTimeout(apply, 60); }
window.__fugueCompactTabs = function (on) { ON = !!on; schedule(); };
window.__fugueCompactClose = function () { return closeList(); };
window.__fugueCompactStatus = function (offered) { STAT = !!offered; if (toggle && !panelMode) toggle.style.display = STAT ? 'block' : 'none'; };
window.__fugueCompactNativeStatus = function (on) {
  nativeOwnerWanted = !!on;
  if (panelMode) return false;  // NSV/Bee already owns a combined stat/chat row.
  var wasOwner = nativeOwner;
  nativeOwner = nativeOwnerWanted && !!container;
  if (bar) bar.style.display = nativeOwner ? 'none' : 'flex';
  if (nativeOwner) {
    if (!wasOwner) lastNativeLabel = null;
    refreshLabel();
  } else {
    lastNativeLabel = null;
  }
  return nativeOwner;
};
window.__fugueCompactOpenStatusList = function () {
  if (!nativeOwner || panelMode) return false;
  openList();
  return !!overlay;
};
window.__fugueCompactTabsState = function () { return { on: ON, installed: !!container, label: label ? label.textContent : '', toggle: !!toggle && toggle.style.display !== 'none', nativeOwner: nativeOwner, nativeOwnerWanted: nativeOwnerWanted }; };
window.__fugueCompactStats = function () { return { applies: applies, diags: diags, probed: probed }; };
// Tabs are often created after load: watch the document until a strip shows up, then the strip itself.
function start() {
  apply();
  var docObserver = new MutationObserver(function () { if (ON && (!container || !container.isConnected)) schedule(); });
  docObserver.observe(document.documentElement, { childList: true, subtree: true });
  setTimeout(apply, 500);
  // Last probe. A page that is still not a recognised statbrowser is not going to become one: stop watching it.
  setTimeout(function () {
    apply();
    probed = true;
    // A tgui chat panel mounts its Stat strip only after the first stat payload (slow servers take many seconds): keep the
    // (debounced, cheap) observer on such a page; every other unrecognised page stops being watched.
    var tguiPanel = !!document.getElementById('react-root') && !!document.querySelector('[class*="Chat"], .Pane');
    if (!container && !recognised() && !tguiPanel) {
      docObserver.disconnect();
      try { console.log('[fugue-compact] page left alone: statcontent=' + !!document.getElementById('statcontent') + ' menu=' + !!document.getElementById('menu') + ' foreign=' + foreign()); } catch (x) {}
    }
  }, 1500);
}
if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start); else start();
})();)JS";
}  // namespace

QString statTabsCompactScript(bool initiallyOn, bool statusOffered, bool pageStatCollapsed) {
    if (!compact::available()) return {};
    return QString::fromLatin1(kScript)
        .replace(QStringLiteral("%ON%"), initiallyOn ? QStringLiteral("true") : QStringLiteral("false"))
        .replace(QStringLiteral("%STAT%"), statusOffered ? QStringLiteral("true") : QStringLiteral("false"))
        .replace(QStringLiteral("%PCOL%"), pageStatCollapsed ? QStringLiteral("true") : QStringLiteral("false"));
}

}  // namespace fugue::shell
