#include "js/prelude.h"

const char* const kVascoPrelude = R"JS(
(() => {
'use strict';
const g = globalThis;
const V = g.__vasco;
const NodeProto = g.__vasco_node_proto;
const doc = g.document;
const isolated = g.__vasco_isolated === true;
delete g.__vasco_isolated;
delete g.__vasco;
delete g.__vasco_node_proto;

g.window = g;
g.self = g;
g.top = g;
g.parent = g;
g.frames = g;

const startTime = Date.now();
g.performance = {
  now: () => Date.now() - startTime,
  timeOrigin: startTime,
  mark() {},
  measure() {},
  getEntries: () => [],
  getEntriesByName: () => [],
  getEntriesByType: () => [],
};

const isNode = (v) => v !== null && typeof v === 'object' && NodeProto.isPrototypeOf(v);

const describe = (v) => {
  if (typeof v === 'string') return v;
  if (v instanceof Error) return `${v.name}: ${v.message}${v.stack ? '\n' + v.stack : ''}`;
  if (isNode(v)) return `<${String(v.nodeName).toLowerCase()}>`;
  try {
    const json = JSON.stringify(v);
    return json === undefined ? String(v) : json;
  } catch (e) {
    return String(v);
  }
};

const report = (e) => V.log('error', 'Uncaught ' + describe(e));

const consoleObject = {};
for (const level of ['log', 'info', 'warn', 'error', 'debug', 'trace']) {
  consoleObject[level] = (...args) => V.log(level, args.map(describe).join(' '));
}
consoleObject.dir = consoleObject.log;
consoleObject.table = consoleObject.log;
consoleObject.assert = (ok, ...args) => { if (!ok) consoleObject.error('Assertion failed:', ...args); };
for (const name of ['group', 'groupCollapsed', 'groupEnd', 'time', 'timeEnd', 'timeLog', 'count', 'countReset', 'clear']) {
  consoleObject[name] = () => {};
}
g.console = consoleObject;

function Node() { throw new TypeError('Illegal constructor'); }
Node.prototype = NodeProto;
Object.assign(Node, { ELEMENT_NODE: 1, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_FRAGMENT_NODE: 11 });
Object.defineProperty(NodeProto, 'constructor', { value: Node, writable: true, configurable: true });
for (const name of ['Node', 'EventTarget', 'Element', 'HTMLElement', 'SVGElement', 'Text', 'CharacterData',
                    'Document', 'HTMLDocument', 'DocumentFragment']) {
  g[name] = Node;
}

const define = (name, get, set) => {
  Object.defineProperty(NodeProto, name, { get, set: set || (() => {}), configurable: true, enumerable: true });
};

const reflected = {
  id: 'id', className: 'class', title: 'title', name: 'name', type: 'type', href: 'href', src: 'src',
  alt: 'alt', placeholder: 'placeholder', rel: 'rel', lang: 'lang', dir: 'dir', htmlFor: 'for',
  action: 'action', method: 'method', target: 'target', role: 'role', content: 'content',
  width: 'width', height: 'height', defaultValue: 'value',
};
for (const [prop, attr] of Object.entries(reflected)) {
  define(prop,
    function () { return this.nodeType === 1 ? (this.getAttribute(attr) ?? '') : undefined; },
    function (v) { this.setAttribute(attr, String(v)); });
}

const flags = {
  hidden: 'hidden', disabled: 'disabled', checked: 'checked', selected: 'selected', required: 'required',
  readOnly: 'readonly', multiple: 'multiple', autofocus: 'autofocus', open: 'open', defaultChecked: 'checked',
  noModule: 'nomodule', async: 'async', defer: 'defer',
};
for (const [prop, attr] of Object.entries(flags)) {
  define(prop,
    function () { return this.nodeType === 1 && this.hasAttribute(attr); },
    function (v) { if (v) this.setAttribute(attr, ''); else this.removeAttribute(attr); });
}

define('innerText', function () { return this.textContent; }, function (v) { this.textContent = v; });
define('attributes', function () {
  return this.nodeType === 1 ? this.getAttributeNames().map((name) => ({ name, value: this.getAttribute(name) })) : null;
});
for (const prop of ['offsetWidth', 'offsetHeight', 'offsetTop', 'offsetLeft', 'clientWidth', 'clientHeight',
                    'clientTop', 'clientLeft', 'scrollWidth', 'scrollHeight', 'scrollTop', 'scrollLeft']) {
  define(prop, () => 0);
}
define('offsetParent', () => null);

const classTokens = (el) => (el.getAttribute('class') || '').split(/\s+/).filter(Boolean);
const classLists = new WeakMap();
define('classList', function () {
  let list = classLists.get(this);
  if (list) return list;
  const el = this;
  const write = (tokens) => {
    const value = tokens.join(' ');
    if (value !== (el.getAttribute('class') || '')) el.setAttribute('class', value);
  };
  list = {
    add: (...names) => { const t = classTokens(el); for (const n of names) if (!t.includes(n)) t.push(n); write(t); },
    remove: (...names) => write(classTokens(el).filter((t) => !names.includes(t))),
    toggle: (name, force) => {
      const has = classTokens(el).includes(name);
      const want = force === undefined ? !has : !!force;
      if (want !== has) (want ? list.add(name) : list.remove(name));
      return want;
    },
    contains: (name) => classTokens(el).includes(name),
    replace: (a, b) => {
      const t = classTokens(el);
      const i = t.indexOf(a);
      if (i < 0) return false;
      t[i] = b;
      write(t);
      return true;
    },
    item: (i) => classTokens(el)[i] ?? null,
    forEach: (fn, thisArg) => classTokens(el).forEach(fn, thisArg),
    toString: () => el.getAttribute('class') || '',
    get length() { return classTokens(el).length; },
    get value() { return el.getAttribute('class') || ''; },
    [Symbol.iterator]: () => classTokens(el)[Symbol.iterator](),
  };
  classLists.set(this, list);
  return list;
});

const kebab = (p) => {
  if (p.startsWith('--')) return p;
  if (p === 'cssFloat') return 'float';
  return p.replace(/[A-Z]/g, (c) => '-' + c.toLowerCase()).replace(/^(webkit|moz|ms)-/, '-$1-');
};
const readStyle = (el) => {
  const out = new Map();
  for (const part of (el.getAttribute('style') || '').split(';')) {
    const i = part.indexOf(':');
    if (i > 0) out.set(part.slice(0, i).trim().toLowerCase(), part.slice(i + 1).trim());
  }
  return out;
};
const setStyle = (el, name, value, priority) => {
  const map = readStyle(el);
  const v = value === null || value === undefined ? '' : String(value).trim();
  if (v === '') map.delete(name);
  else map.set(name, priority === 'important' ? v + ' !important' : v);
  el.setAttribute('style', [...map].map(([k, val]) => `${k}: ${val}`).join('; '));
};
const styleObjects = new WeakMap();
define('style', function () {
  let style = styleObjects.get(this);
  if (style) return style;
  const el = this;
  const api = {
    setProperty: (n, v, p) => setStyle(el, String(n).toLowerCase(), v, p),
    getPropertyValue: (n) => readStyle(el).get(String(n).toLowerCase()) || '',
    getPropertyPriority: () => '',
    removeProperty: (n) => {
      const name = String(n).toLowerCase();
      const old = readStyle(el).get(name) || '';
      setStyle(el, name, '');
      return old;
    },
    item: (i) => [...readStyle(el).keys()][i] || '',
  };
  style = new Proxy({}, {
    get(_, p) {
      if (typeof p !== 'string') return undefined;
      if (Object.prototype.hasOwnProperty.call(api, p)) return api[p];
      if (p === 'cssText') return el.getAttribute('style') || '';
      if (p === 'length') return readStyle(el).size;
      return readStyle(el).get(kebab(p)) || '';
    },
    set(_, p, v) {
      if (typeof p !== 'string') return true;
      if (p === 'cssText') el.setAttribute('style', String(v));
      else setStyle(el, kebab(p), v);
      return true;
    },
    has: (_, p) => typeof p === 'string',
  });
  styleObjects.set(this, style);
  return style;
}, function (v) { this.setAttribute('style', String(v)); });

define('dataset', function () {
  const el = this;
  const attr = (p) => 'data-' + String(p).replace(/[A-Z]/g, (c) => '-' + c.toLowerCase());
  return new Proxy({}, {
    get: (_, p) => (typeof p === 'string' ? (el.getAttribute(attr(p)) ?? undefined) : undefined),
    set: (_, p, v) => { el.setAttribute(attr(p), String(v)); return true; },
    deleteProperty: (_, p) => { el.removeAttribute(attr(p)); return true; },
    has: (_, p) => typeof p === 'string' && el.hasAttribute(attr(p)),
    ownKeys: () => el.getAttributeNames().filter((n) => n.startsWith('data-'))
      .map((n) => n.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase())),
    getOwnPropertyDescriptor: (_, p) => (el.hasAttribute(attr(p))
      ? { value: el.getAttribute(attr(p)), enumerable: true, configurable: true, writable: true }
      : undefined),
  });
});

const toNode = (x) => (isNode(x) ? x : doc.createTextNode(String(x)));
const insertAt = (el, position, node) => {
  switch (String(position).toLowerCase()) {
    case 'beforebegin': if (el.parentNode) el.parentNode.insertBefore(node, el); break;
    case 'afterbegin': el.insertBefore(node, el.firstChild); break;
    case 'beforeend': el.appendChild(node); break;
    case 'afterend': if (el.parentNode) el.parentNode.insertBefore(node, el.nextSibling); break;
    default: throw new SyntaxError('invalid position ' + position);
  }
};
const nodeMethods = {
  append(...items) { for (const x of items) this.appendChild(toNode(x)); },
  prepend(...items) { const first = this.firstChild; for (const x of items) this.insertBefore(toNode(x), first); },
  before(...items) { const p = this.parentNode; if (p) for (const x of items) p.insertBefore(toNode(x), this); },
  after(...items) {
    const p = this.parentNode;
    if (!p) return;
    const ref = this.nextSibling;
    for (const x of items) p.insertBefore(toNode(x), ref);
  },
  replaceWith(...items) { if (this.parentNode) { this.before(...items); this.remove(); } },
  replaceChildren(...items) { while (this.firstChild) this.removeChild(this.firstChild); this.append(...items); },
  hasChildNodes() { return this.firstChild !== null; },
  hasAttributes() { return this.nodeType === 1 && this.getAttributeNames().length > 0; },
  closest(selector) {
    for (let n = this; n && n.nodeType === 1; n = n.parentNode) if (n.matches(selector)) return n;
    return null;
  },
  getElementsByTagName(tag) { return this.querySelectorAll(String(tag).toLowerCase()); },
  getElementsByClassName(names) {
    const want = String(names).split(/\s+/).filter(Boolean);
    return this.querySelectorAll('*').filter((el) => want.every((c) => el.classList.contains(c)));
  },
  getElementsByName(name) { return this.querySelectorAll('*').filter((el) => el.getAttribute('name') === String(name)); },
  insertAdjacentHTML(position, html) { insertAt(this, position, V.fragment(String(html))); },
  insertAdjacentElement(position, el) { insertAt(this, position, el); return el; },
  insertAdjacentText(position, text) { insertAt(this, position, doc.createTextNode(String(text))); },
  click() { this.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true })); },
  focus() {},
  blur() {},
  scrollIntoView() {},
  getBoundingClientRect() { return { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 }; },
  getClientRects() { return []; },
  isSameNode(other) { return this === other; },
  isEqualNode(other) { return isNode(other) && this.nodeType === other.nodeType && this.outerHTML === other.outerHTML; },
  compareDocumentPosition() { return 0; },
  attachShadow() { return this; },
  getRootNode() { let n = this; while (n.parentNode) n = n.parentNode; return n; },
  toString() { return `[object ${this.nodeType === 1 ? 'HTMLElement' : this.nodeType === 3 ? 'Text' : 'HTMLDocument'}]`; },
};
for (const [name, fn] of Object.entries(nodeMethods)) {
  Object.defineProperty(NodeProto, name, { value: fn, writable: true, configurable: true });
}

class Event {
  constructor(type, init = {}) {
    this.type = String(type);
    this.bubbles = !!init.bubbles;
    this.cancelable = !!init.cancelable;
    this.composed = !!init.composed;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.isTrusted = false;
    this.timeStamp = g.performance.now();
    this._stop = false;
    this._stopNow = false;
    this._path = [];
  }
  preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = true; this._stopNow = true; }
  composedPath() { return this._path.slice(); }
  get srcElement() { return this.target; }
  get returnValue() { return !this.defaultPrevented; }
  set returnValue(v) { if (v === false) this.preventDefault(); }
  initEvent(type, bubbles, cancelable) { this.type = String(type); this.bubbles = !!bubbles; this.cancelable = !!cancelable; }
}
class CustomEvent extends Event {
  constructor(type, init = {}) { super(type, init); this.detail = init.detail ?? null; }
}
class UIEvent extends Event {
  constructor(type, init = {}) { super(type, init); this.detail = init.detail ?? 0; this.view = g; }
}
class MouseEvent extends UIEvent {
  constructor(type, init = {}) {
    super(type, init);
    for (const k of ['clientX', 'clientY', 'screenX', 'screenY', 'pageX', 'pageY', 'offsetX', 'offsetY', 'button', 'buttons']) {
      this[k] = init[k] ?? 0;
    }
    for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!init[k];
    this.relatedTarget = init.relatedTarget ?? null;
  }
}
class KeyboardEvent extends UIEvent {
  constructor(type, init = {}) {
    super(type, init);
    this.key = init.key ?? '';
    this.code = init.code ?? '';
    this.keyCode = init.keyCode ?? 0;
    this.which = this.keyCode;
    this.repeat = !!init.repeat;
    for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!init[k];
  }
}
class FocusEvent extends UIEvent {}
class InputEvent extends UIEvent {
  constructor(type, init = {}) { super(type, init); this.data = init.data ?? null; this.inputType = init.inputType ?? ''; }
}
class SubmitEvent extends Event {
  constructor(type, init = {}) { super(type, init); this.submitter = init.submitter ?? null; }
}
Object.assign(g, { Event, CustomEvent, UIEvent, MouseEvent, KeyboardEvent, FocusEvent, InputEvent, SubmitEvent,
                   PointerEvent: MouseEvent, TouchEvent: UIEvent });

const listenerMap = new WeakMap();
const listenersOf = (target, create) => {
  let map = listenerMap.get(target);
  if (!map && create) {
    map = new Map();
    listenerMap.set(target, map);
  }
  return map;
};
const optionsOf = (o) => (typeof o === 'boolean' ? { capture: o } : (o || {}));
const eventTargetMethods = {
  addEventListener(type, fn, options) {
    const target = this ?? g;
    if (!fn) return;
    const o = optionsOf(options);
    const map = listenersOf(target, true);
    const key = String(type);
    if (!map.has(key)) map.set(key, []);
    const list = map.get(key);
    const capture = !!o.capture;
    if (list.some((l) => l.fn === fn && l.capture === capture)) return;
    list.push({ fn, capture, once: !!o.once });
    if (o.signal && typeof o.signal.addEventListener === 'function') {
      o.signal.addEventListener('abort', () => target.removeEventListener(key, fn, options));
    }
  },
  removeEventListener(type, fn, options) {
    const target = this ?? g;
    const map = listenersOf(target, false);
    const list = map && map.get(String(type));
    if (!list) return;
    const capture = !!optionsOf(options).capture;
    const i = list.findIndex((l) => l.fn === fn && l.capture === capture);
    if (i >= 0) list.splice(i, 1);
  },
  dispatchEvent(event) { return dispatch(this ?? g, event); },
};
for (const [name, fn] of Object.entries(eventTargetMethods)) {
  Object.defineProperty(NodeProto, name, { value: fn, writable: true, configurable: true });
  g[name] = fn;
}

const windowEvents = new Set(['load', 'unload', 'beforeunload', 'pageshow', 'pagehide', 'resize', 'hashchange', 'popstate', 'message', 'online', 'offline']);
const handlerCache = new WeakMap();
const inlineHandler = (target, type) => {
  const prop = target['on' + type];
  if (typeof prop === 'function') return prop;
  if (isolated) return null;
  let source = null;
  if (isNode(target) && target.nodeType === 1) source = target;
  else if (target === g && windowEvents.has(type)) source = doc.body;
  if (!source) return null;
  const code = source.getAttribute('on' + type);
  if (code === null || code === undefined) return null;
  let cache = handlerCache.get(target);
  if (!cache) {
    cache = new Map();
    handlerCache.set(target, cache);
  }
  const key = type + '\u0000' + code;
  if (!cache.has(key)) {
    let fn = null;
    try { fn = new Function('event', code); } catch (e) { report(e); }
    cache.set(key, fn);
  }
  return cache.get(key);
};

const invoke = (target, event, capturePhase) => {
  event.currentTarget = target;
  const map = listenersOf(target, false);
  const list = map && map.get(event.type);
  if (list) {
    for (const l of list.slice()) {
      if (event._stopNow) break;
      if (capturePhase !== null && l.capture !== capturePhase) continue;
      if (l.once) target.removeEventListener(event.type, l.fn, { capture: l.capture });
      try {
        if (typeof l.fn === 'function') l.fn.call(target, event);
        else if (l.fn && typeof l.fn.handleEvent === 'function') l.fn.handleEvent(event);
      } catch (e) { report(e); }
    }
  }
  if (capturePhase !== true && !event._stopNow) {
    const handler = inlineHandler(target, event.type);
    if (handler) {
      try {
        if (handler.call(target, event) === false) event.preventDefault();
      } catch (e) { report(e); }
    }
  }
};

const dispatch = (target, event) => {
  event.target = target;
  const path = [];
  if (isNode(target)) {
    for (let n = target.parentNode; n; n = n.parentNode) path.push(n);
    const root = path.length ? path[path.length - 1] : target;
    if (root === doc && event.type !== 'load') path.push(g);
  }
  event._path = [target, ...path];
  event.eventPhase = 1;
  for (let i = path.length - 1; i >= 0 && !event._stop; i--) invoke(path[i], event, true);
  event.eventPhase = 2;
  if (!event._stop) invoke(target, event, null);
  if (event.bubbles) {
    event.eventPhase = 3;
    for (let i = 0; i < path.length && !event._stop; i++) invoke(path[i], event, false);
  }
  event.eventPhase = 0;
  event.currentTarget = null;
  return !event.defaultPrevented;
};

g.__vasco_fire = (target, type, bubbles, cancelable) => {
  const Ctor = type === 'click' ? MouseEvent : type === 'input' ? InputEvent : type === 'submit' ? SubmitEvent : Event;
  const event = new Ctor(type, { bubbles, cancelable });
  event.isTrusted = true;
  dispatch(target ?? g, event);
  return event.defaultPrevented;
};

class AbortSignal {
  constructor() { this.aborted = false; this.reason = undefined; this.onabort = null; }
  throwIfAborted() { if (this.aborted) throw this.reason; }
}
Object.assign(AbortSignal.prototype, eventTargetMethods);
class AbortController {
  constructor() { this.signal = new AbortSignal(); }
  abort(reason) {
    const s = this.signal;
    if (s.aborted) return;
    s.aborted = true;
    s.reason = reason ?? new Error('AbortError');
    dispatch(s, new Event('abort'));
  }
}
g.AbortSignal = AbortSignal;
g.AbortController = AbortController;

let nextTimerId = 1;
const timers = new Map();
const addTimer = (fn, ms, args, repeat) => {
  const id = nextTimerId++;
  const delay = Math.max(0, Number(ms) || 0);
  timers.set(id, { fn, args, due: Date.now() + delay, every: repeat ? Math.max(10, delay) : 0 });
  return id;
};
g.setTimeout = (fn, ms, ...args) => addTimer(fn, ms, args, false);
g.setInterval = (fn, ms, ...args) => addTimer(fn, ms, args, true);
g.clearTimeout = (id) => { timers.delete(id); };
g.clearInterval = g.clearTimeout;
g.requestAnimationFrame = (fn) => addTimer(() => fn(g.performance.now()), 16, [], false);
g.cancelAnimationFrame = g.clearTimeout;
g.requestIdleCallback = (fn) => addTimer(() => fn({ didTimeout: false, timeRemaining: () => 10 }), 1, [], false);
g.cancelIdleCallback = g.clearTimeout;
if (typeof g.queueMicrotask !== 'function') g.queueMicrotask = (fn) => { Promise.resolve().then(fn); };

g.__vasco_run_timers = () => {
  const now = Date.now();
  const due = [...timers].filter(([, t]) => t.due <= now).sort((a, b) => a[1].due - b[1].due);
  for (const [id, t] of due) {
    if (!timers.has(id)) continue;
    if (t.every) t.due = now + t.every;
    else timers.delete(id);
    try {
      if (typeof t.fn === 'function') t.fn(...t.args);
      else (0, eval)(String(t.fn));
    } catch (e) { report(e); }
  }
};
g.__vasco_next_timer = () => {
  const now = Date.now();
  let best = -1;
  for (const t of timers.values()) {
    const wait = Math.max(0, t.due - now);
    if (best < 0 || wait < best) best = wait;
  }
  return best;
};

const URL_PARTS = /^([a-z][a-z0-9+.-]*:)(?:\/\/([^/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/i;
const splitUrl = (href) => {
  const m = URL_PARTS.exec(href) || [];
  const host = m[2] || '';
  const colon = host.lastIndexOf(':');
  const hasPort = colon >= 0 && !host.endsWith(']');
  return {
    protocol: m[1] || '', host,
    hostname: hasPort ? host.slice(0, colon) : host,
    port: hasPort ? host.slice(colon + 1) : '',
    pathname: m[3] || '/', search: m[4] || '', hash: m[5] || '',
  };
};

const navigate = (v) => V.navigate(String(v));
const location = {
  get href() { return V.url(); },
  set href(v) { navigate(v); },
  get origin() { const p = splitUrl(V.url()); return p.protocol + '//' + p.host; },
  assign: navigate,
  replace: navigate,
  reload() { navigate(V.url()); },
  toString() { return V.url(); },
};
for (const key of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']) {
  Object.defineProperty(location, key, { get: () => splitUrl(V.url())[key], set: () => {}, enumerable: true });
}
Object.defineProperty(g, 'location', { get: () => location, set: navigate, configurable: true });

class URLSearchParams {
  constructor(init = '') {
    this._pairs = [];
    const decode = (s) => { try { return decodeURIComponent(s.replace(/\+/g, ' ')); } catch (e) { return s; } };
    if (typeof init === 'string') {
      for (const part of init.replace(/^\?/, '').split('&')) {
        if (!part) continue;
        const i = part.indexOf('=');
        this._pairs.push(i < 0 ? [decode(part), ''] : [decode(part.slice(0, i)), decode(part.slice(i + 1))]);
      }
    } else if (init && typeof init === 'object') {
      const entries = init instanceof URLSearchParams ? init._pairs : Array.isArray(init) ? init : Object.entries(init);
      for (const [k, v] of entries) this._pairs.push([String(k), String(v)]);
    }
  }
  get(k) { const e = this._pairs.find(([n]) => n === k); return e ? e[1] : null; }
  getAll(k) { return this._pairs.filter(([n]) => n === k).map(([, v]) => v); }
  has(k) { return this._pairs.some(([n]) => n === k); }
  append(k, v) { this._pairs.push([String(k), String(v)]); }
  set(k, v) { this.delete(k); this.append(k, v); }
  delete(k) { this._pairs = this._pairs.filter(([n]) => n !== k); }
  forEach(fn, thisArg) { for (const [k, v] of this._pairs) fn.call(thisArg, v, k, this); }
  keys() { return this._pairs.map(([k]) => k)[Symbol.iterator](); }
  values() { return this._pairs.map(([, v]) => v)[Symbol.iterator](); }
  entries() { return this._pairs.map((p) => p.slice())[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._pairs.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(v)).join('&'); }
}
class URL {
  constructor(href, base) {
    const resolved = V.resolve(String(href), base === undefined || base === null ? undefined : String(base));
    Object.assign(this, splitUrl(resolved));
    this.href = resolved;
    this.origin = this.protocol + '//' + this.host;
    this.username = '';
    this.password = '';
    this.searchParams = new URLSearchParams(this.search);
  }
  toString() { return this.href; }
  toJSON() { return this.href; }
  static canParse(href, base) { try { new URL(href, base); return true; } catch (e) { return false; } }
}
if (typeof g.URLSearchParams !== 'function') g.URLSearchParams = URLSearchParams;
if (typeof g.URL !== 'function') g.URL = URL;

class Storage {
  constructor() { Object.defineProperty(this, '_items', { value: new Map() }); }
  getItem(k) { const v = this._items.get(String(k)); return v === undefined ? null : v; }
  setItem(k, v) { this._items.set(String(k), String(v)); }
  removeItem(k) { this._items.delete(String(k)); }
  clear() { this._items.clear(); }
  key(i) { return [...this._items.keys()][i] ?? null; }
  get length() { return this._items.size; }
}
g.Storage = Storage;
g.localStorage = new Storage();
g.sessionStorage = new Storage();

g.navigator = {
  userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) Vasco/0.1',
  appName: 'Netscape', appVersion: '5.0', platform: 'Win32', vendor: '', product: 'Gecko',
  language: 'en-US', languages: ['en-US', 'en'], onLine: true, cookieEnabled: true,
  hardwareConcurrency: 4, maxTouchPoints: 0, doNotTrack: null,
  sendBeacon: () => true,
  clipboard: { writeText: () => Promise.resolve(), readText: () => Promise.resolve('') },
};
g.history = {
  length: 1, state: null, scrollRestoration: 'auto',
  pushState(state) { this.state = state; },
  replaceState(state) { this.state = state; },
  back() {}, forward() {}, go() {},
};
const viewportSize = (i) => V.viewport()[i];
for (const [name, i] of [['innerWidth', 0], ['innerHeight', 1], ['outerWidth', 0], ['outerHeight', 1]]) {
  Object.defineProperty(g, name, { get: () => viewportSize(i), configurable: true });
}
g.screen = {
  get width() { return viewportSize(0); }, get height() { return viewportSize(1); },
  get availWidth() { return viewportSize(0); }, get availHeight() { return viewportSize(1); },
  colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0 },
};
Object.assign(g, {
  devicePixelRatio: 1, scrollX: 0, scrollY: 0, pageXOffset: 0, pageYOffset: 0,
  isSecureContext: true, closed: false, name: '', opener: null, frameElement: null,
  scrollTo() {}, scrollBy() {}, scroll() {}, focus() {}, blur() {}, close() {}, stop() {}, print() {},
  open() { return null; },
  postMessage() {},
  alert(message) { V.log('alert', String(message)); },
  confirm(message) { V.log('confirm', String(message)); return false; },
  prompt(message) { V.log('prompt', String(message)); return null; },
  matchMedia(query) {
    return {
      matches: V.media(String(query)), media: String(query), onchange: null,
      addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {},
    };
  },
  getComputedStyle(el) { return el.style; },
  getSelection() { return { rangeCount: 0, toString: () => '', removeAllRanges() {}, addRange() {} }; },
});

if (typeof g.btoa !== 'function') {
  const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  g.btoa = (input) => {
    const s = String(input);
    let out = '';
    for (let i = 0; i < s.length; i += 3) {
      const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
      if (a > 255 || b > 255 || c > 255) throw new Error('InvalidCharacterError');
      const n = (a << 16) | ((b || 0) << 8) | (c || 0);
      out += chars[(n >> 18) & 63] + chars[(n >> 12) & 63] +
             (i + 1 < s.length ? chars[(n >> 6) & 63] : '=') + (i + 2 < s.length ? chars[n & 63] : '=');
    }
    return out;
  };
  g.atob = (input) => {
    let out = '', bits = 0, value = 0;
    for (const ch of String(input).replace(/[\s=]/g, '')) {
      const v = chars.indexOf(ch);
      if (v < 0) throw new Error('InvalidCharacterError');
      value = ((value << 6) | v) & 0xffffff;
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        out += String.fromCharCode((value >> bits) & 255);
      }
    }
    return out;
  };
}

class MutationObserver {
  constructor(callback) { this.callback = callback; }
  observe() {}
  disconnect() {}
  takeRecords() { return []; }
}
class ResizeObserver {
  constructor(callback) { this.callback = callback; }
  observe() {}
  unobserve() {}
  disconnect() {}
}
class IntersectionObserver {
  constructor(callback, options = {}) {
    this.callback = callback;
    this.root = options.root ?? null;
    this.rootMargin = options.rootMargin ?? '0px';
    this.thresholds = [0];
  }
  observe(target) {
    g.setTimeout(() => {
      this.callback([{ target, isIntersecting: true, intersectionRatio: 1, time: g.performance.now(),
                       boundingClientRect: target.getBoundingClientRect() }], this);
    }, 0);
  }
  unobserve() {}
  disconnect() {}
  takeRecords() { return []; }
}
Object.assign(g, { MutationObserver, ResizeObserver, IntersectionObserver });
g.customElements = { define() {}, get() { return undefined; }, whenDefined: () => new Promise(() => {}) };

class Headers {
  constructor(init) {
    this._map = new Map();
    if (init instanceof Headers) init = [...init._map];
    if (Array.isArray(init)) for (const [k, v] of init) this.set(k, v);
    else if (init && typeof init === 'object') for (const k of Object.keys(init)) this.set(k, init[k]);
  }
  get(k) { const v = this._map.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  has(k) { return this._map.has(String(k).toLowerCase()); }
  set(k, v) { this._map.set(String(k).toLowerCase(), String(v)); }
  append(k, v) { const old = this.get(k); this.set(k, old === null ? v : old + ', ' + v); }
  delete(k) { this._map.delete(String(k).toLowerCase()); }
  forEach(fn, thisArg) { for (const [k, v] of this._map) fn.call(thisArg, v, k, this); }
  entries() { return this._map.entries(); }
  [Symbol.iterator]() { return this._map.entries(); }
}
class Response {
  constructor(body = '', init = {}) {
    this._body = body === null || body === undefined ? '' : String(body);
    this.status = init.status ?? 200;
    this.statusText = init.statusText ?? '';
    this.ok = this.status >= 200 && this.status < 300;
    this.headers = new Headers(init.headers);
    this.url = init.url ?? '';
    this.redirected = false;
    this.type = 'basic';
    this.bodyUsed = false;
  }
  text() { this.bodyUsed = true; return Promise.resolve(this._body); }
  json() { return this.text().then((t) => JSON.parse(t)); }
  clone() { return new Response(this._body, this); }
}
const requestType = (headers, body) => {
  const h = new Headers(headers);
  if (h.has('content-type')) return h.get('content-type');
  if (body instanceof URLSearchParams) return 'application/x-www-form-urlencoded;charset=UTF-8';
  return 'text/plain;charset=UTF-8';
};
g.fetch = (input, init = {}) => new Promise((resolve, reject) => {
  const url = typeof input === 'string' ? input : (input && input.url) || String(input);
  const method = String(init.method || 'GET').toUpperCase();
  const body = init.body === null || init.body === undefined ? '' : String(init.body);
  g.setTimeout(() => {
    try {
      const r = V.http(method, url, body, requestType(init.headers, init.body));
      resolve(new Response(r.body, { status: r.status, headers: r.headers, url: r.url }));
    } catch (e) {
      reject(new TypeError('Failed to fetch: ' + (e && e.message ? e.message : e)));
    }
  }, 0);
});
Object.assign(g, { Headers, Response });

class XMLHttpRequest {
  constructor() {
    this.readyState = 0;
    this.status = 0;
    this.statusText = '';
    this.responseText = '';
    this.response = '';
    this.responseType = '';
    this.responseURL = '';
    this.withCredentials = false;
    this.timeout = 0;
    this._headers = {};
    this._responseHeaders = {};
    this._listeners = {};
    this.upload = { addEventListener() {}, removeEventListener() {} };
  }
  open(method, url, isAsync = true) {
    this._method = String(method).toUpperCase();
    this._url = String(url);
    this._async = isAsync !== false;
    this.readyState = 1;
  }
  setRequestHeader(k, v) { this._headers[String(k).toLowerCase()] = String(v); }
  getResponseHeader(k) { const v = this._responseHeaders[String(k).toLowerCase()]; return v === undefined ? null : v; }
  getAllResponseHeaders() { return Object.entries(this._responseHeaders).map(([k, v]) => `${k}: ${v}\r\n`).join(''); }
  addEventListener(type, fn) { (this._listeners[type] ||= []).push(fn); }
  removeEventListener(type, fn) { const l = this._listeners[type]; if (l) this._listeners[type] = l.filter((f) => f !== fn); }
  abort() {}
  overrideMimeType() {}
  _emit(type) {
    const event = { type, target: this, currentTarget: this, loaded: 0, total: 0 };
    try {
      if (typeof this['on' + type] === 'function') this['on' + type](event);
      for (const fn of this._listeners[type] || []) fn.call(this, event);
    } catch (e) { report(e); }
  }
  send(body = null) {
    const run = () => {
      try {
        const r = V.http(this._method, this._url, body === null ? '' : String(body),
                         this._headers['content-type'] || requestType(undefined, body));
        this.status = r.status;
        this.responseURL = r.url;
        this.responseText = r.body;
        this._responseHeaders = {};
        for (const k of Object.keys(r.headers)) this._responseHeaders[k.toLowerCase()] = r.headers[k];
        if (this.responseType === 'json') {
          try { this.response = JSON.parse(r.body); } catch (e) { this.response = null; }
        } else {
          this.response = r.body;
        }
        this.readyState = 4;
        this._emit('readystatechange');
        this._emit('load');
      } catch (e) {
        this.readyState = 4;
        this._emit('readystatechange');
        this._emit('error');
      }
      this._emit('loadend');
    };
    if (this._async) g.setTimeout(run, 0);
    else run();
  }
}
Object.assign(XMLHttpRequest, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 });
g.XMLHttpRequest = XMLHttpRequest;

let readyState = 'loading';
const cookies = new Map();
const elementsOf = (selector) => () => doc.querySelectorAll(selector);
Object.defineProperties(doc, {
  documentElement: { get: () => doc.querySelector('html'), configurable: true },
  head: { get: () => doc.querySelector('head'), configurable: true },
  body: { get: () => doc.querySelector('body'), configurable: true },
  title: {
    get: () => { const t = doc.querySelector('title'); return t ? t.textContent.replace(/\s+/g, ' ').trim() : ''; },
    set: (v) => {
      let t = doc.querySelector('title');
      if (!t) {
        t = doc.createElement('title');
        (doc.head || doc.documentElement || doc).appendChild(t);
      }
      t.textContent = String(v);
    },
    configurable: true,
  },
  cookie: {
    get: () => [...cookies].map(([k, v]) => `${k}=${v}`).join('; '),
    set: (v) => {
      const first = String(v).split(';')[0];
      const i = first.indexOf('=');
      if (i > 0) cookies.set(first.slice(0, i).trim(), first.slice(i + 1).trim());
    },
    configurable: true,
  },
  readyState: { get: () => readyState, configurable: true },
  location: { get: () => location, set: navigate, configurable: true },
  URL: { get: () => V.url(), configurable: true },
  documentURI: { get: () => V.url(), configurable: true },
  domain: { get: () => splitUrl(V.url()).hostname, configurable: true },
  defaultView: { value: g, configurable: true },
  referrer: { value: '', configurable: true },
  visibilityState: { value: 'visible', configurable: true },
  hidden: { value: false, configurable: true },
  characterSet: { value: 'UTF-8', configurable: true },
  charset: { value: 'UTF-8', configurable: true },
  compatMode: { value: 'CSS1Compat', configurable: true },
  contentType: { value: 'text/html', configurable: true },
  activeElement: { get: () => doc.body, configurable: true },
  scrollingElement: { get: () => doc.documentElement, configurable: true },
  forms: { get: elementsOf('form'), configurable: true },
  images: { get: elementsOf('img'), configurable: true },
  links: { get: elementsOf('a[href], area[href]'), configurable: true },
  scripts: { get: elementsOf('script'), configurable: true },
});

let writeScript = null;
let writeAnchor = null;
const write = (...chunks) => {
  if (readyState !== 'loading') {
    V.log('warn', 'document.write() after the page loaded is ignored');
    return;
  }
  const script = doc.currentScript;
  const parent = script && script.parentNode;
  if (!parent) return;
  if (writeScript !== script) {
    writeScript = script;
    writeAnchor = script;
  }
  for (const node of V.fragment(chunks.join('')).childNodes) {
    parent.insertBefore(node, writeAnchor.nextSibling);
    writeAnchor = node;
  }
};
Object.assign(doc, {
  write,
  writeln: (...chunks) => write(...chunks, '\n'),
  open() { return doc; },
  close() {},
  hasFocus: () => true,
  createElementNS: (ns, tag) => doc.createElement(String(tag).replace(/^.*:/, '')),
  createEvent: () => new Event(''),
  createRange: () => ({
    selectNodeContents() {}, setStart() {}, setEnd() {}, collapse() {},
    createContextualFragment: (html) => V.fragment(String(html)),
    getBoundingClientRect: () => ({ x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 }),
  }),
  execCommand: () => false,
  queryCommandSupported: () => false,
  implementation: { hasFeature: () => true },
});

g.__vasco_ready = (state) => {
  readyState = state;
  const fire = (target, type, bubbles) => {
    const event = new Event(type, { bubbles });
    event.isTrusted = true;
    dispatch(target, event);
  };
  fire(doc, 'readystatechange', false);
  if (state === 'interactive') fire(doc, 'DOMContentLoaded', true);
  if (state === 'complete') {
    fire(g, 'load', false);
    fire(g, 'pageshow', false);
  }
};
})();
)JS";