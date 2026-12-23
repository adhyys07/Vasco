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

if (typeof g.DOMException !== 'function') {
  class DOMException extends Error {
    constructor(message = '', name = 'Error') { super(String(message)); this.name = String(name); }
    get code() { return 0; }
  }
  g.DOMException = DOMException;
}

if (typeof g.TextEncoder !== 'function') {
  g.TextEncoder = class TextEncoder {
    get encoding() { return 'utf-8'; }
    encode(input = '') {
      const s = String(input);
      if (!/[\ud800-\udfff]/.test(s)) return new Uint8Array(V.bytes('encode', s));
      const out = [];
      for (let i = 0; i < s.length; i++) {
        let c = s.charCodeAt(i);
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < s.length) {
          const d = s.charCodeAt(i + 1);
          if (d >= 0xdc00 && d < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); i++; }
          else c = 0xfffd;
        } else if (c >= 0xd800 && c < 0xe000) {
          c = 0xfffd;
        }
        if (c < 0x80) out.push(c);
        else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
        else if (c < 0x10000) out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
        else out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
      }
      return new Uint8Array(out);
    }
    encodeInto(input, dest) {
      const bytes = this.encode(input);
      const n = Math.min(bytes.length, dest.length);
      dest.set(bytes.subarray(0, n));
      return { read: String(input).length, written: n };
    }
  };
}

if (typeof g.TextDecoder !== 'function') {
  g.TextDecoder = class TextDecoder {
    constructor(label = 'utf-8', options = {}) {
      const name = String(label).trim().toLowerCase();
      if (name !== 'utf-8' && name !== 'utf8' && name !== 'unicode-1-1-utf-8') {
        throw new RangeError('The encoding "' + label + '" is not supported.');
      }
      this.fatal = !!options.fatal;
      this.ignoreBOM = !!options.ignoreBOM;
    }
    get encoding() { return 'utf-8'; }
    decode(input) {
      if (input == null) return '';
      const b = input instanceof Uint8Array ? input
        : ArrayBuffer.isView(input) ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength)
        : new Uint8Array(input);
      let i = 0;
      if (!this.ignoreBOM && b[0] === 0xef && b[1] === 0xbb && b[2] === 0xbf) i = 3;
      if (!this.fatal) return V.bytes('decode', i ? b.subarray(i) : b);
      let out = '';
      const bad = () => {
        if (this.fatal) throw new TypeError('The encoded data was not valid utf-8.');
        return 0xfffd;
      };
      while (i < b.length) {
        const c = b[i++];
        let cp;
        if (c < 0x80) cp = c;
        else if (c >= 0xc2 && c < 0xe0 && (b[i] & 0xc0) === 0x80) cp = ((c & 31) << 6) | (b[i++] & 63);
        else if (c >= 0xe0 && c < 0xf0 && (b[i] & 0xc0) === 0x80 && (b[i + 1] & 0xc0) === 0x80) {
          cp = ((c & 15) << 12) | ((b[i] & 63) << 6) | (b[i + 1] & 63);
          i += 2;
          if (cp < 0x800 || (cp >= 0xd800 && cp < 0xe000)) cp = bad();
        } else if (c >= 0xf0 && c < 0xf5 && (b[i] & 0xc0) === 0x80 && (b[i + 1] & 0xc0) === 0x80 && (b[i + 2] & 0xc0) === 0x80) {
          cp = ((c & 7) << 18) | ((b[i] & 63) << 12) | ((b[i + 1] & 63) << 6) | (b[i + 2] & 63);
          i += 3;
          if (cp < 0x10000 || cp > 0x10ffff) cp = bad();
        } else {
          cp = bad();
        }
        out += String.fromCodePoint(cp);
      }
      return out;
    }
  };
}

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
  toggleAttribute(name, force) {
    const on = force === undefined ? !this.hasAttribute(name) : !!force;
    if (on) { if (!this.hasAttribute(name)) this.setAttribute(name, ''); }
    else this.removeAttribute(name);
    return on;
  },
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

class AnimationEvent extends Event {
  constructor(type, init = {}) {
    super(type, init);
    this.animationName = String(init.animationName ?? '');
    this.elapsedTime = Number(init.elapsedTime ?? 0);
    this.pseudoElement = String(init.pseudoElement ?? '');
  }
}
class TransitionEvent extends Event {
  constructor(type, init = {}) {
    super(type, init);
    this.propertyName = String(init.propertyName ?? '');
    this.elapsedTime = Number(init.elapsedTime ?? 0);
    this.pseudoElement = String(init.pseudoElement ?? '');
  }
}
g.__vasco_fire_motion = (target, type, name, elapsed) => {
  const event = type.startsWith('animation')
    ? new AnimationEvent(type, { bubbles: true, animationName: name, elapsedTime: elapsed })
    : new TransitionEvent(type, { bubbles: true, cancelable: type === 'transitionend', propertyName: name, elapsedTime: elapsed });
  event.isTrusted = true;
  dispatch(target, event);
};

// Audio and video: the browser plays <video> and <audio>; these are their DOM properties and methods.
const isMedia = (el) => isNode(el) && el.nodeType === 1 && /^(VIDEO|AUDIO)$/.test(String(el.tagName));
const mediaState = (el) => V.media_state(el);
class MediaError {
  constructor(code, message) { this.code = code; this.message = message; }
}
Object.assign(MediaError, { MEDIA_ERR_ABORTED: 1, MEDIA_ERR_NETWORK: 2, MEDIA_ERR_DECODE: 3, MEDIA_ERR_SRC_NOT_SUPPORTED: 4 });
const playable = /^(video\/(mp4|webm|ogg|quicktime|x-matroska|mpeg)|audio\/(mp4|mpeg|mp3|ogg|webm|wav|wave|x-wav|flac|x-flac|aac|x-m4a|opus)|application\/ogg|application\/(vnd\.apple\.mpegurl|x-mpegurl)|audio\/(x-)?mpegurl|video\/mp2t)$/;
const mediaGetter = (name, fallback, pick) => define(name, function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return s && s.exists ? pick(s) : fallback;
});
mediaGetter('paused', true, (s) => s.paused);
mediaGetter('ended', false, (s) => s.ended);
mediaGetter('seeking', false, (s) => s.seeking);
mediaGetter('readyState', 0, (s) => s.readyState);
mediaGetter('networkState', 0, (s) => s.networkState);
mediaGetter('videoWidth', 0, (s) => s.videoWidth);
mediaGetter('videoHeight', 0, (s) => s.videoHeight);
define('duration', function () {
  if (!isMedia(this)) return undefined;
  const ms = mediaSources.get(this);
  if (ms) return ms.duration;
  const s = mediaState(this);
  return s && s.exists && s.duration >= 0 ? s.duration : NaN;
});
mediaGetter('currentSrc', '', (s) => s.src);
mediaGetter('error', null, (s) => (s.error ? new MediaError(s.error, s.errorMessage) : null));
define('currentTime', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return s && s.exists ? s.currentTime : 0;
}, function (v) { if (isMedia(this)) V.media_control(this, 'seek', Number(v) || 0); });
define('volume', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return s ? s.volume : 1;
}, function (v) {
  if (!isMedia(this)) return;
  const n = Number(v);
  if (!(n >= 0 && n <= 1)) throw new DOMException('The volume provided is outside the range [0, 1].', 'IndexSizeError');
  V.media_control(this, 'volume', n);
});
define('muted', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return s ? s.muted : this.hasAttribute('muted');
}, function (v) { if (isMedia(this)) V.media_control(this, 'muted', v ? 1 : 0); });
define('playbackRate', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return s ? s.rate : 1;
}, function (v) { if (isMedia(this)) V.media_control(this, 'rate', Number(v) || 1); });
define('defaultPlaybackRate', function () { return isMedia(this) ? 1 : undefined; });
define('defaultMuted', function () { return this.nodeType === 1 && this.hasAttribute('muted'); },
  function (v) { if (v) this.setAttribute('muted', ''); else this.removeAttribute('muted'); });
for (const [prop, attr] of [['autoplay', 'autoplay'], ['loop', 'loop'], ['controls', 'controls'], ['playsInline', 'playsinline']]) {
  define(prop, function () { return this.nodeType === 1 && this.hasAttribute(attr); }, function (v) {
    if (v) this.setAttribute(attr, ''); else this.removeAttribute(attr);
    if (attr === 'loop' && isMedia(this)) V.media_control(this, 'loop', v ? 1 : 0);
  });
}
define('preload', function () { return this.nodeType === 1 ? (this.getAttribute('preload') ?? 'auto') : undefined; },
  function (v) { this.setAttribute('preload', String(v)); });
define('poster', function () { return this.nodeType === 1 ? (this.getAttribute('poster') ?? '') : undefined; },
  function (v) { this.setAttribute('poster', String(v)); });
define('buffered', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  return toRanges(s && s.exists ? s.buffered : []);
});
define('seekable', function () {
  if (!isMedia(this)) return undefined;
  const s = mediaState(this);
  if (!s || !s.exists) return toRanges([]);
  const d = this.duration;
  if (d > 0 && Number.isFinite(d)) return toRanges([0, d]);
  const b = s.buffered;
  return toRanges(b.length ? [b[0], b[b.length - 1]] : []);
});
define('played', function () { return isMedia(this) ? toRanges([]) : undefined; });
define('textTracks', function () {
  return isMedia(this) ? Object.assign([], { addEventListener() {}, removeEventListener() {}, getTrackById: () => null }) : undefined;
});
const mediaMethods = {
  play() {
    if (!isMedia(this)) return Promise.resolve();
    return V.media_control(this, 'play', 0)
      ? Promise.resolve()
      : Promise.reject(new DOMException('The element has no supported sources.', 'NotSupportedError'));
  },
  pause() { if (isMedia(this)) V.media_control(this, 'pause', 0); },
  load() {
    if (!isMedia(this)) return;
    const ms = mediaSources.get(this);
    if (ms) detachSource(this);
    V.media_control(this, 'load', 0);
    const src = this.getAttribute('src');
    if (ms && src) attachSource(this, src);
  },
  fastSeek(t) { this.currentTime = t; },
  canPlayType(type) {
    const full = String(type);
    const base = full.split(';')[0].trim().toLowerCase();
    if (!playable.test(base)) return '';
    if (/codecs/i.test(full) && /^(video|audio)\/(mp4|webm)$|^audio\/(mpeg|aac)$/.test(base)) {
      return V.mse('supported', full) ? 'probably' : '';
    }
    return 'maybe';
  },
  getVideoPlaybackQuality() {
    return { creationTime: g.performance.now(), totalVideoFrames: 0, droppedVideoFrames: 0, corruptedVideoFrames: 0 };
  },
  requestPictureInPicture() {
    if (String(this.tagName) !== 'VIDEO') {
      return Promise.reject(new DOMException('Only a video can be shown in picture-in-picture.', 'NotSupportedError'));
    }
    if (this.hasAttribute('disablepictureinpicture')) {
      return Promise.reject(new DOMException('This video does not allow picture-in-picture.', 'InvalidStateError'));
    }
    if (!V.media_control(this, 'pip', 1)) {
      return Promise.reject(new DOMException('The video has no picture to show yet.', 'InvalidStateError'));
    }
    const video = this;
    const pipWindow = new g.PictureInPictureWindow();
    Object.defineProperty(pipWindow, 'width', { get: () => video.videoWidth });
    Object.defineProperty(pipWindow, 'height', { get: () => video.videoHeight });
    pipWindow.onresize = null;
    return Promise.resolve(pipWindow);
  },
  addTextTrack() { return { mode: 'disabled', cues: [], addCue() {}, removeCue() {} }; },
};
for (const [name, fn] of Object.entries(mediaMethods)) {
  Object.defineProperty(NodeProto, name, { value: fn, writable: true, configurable: true });
}
Object.assign(Node, { HAVE_NOTHING: 0, HAVE_METADATA: 1, HAVE_CURRENT_DATA: 2, HAVE_FUTURE_DATA: 3, HAVE_ENOUGH_DATA: 4,
                      NETWORK_EMPTY: 0, NETWORK_IDLE: 1, NETWORK_LOADING: 2, NETWORK_NO_SOURCE: 3 });
for (const name of ['HTMLMediaElement', 'HTMLVideoElement', 'HTMLAudioElement', 'HTMLSourceElement', 'HTMLTrackElement']) {
  g[name] = Node;
}
g.MediaError = MediaError;
g.Audio = function Audio(src) {
  const el = doc.createElement('audio');
  el.setAttribute('preload', 'auto');
  if (src !== undefined) el.setAttribute('src', String(src));
  return el;
};

// Web Animations: element.animate() runs in the browser's animation engine, like CSS animations.
const liveAnimations = new Map();
const camel = (p) => p.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
const frameCss = (frame) => {
  const parts = [];
  for (const [k, v] of Object.entries(frame)) {
    if (k === 'offset' || k === 'easing' || k === 'composite' || v === null || v === undefined) continue;
    parts.push(`${k === 'cssFloat' ? 'float' : k === 'cssOffset' ? 'offset' : kebab(k)}: ${v}`);
  }
  return parts.join('; ');
};
const normalizeKeyframes = (keyframes) => {
  if (!keyframes) return [];
  let list;
  if (Array.isArray(keyframes) || typeof keyframes[Symbol.iterator] === 'function') {
    list = [...keyframes].map((f) => ({ ...f }));
  } else {
    const entries = Object.entries(keyframes);
    const count = Math.max(1, ...entries.map(([, v]) => (Array.isArray(v) ? v.length : 1)));
    list = Array.from({ length: count }, () => ({}));
    for (const [k, v] of entries) {
      const values = Array.isArray(v) ? v : [v];
      if (k === 'offset' || k === 'easing') {
        values.forEach((x, i) => { if (i < count) list[i][k] = x; });
      } else if (values.length === 1) {
        list[count - 1][k] = values[0];
      } else {
        values.forEach((x, i) => { list[Math.round(i * (count - 1) / (values.length - 1))][k] = x; });
      }
    }
  }
  const n = list.length;
  const offsets = list.map((f) => (f.offset === null || f.offset === undefined ? null : Number(f.offset)));
  if (n === 1 && offsets[0] === null) offsets[0] = 1;
  if (n > 1 && offsets[0] === null) offsets[0] = 0;
  if (n > 1 && offsets[n - 1] === null) offsets[n - 1] = 1;
  for (let i = 0; i < n; i++) {
    if (offsets[i] !== null) continue;
    let j = i;
    while (offsets[j] === null) j++;
    const from = offsets[i - 1], to = offsets[j];
    for (let k = i; k < j; k++) offsets[k] = from + (to - from) * (k - i + 1) / (j - i + 1);
  }
  return list.map((f, i) => [offsets[i], frameCss(f), f.easing ? String(f.easing) : '']);
};
const animationTiming = (options) => {
  const o = typeof options === 'number' ? { duration: options } : (options || {});
  const num = (v, d) => { const n = Number(v); return Number.isFinite(n) ? n : d; };
  return {
    duration: Math.max(0, num(o.duration, 0)),
    delay: num(o.delay, 0),
    iterations: o.iterations === Infinity ? -1 : Math.max(0, num(o.iterations, 1)),
    direction: String(o.direction || 'normal'),
    fill: String(o.fill || 'auto'),
    easing: String(o.easing || 'linear'),
  };
};
class KeyframeEffect {
  constructor(target, keyframes, options) {
    this.target = target ?? null;
    this.pseudoElement = null;
    this.composite = 'replace';
    this._frames = normalizeKeyframes(keyframes);
    this._timing = animationTiming(options);
  }
  getKeyframes() {
    return this._frames.map(([offset, css, easing]) => {
      const frame = { offset, easing: easing || 'linear', composite: 'auto' };
      for (const part of css.split(';')) {
        const i = part.indexOf(':');
        if (i > 0) frame[camel(part.slice(0, i).trim())] = part.slice(i + 1).trim();
      }
      return frame;
    });
  }
  setKeyframes(keyframes) { this._frames = normalizeKeyframes(keyframes); }
  getTiming() {
    const t = this._timing;
    return { duration: t.duration, delay: t.delay, endDelay: 0, iterations: t.iterations < 0 ? Infinity : t.iterations,
             direction: t.direction, fill: t.fill, easing: t.easing };
  }
  getComputedTiming() {
    const t = this.getTiming();
    return { ...t, activeDuration: t.duration * t.iterations, endTime: t.delay + t.duration * t.iterations,
             localTime: null, progress: null, currentIteration: null };
  }
  updateTiming(changes = {}) { this._timing = animationTiming({ ...this.getTiming(), ...changes }); }
}
class Animation {
  constructor(effect = null) {
    this.effect = effect;
    this.id = '';
    this.onfinish = null;
    this.oncancel = null;
    this.onremove = null;
    this.replaceState = 'active';
    this.pending = false;
    this.startTime = null;
    this.timeline = null;
    this._native = 0;
    this._state = 'idle';
    this._rate = 1;
    this._settled = false;
    this._fresh();
  }
  _fresh() {
    this.finished = new Promise((resolve, reject) => { this._resolve = resolve; this._reject = reject; });
    this.finished.catch(() => {});
    this.ready = Promise.resolve(this);
  }
  _start() {
    const e = this.effect;
    if (!e || !e.target) return;
    this._native = V.animate(e.target, JSON.stringify(e._frames), JSON.stringify(e._timing));
    if (!this._native) return;
    liveAnimations.set(this._native, this);
    this.startTime = g.performance.now();
    if (this._rate !== 1) V.anim_control(this._native, 'rate', this._rate);
  }
  _query() { return this._native ? V.anim_state(this._native) : null; }
  _endTime() {
    const t = this.effect ? this.effect._timing : null;
    return t ? t.delay + t.duration * Math.max(0, t.iterations) : 0;
  }
  get playState() { const s = this._query(); return s ? s[1] : this._state; }
  get currentTime() {
    const s = this._query();
    if (s) return s[0];
    return this._state === 'finished' ? this._endTime() : null;
  }
  set currentTime(v) { if (this._native) V.anim_control(this._native, 'seek', Number(v) || 0); }
  get playbackRate() { return this._rate; }
  set playbackRate(v) {
    this._rate = Number(v) || 0;
    if (this._native) V.anim_control(this._native, 'rate', this._rate);
  }
  updatePlaybackRate(v) { this.playbackRate = v; }
  play() {
    if (this._settled) {
      this._fresh();
      this._settled = false;
    }
    this._state = 'running';
    if (this._native) V.anim_control(this._native, 'play', 0);
    else this._start();
  }
  pause() {
    if (this._native) V.anim_control(this._native, 'pause', 0);
    else this._state = 'paused';
  }
  reverse() {
    if (this._native) {
      V.anim_control(this._native, 'reverse', 0);
      return;
    }
    const t = this.effect && this.effect._timing;
    if (t) {
      const flip = { normal: 'reverse', reverse: 'normal', alternate: 'alternate-reverse', 'alternate-reverse': 'alternate' };
      t.direction = flip[t.direction] || 'reverse';
    }
    this.play();
  }
  finish() {
    if (this.effect && this.effect._timing.iterations < 0) {
      throw new g.DOMException('Cannot finish an animation that repeats forever.', 'InvalidStateError');
    }
    if (this._native) V.anim_control(this._native, 'finish', 0);
  }
  cancel() {
    const live = this._native !== 0 || this._state !== 'idle';
    if (this._native) {
      V.anim_control(this._native, 'cancel', 0);
      liveAnimations.delete(this._native);
      this._native = 0;
    }
    this._state = 'idle';
    if (!live) return;
    this._reject(new g.DOMException('The animation was cancelled.', 'AbortError'));
    this._settled = false;
    this._fresh();
    const event = new Event('cancel');
    event.currentTime = null;
    event.timelineTime = g.performance.now();
    dispatch(this, event);
  }
  commitStyles() {
    const e = this.effect;
    if (!e || !e.target || !e._frames.length) return;
    const reversed = /reverse/.test(e._timing.direction);
    const css = e._frames[reversed ? 0 : e._frames.length - 1][1];
    for (const part of css.split(';')) {
      const i = part.indexOf(':');
      if (i > 0) e.target.style.setProperty(part.slice(0, i).trim(), part.slice(i + 1).trim());
    }
  }
  persist() { this.replaceState = 'persisted'; }
}
Object.assign(Animation.prototype, eventTargetMethods);
g.__vasco_animation_event = (id, type) => {
  const a = liveAnimations.get(id);
  if (!a || type !== 'finish') return;
  const fill = a.effect ? a.effect._timing.fill : 'auto';
  if (fill !== 'forwards' && fill !== 'both') {
    liveAnimations.delete(id);
    a._native = 0;
  }
  a._state = 'finished';
  a._settled = true;
  a._resolve(a);
  const event = new Event('finish');
  event.currentTime = a.currentTime;
  event.timelineTime = g.performance.now();
  dispatch(a, event);
};
Object.defineProperty(NodeProto, 'animate', {
  value(keyframes, options) {
    const animation = new Animation(new KeyframeEffect(this, keyframes, options));
    if (options && typeof options === 'object' && options.id) animation.id = String(options.id);
    animation.play();
    return animation;
  },
  writable: true, configurable: true,
});
Object.defineProperty(NodeProto, 'getAnimations', {
  value(options) {
    const all = [...liveAnimations.values()];
    if (this === doc) return all;
    const subtree = !!(options && options.subtree);
    return all.filter((a) => a.effect && (a.effect.target === this || (subtree && this.contains(a.effect.target))));
  },
  writable: true, configurable: true,
});
Object.defineProperty(doc, 'timeline', {
  value: { get currentTime() { return g.performance.now(); } },
  configurable: true,
});
Object.assign(g, { AnimationEvent, TransitionEvent, Animation, KeyframeEffect });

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
    s.reason = reason ?? new g.DOMException('signal is aborted without reason', 'AbortError');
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
// Animation frames: every callback queued before the next 16 ms tick runs in that one frame,
// with the same timestamp, and the browser paints after it.
let frameCallbacks = new Map();
let nextFrameHandle = 1;
let frameTimer = 0;
const runFrame = () => {
  frameTimer = 0;
  const callbacks = frameCallbacks;
  frameCallbacks = new Map();
  const now = g.performance.now();
  for (const fn of callbacks.values()) {
    try { fn(now); } catch (e) { report(e); }
  }
};
g.requestAnimationFrame = (fn) => {
  const handle = nextFrameHandle++;
  frameCallbacks.set(handle, fn);
  if (!frameTimer) frameTimer = addTimer(runFrame, 16 - ((Date.now() - startTime) % 16), [], false);
  return handle;
};
g.cancelAnimationFrame = (handle) => { frameCallbacks.delete(handle); };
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

function Storage() { throw new TypeError('Illegal constructor'); }
const storageQuota = 5 * 1024 * 1024;
// localStorage is saved per origin by the browser (once per task, not on every setItem);
// sessionStorage lives as long as the page.
const makeStorage = (persist) => {
  const items = new Map();
  let size = 0;
  if (persist) {
    try {
      const saved = V.storage_load();
      if (saved) {
        for (const [k, v] of Object.entries(JSON.parse(saved))) {
          items.set(k, String(v));
          size += k.length + String(v).length;
        }
      }
    } catch (e) {}
  }
  let queued = false;
  const save = () => {
    queued = false;
    try { V.storage_save(JSON.stringify(Object.fromEntries(items))); } catch (e) { report(e); }
  };
  const changed = () => {
    if (!persist || queued) return;
    queued = true;
    Promise.resolve().then(save);
  };
  const api = {
    getItem(k) { const v = items.get(String(k)); return v === undefined ? null : v; },
    setItem(k, v) {
      k = String(k);
      v = String(v);
      const old = items.get(k);
      const next = size - (old === undefined ? 0 : k.length + old.length) + k.length + v.length;
      if (next > storageQuota) throw new g.DOMException('The quota has been exceeded.', 'QuotaExceededError');
      items.set(k, v);
      size = next;
      changed();
    },
    removeItem(k) {
      k = String(k);
      const old = items.get(k);
      if (old === undefined) return;
      items.delete(k);
      size -= k.length + old.length;
      changed();
    },
    clear() {
      if (!items.size) return;
      items.clear();
      size = 0;
      changed();
    },
    key(i) { return [...items.keys()][i] ?? null; },
    get length() { return items.size; },
  };
  const own = (p) => typeof p === 'string' && Object.prototype.hasOwnProperty.call(api, p);
  return new Proxy(Object.create(Storage.prototype), {
    get(t, p) {
      if (own(p)) return api[p];
      if (typeof p === 'string' && items.has(p)) return items.get(p);
      return Reflect.get(t, p);
    },
    set(t, p, v) {
      if (typeof p === 'string' && !own(p)) api.setItem(p, v);
      return true;
    },
    deleteProperty(t, p) {
      if (typeof p === 'string') api.removeItem(p);
      return true;
    },
    has(t, p) { return own(p) || (typeof p === 'string' && items.has(p)); },
    ownKeys() { return [...items.keys()]; },
    getOwnPropertyDescriptor(t, p) {
      if (typeof p !== 'string' || !items.has(p)) return undefined;
      return { value: items.get(p), enumerable: true, configurable: true, writable: true };
    },
  });
};
g.Storage = Storage;
g.localStorage = makeStorage(true);
g.sessionStorage = makeStorage(false);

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


// Binary data: Blob, File, FileReader, ReadableStream, FormData, crypto and object URLs.
const toU8 = (x) => {
  if (x instanceof Uint8Array) return x;
  if (x instanceof ArrayBuffer) return new Uint8Array(x);
  if (ArrayBuffer.isView(x)) return new Uint8Array(x.buffer, x.byteOffset, x.byteLength);
  return null;
};
const utf8 = (s) => new g.TextEncoder().encode(String(s));
const fromUtf8 = (bytes) => new g.TextDecoder().decode(bytes);
const concatBytes = (chunks) => {
  if (chunks.length === 1) return chunks[0];
  let size = 0;
  for (const c of chunks) size += c.length;
  const out = new Uint8Array(size);
  let at = 0;
  for (const c of chunks) {
    out.set(c, at);
    at += c.length;
  }
  return out;
};
const uuid = () => {
  const b = new Uint8Array(V.bytes('random', 16));
  b[6] = (b[6] & 15) | 64;
  b[8] = (b[8] & 63) | 128;
  const h = [...b].map((x) => x.toString(16).padStart(2, '0')).join('');
  return `${h.slice(0, 8)}-${h.slice(8, 12)}-${h.slice(12, 16)}-${h.slice(16, 20)}-${h.slice(20)}`;
};

class ReadableStream {
  constructor(source = {}) {
    this._source = source || {};
    this._queue = [];
    this._waiters = [];
    this._closed = false;
    this._error = null;
    this._locked = false;
    this._pulling = false;
    this._fed = false;
    const stream = this;
    this._controller = {
      enqueue(chunk) {
        if (stream._closed) return;
        stream._queue.push(chunk);
        stream._fed = true;
        stream._flush();
      },
      close() {
        stream._closed = true;
        stream._flush();
      },
      error(e) {
        stream._error = e ?? new TypeError('The stream errored.');
        stream._flush();
      },
      get desiredSize() { return stream._queue.length ? 0 : 1; },
    };
    try {
      const started = this._source.start && this._source.start(this._controller);
      if (started && typeof started.then === 'function') started.catch((e) => this._controller.error(e));
    } catch (e) {
      this._controller.error(e);
    }
  }
  get locked() { return this._locked; }
  _flush() {
    while (this._waiters.length) {
      const w = this._waiters[0];
      if (this._error) w.reject(this._error);
      else if (this._queue.length) w.resolve({ value: this._queue.shift(), done: false });
      else if (this._closed) w.resolve({ value: undefined, done: true });
      else break;
      this._waiters.shift();
    }
    if (!this._waiters.length || this._pulling || !this._source.pull || this._closed || this._error) return;
    this._pulling = true;
    this._fed = false;
    Promise.resolve().then(() => this._source.pull(this._controller)).then(() => {
      this._pulling = false;
      if (this._fed && this._waiters.length) this._flush();
    }, (e) => {
      this._pulling = false;
      this._controller.error(e);
    });
  }
  _read() {
    return new Promise((resolve, reject) => {
      this._waiters.push({ resolve, reject });
      this._flush();
    });
  }
  _cancel(reason) {
    this._queue = [];
    this._closed = true;
    try { if (this._source.cancel) this._source.cancel(reason); } catch (e) { report(e); }
    this._flush();
    return Promise.resolve();
  }
  getReader() {
    if (this._locked) throw new TypeError('ReadableStream is locked to a reader.');
    this._locked = true;
    const stream = this;
    let finished;
    const closed = new Promise((resolve) => { finished = resolve; });
    return {
      read: () => stream._read().then((r) => {
        if (r.done) finished();
        return r;
      }),
      releaseLock: () => { stream._locked = false; },
      cancel: (reason) => stream._cancel(reason),
      closed,
    };
  }
  cancel(reason) { return this._cancel(reason); }
  async *[Symbol.asyncIterator]() {
    const reader = this.getReader();
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) return;
        yield value;
      }
    } finally {
      reader.releaseLock();
    }
  }
  values() { return this[Symbol.asyncIterator](); }
}
const readAll = async (stream) => {
  const reader = stream.getReader();
  const chunks = [];
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    const bytes = typeof value === 'string' ? utf8(value) : toU8(value);
    if (bytes) chunks.push(bytes);
  }
  return chunks.length ? concatBytes(chunks) : new Uint8Array(0);
};

class Blob {
  constructor(parts = [], options = {}) {
    const chunks = [];
    for (const part of parts ?? []) {
      if (part instanceof Blob) {
        chunks.push(part._bytes);
      } else {
        const bytes = toU8(part);
        chunks.push(bytes ? bytes.slice() : utf8(part));
      }
    }
    Object.defineProperty(this, '_bytes', { value: chunks.length ? concatBytes(chunks) : new Uint8Array(0) });
    const type = String(options && options.type !== undefined ? options.type : '');
    this.type = /^[\x20-\x7e]*$/.test(type) ? type.toLowerCase() : '';
  }
  get size() { return this._bytes.length; }
  slice(start = 0, end = this.size, type = '') {
    const n = this.size;
    const at = (v) => (v < 0 ? Math.max(n + v, 0) : Math.min(v, n));
    return new Blob([this._bytes.subarray(at(start), Math.max(at(start), at(end)))], { type });
  }
  text() { return Promise.resolve(fromUtf8(this._bytes)); }
  arrayBuffer() { return Promise.resolve(this._bytes.slice().buffer); }
  bytes() { return Promise.resolve(this._bytes.slice()); }
  stream() {
    const bytes = this._bytes;
    return new ReadableStream({ start(c) { if (bytes.length) c.enqueue(bytes.slice()); c.close(); } });
  }
  get [Symbol.toStringTag]() { return 'Blob'; }
}
class File extends Blob {
  constructor(parts, name, options = {}) {
    super(parts, options);
    this.name = String(name);
    this.lastModified = Number(options && options.lastModified) || Date.now();
    this.webkitRelativePath = '';
  }
  get [Symbol.toStringTag]() { return 'File'; }
}
class ProgressEvent extends Event {
  constructor(type, init = {}) {
    super(type, init);
    this.lengthComputable = !!init.lengthComputable;
    this.loaded = Number(init.loaded) || 0;
    this.total = Number(init.total) || 0;
  }
}
class FileReader {
  constructor() {
    this.readyState = 0;
    this.result = null;
    this.error = null;
    this._token = 0;
    for (const t of ['loadstart', 'progress', 'load', 'abort', 'error', 'loadend']) this['on' + t] = null;
  }
  _emit(type) {
    const size = this.result && this.result.byteLength !== undefined ? this.result.byteLength : 0;
    dispatch(this, new ProgressEvent(type, { lengthComputable: true, loaded: size, total: size }));
  }
  _read(blob, convert) {
    if (this.readyState === 1) throw new DOMException('The object is already busy reading Blobs.', 'InvalidStateError');
    if (!(blob instanceof Blob)) throw new TypeError("Failed to execute on 'FileReader': parameter 1 is not of type 'Blob'.");
    this.readyState = 1;
    this.result = null;
    this.error = null;
    const token = ++this._token;
    addTimer(() => {
      if (token !== this._token) return;
      this._emit('loadstart');
      try {
        this.result = convert(blob._bytes, blob);
        this.readyState = 2;
        this._emit('progress');
        this._emit('load');
      } catch (e) {
        this.readyState = 2;
        this.error = e;
        this._emit('error');
      }
      this._emit('loadend');
    }, 0, [], false);
  }
  readAsArrayBuffer(blob) { this._read(blob, (b) => b.slice().buffer); }
  readAsText(blob) { this._read(blob, (b) => fromUtf8(b)); }
  readAsDataURL(blob) {
    this._read(blob, (b, x) => 'data:' + (x.type || 'application/octet-stream') + ';base64,' + V.bytes('base64', b));
  }
  readAsBinaryString(blob) {
    this._read(blob, (b) => {
      let s = '';
      for (let i = 0; i < b.length; i += 8192) s += String.fromCharCode.apply(null, b.subarray(i, i + 8192));
      return s;
    });
  }
  abort() {
    if (this.readyState !== 1) return;
    this._token++;
    this.readyState = 2;
    this.result = null;
    this._emit('abort');
    this._emit('loadend');
  }
}
Object.assign(FileReader, { EMPTY: 0, LOADING: 1, DONE: 2 });
Object.assign(FileReader.prototype, eventTargetMethods);

class FormData {
  constructor(form) {
    this._entries = [];
    if (!isNode(form)) return;
    for (const el of form.querySelectorAll('input, select, textarea')) {
      const name = el.getAttribute('name');
      if (!name || el.hasAttribute('disabled')) continue;
      const type = (el.getAttribute('type') || '').toLowerCase();
      if ((type === 'checkbox' || type === 'radio') && !el.checked) continue;
      if (['submit', 'button', 'reset', 'image', 'file'].includes(type)) continue;
      this._entries.push([name, String(el.value ?? '')]);
    }
  }
  _value(v, filename) {
    if (!(v instanceof Blob)) return String(v);
    if (v instanceof File && filename === undefined) return v;
    return new File([v], filename ?? (v instanceof File ? v.name : 'blob'), { type: v.type });
  }
  append(name, value, filename) { this._entries.push([String(name), this._value(value, filename)]); }
  set(name, value, filename) {
    name = String(name);
    const i = this._entries.findIndex(([k]) => k === name);
    const entry = [name, this._value(value, filename)];
    this._entries = this._entries.filter(([k]) => k !== name);
    this._entries.splice(i < 0 ? this._entries.length : i, 0, entry);
  }
  get(name) { const e = this._entries.find(([k]) => k === String(name)); return e ? e[1] : null; }
  getAll(name) { return this._entries.filter(([k]) => k === String(name)).map(([, v]) => v); }
  has(name) { return this._entries.some(([k]) => k === String(name)); }
  delete(name) { this._entries = this._entries.filter(([k]) => k !== String(name)); }
  forEach(fn, thisArg) { for (const [k, v] of this._entries) fn.call(thisArg, v, k, this); }
  keys() { return this._entries.map(([k]) => k)[Symbol.iterator](); }
  values() { return this._entries.map(([, v]) => v)[Symbol.iterator](); }
  entries() { return this._entries.map((e) => e.slice())[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  _multipart() {
    const boundary = '----VascoFormBoundary' + uuid().replace(/-/g, '');
    const quote = (s) => String(s).replace(/"/g, '%22').replace(/\r\n|\r|\n/g, '%0D%0A');
    const chunks = [];
    for (const [k, v] of this._entries) {
      if (v instanceof Blob) {
        chunks.push(utf8(`--${boundary}\r\nContent-Disposition: form-data; name="${quote(k)}"; filename="${quote(v.name)}"\r\n` +
                         `Content-Type: ${v.type || 'application/octet-stream'}\r\n\r\n`), v._bytes, utf8('\r\n'));
      } else {
        chunks.push(utf8(`--${boundary}\r\nContent-Disposition: form-data; name="${quote(k)}"\r\n\r\n${v}\r\n`));
      }
    }
    chunks.push(utf8(`--${boundary}--\r\n`));
    return { bytes: concatBytes(chunks), type: 'multipart/form-data; boundary=' + boundary };
  }
}

const objectUrls = new Map();
g.URL.createObjectURL = (obj) => {
  if (!(obj instanceof Blob) && !(obj instanceof MediaSource)) {
    throw new TypeError("Failed to execute 'createObjectURL' on 'URL': Overload resolution failed.");
  }
  const origin = location.origin;
  const url = 'blob:' + (/^https?:\/\//.test(origin) ? origin : 'null') + '/' + uuid();
  objectUrls.set(url, obj);
  if (obj instanceof MediaSource) V.mse('url', obj._id, url);
  return url;
};
g.URL.revokeObjectURL = (url) => {
  url = String(url);
  if (objectUrls.delete(url)) V.mse('revoke', url);
};

const cryptoObject = {
  getRandomValues(array) {
    const bytes = toU8(array);
    if (!bytes || array instanceof Float32Array || array instanceof Float64Array) {
      throw new DOMException('The provided ArrayBufferView is not an integer array.', 'TypeMismatchError');
    }
    if (bytes.length > 65536) throw new DOMException('The ArrayBufferView byte length exceeds 65536.', 'QuotaExceededError');
    bytes.set(new Uint8Array(V.bytes('random', bytes.length)));
    return array;
  },
  randomUUID: () => uuid(),
  subtle: {
    digest(algorithm, data) {
      return new Promise((resolve, reject) => {
        const name = typeof algorithm === 'string' ? algorithm : algorithm && algorithm.name;
        const bytes = toU8(data);
        if (!bytes) throw new TypeError("Failed to execute 'digest' on 'SubtleCrypto': data is not a BufferSource.");
        resolve(V.bytes('digest', bytes, String(name)));
      });
    },
  },
};
if (!g.crypto) g.crypto = cryptoObject;

if (typeof g.structuredClone !== 'function') {
  g.structuredClone = (value) => {
    const seen = new Map();
    const copy = (v) => {
      if (typeof v === 'function' || typeof v === 'symbol') throw new DOMException(String(v) + ' could not be cloned.', 'DataCloneError');
      if (v === null || typeof v !== 'object') return v;
      if (seen.has(v)) return seen.get(v);
      if (isNode(v)) throw new DOMException('A node could not be cloned.', 'DataCloneError');
      let out;
      if (v instanceof Date) out = new Date(v.getTime());
      else if (v instanceof RegExp) out = new RegExp(v.source, v.flags);
      else if (v instanceof ArrayBuffer) out = v.slice(0);
      else if (v instanceof DataView) out = new DataView(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength));
      else if (ArrayBuffer.isView(v)) out = new v.constructor(v);
      else if (v instanceof Blob) out = v;
      else if (v instanceof Error) out = new v.constructor(v.message);
      if (out !== undefined) {
        seen.set(v, out);
        return out;
      }
      if (v instanceof Map) {
        out = new Map();
        seen.set(v, out);
        for (const [k, x] of v) out.set(copy(k), copy(x));
      } else if (v instanceof Set) {
        out = new Set();
        seen.set(v, out);
        for (const x of v) out.add(copy(x));
      } else if (Array.isArray(v)) {
        out = [];
        seen.set(v, out);
        v.forEach((x, i) => { out[i] = copy(x); });
      } else {
        out = {};
        seen.set(v, out);
        for (const k of Object.keys(v)) out[k] = copy(v[k]);
      }
      return out;
    };
    return copy(value);
  };
}

AbortSignal.abort = (reason) => {
  const c = new AbortController();
  c.abort(reason ?? new DOMException('signal is aborted without reason', 'AbortError'));
  return c.signal;
};
AbortSignal.timeout = (ms) => {
  const c = new AbortController();
  addTimer(() => c.abort(new DOMException('signal timed out', 'TimeoutError')), ms, [], false);
  return c.signal;
};
AbortSignal.any = (signals) => {
  const c = new AbortController();
  for (const s of signals) {
    if (s.aborted) {
      c.abort(s.reason);
      break;
    }
    s.addEventListener('abort', () => c.abort(s.reason));
  }
  return c.signal;
};

Object.assign(g, { Blob, File, FileReader, FormData, ReadableStream, ProgressEvent });

// fetch() and XMLHttpRequest: requests run on worker threads and the page polls for the answers,
// so a large download (a video segment, a script) does not freeze the window.
class Headers {
  constructor(init) {
    this._map = new Map();
    if (init instanceof Headers) init = [...init._map];
    if (init && typeof init === 'object' && typeof init[Symbol.iterator] === 'function') {
      for (const [k, v] of init) this.append(k, v);
    } else if (init && typeof init === 'object') {
      for (const k of Object.keys(init)) this.append(k, init[k]);
    }
  }
  get(k) { const v = this._map.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  has(k) { return this._map.has(String(k).toLowerCase()); }
  set(k, v) { this._map.set(String(k).toLowerCase(), String(v)); }
  append(k, v) { const old = this.get(k); this.set(k, old === null ? v : old + ', ' + v); }
  delete(k) { this._map.delete(String(k).toLowerCase()); }
  entries() { return [...this._map].sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0))[Symbol.iterator](); }
  keys() { return [...this.entries()].map(([k]) => k)[Symbol.iterator](); }
  values() { return [...this.entries()].map(([, v]) => v)[Symbol.iterator](); }
  forEach(fn, thisArg) { for (const [k, v] of this.entries()) fn.call(thisArg, v, k, this); }
  getSetCookie() { return []; }
  [Symbol.iterator]() { return this.entries(); }
}
const statusTexts = {
  200: 'OK', 201: 'Created', 202: 'Accepted', 204: 'No Content', 206: 'Partial Content', 301: 'Moved Permanently',
  302: 'Found', 303: 'See Other', 304: 'Not Modified', 307: 'Temporary Redirect', 308: 'Permanent Redirect',
  400: 'Bad Request', 401: 'Unauthorized', 403: 'Forbidden', 404: 'Not Found', 405: 'Method Not Allowed',
  409: 'Conflict', 410: 'Gone', 413: 'Payload Too Large', 416: 'Range Not Satisfiable', 429: 'Too Many Requests',
  500: 'Internal Server Error', 502: 'Bad Gateway', 503: 'Service Unavailable', 504: 'Gateway Timeout',
};
const statusText = (status) => statusTexts[status] || '';
const absolute = (href) => {
  href = String(href);
  if (/^(data|blob):/i.test(href)) return href;
  try { return V.resolve(href, V.url()); } catch (e) { return href; }
};
const bodyOf = (body) => {
  if (body === null || body === undefined) return {};
  if (typeof body === 'string') return { text: body, type: 'text/plain;charset=UTF-8' };
  if (body instanceof URLSearchParams) return { text: body.toString(), type: 'application/x-www-form-urlencoded;charset=UTF-8' };
  if (body instanceof Blob) return { bytes: body._bytes, type: body.type || null };
  if (body instanceof FormData) return body._multipart();
  if (body instanceof ReadableStream) return { stream: body };
  const bytes = toU8(body);
  if (bytes) return { bytes };
  return { text: String(body), type: 'text/plain;charset=UTF-8' };
};
const bodyMethods = {
  _take() {
    if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been consumed.'));
    this.bodyUsed = true;
    if (this._stream) return readAll(this._stream);
    if (this._bytes) return Promise.resolve(this._bytes);
    return Promise.resolve(this._text !== null && this._text !== undefined ? utf8(this._text) : new Uint8Array(0));
  },
  text() {
    if (!this.bodyUsed && !this._stream && typeof this._text === 'string') {
      this.bodyUsed = true;
      return Promise.resolve(this._text);
    }
    return this._take().then(fromUtf8);
  },
  json() { return this.text().then((t) => JSON.parse(t)); },
  arrayBuffer() {
    return this._take().then((b) => (b.byteOffset === 0 && b.byteLength === b.buffer.byteLength ? b.buffer : b.slice().buffer));
  },
  bytes() { return this._take().then((b) => b.slice()); },
  blob() { return this._take().then((b) => new Blob([b], { type: this.headers.get('content-type') || '' })); },
  formData() {
    return this.text().then((t) => {
      const form = new FormData();
      for (const [k, v] of new URLSearchParams(t)) form.append(k, v);
      return form;
    });
  },
};
const setBody = (target, body) => {
  const b = bodyOf(body);
  target._text = b.text ?? null;
  target._bytes = b.bytes ?? null;
  target._stream = b.stream ?? null;
  if (b.type && !target.headers.has('content-type')) target.headers.set('content-type', b.type);
};
class Request {
  constructor(input, init = {}) {
    init = init || {};
    const from = input instanceof Request ? input : null;
    this.url = from ? from.url : absolute(input instanceof URL ? input.href : input);
    this.method = String(init.method ?? (from ? from.method : 'GET')).toUpperCase();
    this.headers = new Headers(init.headers ?? (from ? from.headers : undefined));
    this.signal = init.signal ?? (from ? from.signal : null);
    for (const [k, d] of [['mode', 'cors'], ['credentials', 'same-origin'], ['cache', 'default'], ['redirect', 'follow'],
                          ['referrer', 'about:client'], ['referrerPolicy', ''], ['integrity', ''], ['priority', 'auto']]) {
      this[k] = init[k] ?? (from ? from[k] : d);
    }
    this.keepalive = !!(init.keepalive ?? (from && from.keepalive));
    this.bodyUsed = false;
    const body = init.body !== undefined ? init.body : from ? (from._bytes ?? from._text ?? from._stream) : null;
    if (body !== null && body !== undefined && (this.method === 'GET' || this.method === 'HEAD')) {
      throw new TypeError("Failed to construct 'Request': Request with GET/HEAD method cannot have body.");
    }
    setBody(this, body);
  }
  get body() { return this._stream; }
  clone() { return new Request(this); }
}
class Response {
  constructor(body = null, init = {}) {
    init = init || {};
    this.status = init.status ?? 200;
    this.statusText = init.statusText ?? statusText(this.status);
    this.ok = this.status >= 200 && this.status < 300;
    this.headers = new Headers(init.headers);
    this.url = init.url ?? '';
    this.redirected = !!init.redirected;
    this.type = init.type ?? 'basic';
    this.bodyUsed = false;
    setBody(this, body);
  }
  get body() {
    if (this._stream) return this._stream;
    if (this._bytes === null && this._text === null) return null;
    const bytes = this._bytes ?? utf8(this._text);
    this._bytes = null;
    this._text = null;
    this._stream = new ReadableStream({ start(c) { if (bytes.length) c.enqueue(bytes); c.close(); } });
    return this._stream;
  }
  clone() {
    if (this.bodyUsed) throw new TypeError("Failed to execute 'clone' on 'Response': Response body is already used");
    const copy = new Response(null, this);
    copy._text = this._text;
    copy._bytes = this._bytes;
    copy._stream = this._stream;
    return copy;
  }
  static error() {
    const r = new Response(null, { status: 0, type: 'error' });
    r.ok = false;
    return r;
  }
  static redirect(url, status = 302) { return new Response(null, { status, headers: { location: absolute(url) } }); }
  static json(data, init = {}) {
    const headers = new Headers(init && init.headers);
    if (!headers.has('content-type')) headers.set('content-type', 'application/json');
    return new Response(JSON.stringify(data), { ...init, headers });
  }
}
Object.assign(Request.prototype, bodyMethods);
Object.assign(Response.prototype, bodyMethods);

const pendingHttp = new Map();
let httpTimer = 0;
const pollHttp = () => {
  httpTimer = 0;
  let results = [];
  try { results = V.http_poll(); } catch (e) { report(e); }
  for (const r of results) {
    const done = pendingHttp.get(r.id);
    if (!done) continue;
    pendingHttp.delete(r.id);
    try { done(r); } catch (e) { report(e); }
  }
  if (pendingHttp.size && !httpTimer) httpTimer = addTimer(pollHttp, 8, [], false);
};
const startHttp = (method, url, body, headers, done) => {
  const flat = [];
  for (const [k, v] of headers) flat.push(k, v);
  const id = V.http_start(method, url, body, flat);
  pendingHttp.set(id, done);
  if (!httpTimer) httpTimer = addTimer(pollHttp, 8, [], false);
  return id;
};
const cancelHttp = (id) => {
  if (!id) return;
  pendingHttp.delete(id);
  V.http_cancel(id);
};
const localResponse = (url) => {
  if (/^blob:/i.test(url)) {
    const obj = objectUrls.get(url);
    if (!(obj instanceof Blob)) throw new TypeError('Failed to fetch: the blob URL is not valid.');
    return { status: 200, url, headers: { 'content-type': obj.type, 'content-length': String(obj.size) }, bytes: obj._bytes };
  }
  const comma = url.indexOf(',');
  if (comma < 0) throw new TypeError('Failed to fetch: the data URL is not valid.');
  const meta = url.slice(5, comma);
  const data = url.slice(comma + 1);
  const base64 = /;base64$/i.test(meta);
  const type = (base64 ? meta.slice(0, -7) : meta) || 'text/plain;charset=US-ASCII';
  let bytes;
  if (base64) {
    const s = g.atob(decodeURIComponent(data));
    bytes = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) bytes[i] = s.charCodeAt(i);
  } else {
    bytes = utf8(decodeURIComponent(data));
  }
  return { status: 200, url, headers: { 'content-type': type }, bytes };
};
const abortError = (signal) => signal.reason ?? new DOMException('The operation was aborted.', 'AbortError');
g.fetch = (input, init) => {
  let request;
  try { request = new Request(input, init); } catch (e) { return Promise.reject(e); }
  const signal = request.signal;
  if (signal && signal.aborted) return Promise.reject(abortError(signal));
  const url = request.url;
  if (/^(data|blob):/i.test(url)) {
    return new Promise((resolve) => {
      const r = localResponse(url);
      resolve(new Response(r.bytes, { status: r.status, headers: r.headers, url }));
    });
  }
  const send = (payload) => new Promise((resolve, reject) => {
    let id = 0;
    const onAbort = () => {
      cancelHttp(id);
      reject(abortError(signal));
    };
    try {
      id = startHttp(request.method, url, payload, request.headers, (r) => {
        if (signal) signal.removeEventListener('abort', onAbort);
        if (r.error !== undefined) {
          reject(new TypeError('Failed to fetch: ' + r.error));
          return;
        }
        resolve(new Response(new Uint8Array(r.body),
                             { status: r.status, headers: r.headers, url: r.url, redirected: r.url !== url }));
      });
    } catch (e) {
      reject(new TypeError('Failed to fetch: ' + (e && e.message ? e.message : e)));
      return;
    }
    if (signal) signal.addEventListener('abort', onAbort);
  });
  if (request._stream) return readAll(request._stream).then(send);
  return send(request._bytes ?? request._text ?? null);
};
Object.assign(g, { Headers, Request, Response });

class XMLHttpRequest {
  constructor() {
    this.readyState = 0;
    this.status = 0;
    this.statusText = '';
    this.responseText = '';
    this.response = '';
    this.responseType = '';
    this.responseURL = '';
    this.responseXML = null;
    this.withCredentials = false;
    this.timeout = 0;
    this._headers = {};
    this._responseHeaders = {};
    this._id = 0;
    this._sent = false;
    this.upload = { addEventListener() {}, removeEventListener() {}, dispatchEvent() { return true; } };
    for (const t of ['readystatechange', 'loadstart', 'progress', 'load', 'error', 'abort', 'timeout', 'loadend']) {
      this['on' + t] = null;
    }
  }
  open(method, url, isAsync = true) {
    cancelHttp(this._id);
    this._id = 0;
    this._method = String(method).toUpperCase();
    this._url = String(url);
    this._async = isAsync !== false;
    this._headers = {};
    this._responseHeaders = {};
    this._sent = false;
    this.status = 0;
    this.statusText = '';
    this.response = '';
    this.responseText = '';
    this.responseURL = '';
    this.readyState = 1;
    this._emit('readystatechange');
  }
  setRequestHeader(k, v) {
    if (this.readyState !== 1 || this._sent) {
      throw new DOMException("Failed to execute 'setRequestHeader' on 'XMLHttpRequest': The object's state must be OPENED.", 'InvalidStateError');
    }
    const key = String(k).toLowerCase();
    this._headers[key] = key in this._headers ? this._headers[key] + ', ' + String(v) : String(v);
  }
  getResponseHeader(k) { const v = this._responseHeaders[String(k).toLowerCase()]; return v === undefined ? null : v; }
  getAllResponseHeaders() { return Object.entries(this._responseHeaders).map(([k, v]) => `${k}: ${v}\r\n`).join(''); }
  overrideMimeType() {}
  abort() {
    const active = this._sent && this.readyState !== 4;
    cancelHttp(this._id);
    this._id = 0;
    this._sent = false;
    if (active) {
      this.readyState = 4;
      this.status = 0;
      this._emit('readystatechange');
      this._emit('abort');
      this._emit('loadend');
    }
    this.readyState = 0;
  }
  _emit(type, loaded = 0, total = 0) {
    dispatch(this, new ProgressEvent(type, { lengthComputable: total > 0, loaded, total }));
  }
  _fail(type) {
    this._id = 0;
    this.readyState = 4;
    this.status = 0;
    this.response = this.responseType === '' || this.responseType === 'text' ? '' : null;
    this._emit('readystatechange');
    this._emit(type);
    this._emit('loadend');
  }
  _finish(r) {
    this._id = 0;
    this.status = r.status;
    this.statusText = statusText(r.status);
    this.responseURL = r.url;
    this._responseHeaders = {};
    for (const k of Object.keys(r.headers)) this._responseHeaders[k.toLowerCase()] = r.headers[k];
    let text = typeof r.text === 'string' ? r.text : null;
    const bytes = r.bytes || utf8(text || '');
    const asText = () => (text === null ? (text = fromUtf8(bytes)) : text);
    const type = this.responseType;
    if (type === 'arraybuffer') {
      this.response = bytes.byteOffset === 0 && bytes.byteLength === bytes.buffer.byteLength ? bytes.buffer : bytes.slice().buffer;
    } else if (type === 'blob') {
      this.response = new Blob([bytes], { type: this._responseHeaders['content-type'] || '' });
    } else if (type === 'json') {
      try { this.response = JSON.parse(asText()); } catch (e) { this.response = null; }
    } else if (type === 'document') {
      this.response = null;
    } else {
      this.response = asText();
    }
    this.responseText = type === '' || type === 'text' ? asText() : '';
    const size = bytes.length;
    this.readyState = 2;
    this._emit('readystatechange');
    this.readyState = 3;
    this._emit('readystatechange');
    this._emit('progress', size, size);
    this.readyState = 4;
    this._emit('readystatechange');
    this._emit('load', size, size);
    this._emit('loadend', size, size);
  }
  send(body = null) {
    if (this.readyState !== 1 || this._sent) {
      throw new DOMException("Failed to execute 'send' on 'XMLHttpRequest': The object's state must be OPENED.", 'InvalidStateError');
    }
    this._sent = true;
    const method = this._method;
    const b = method === 'GET' || method === 'HEAD' ? {} : bodyOf(body);
    const url = absolute(this._url);
    const local = /^(data|blob):/i.test(url);
    if (!this._async) {
      try {
        if (local) {
          this._finish(localResponse(url));
        } else {
          const text = b.text !== undefined ? b.text : b.bytes ? fromUtf8(b.bytes) : '';
          const r = V.http(method, url, text, this._headers['content-type'] || b.type || 'text/plain;charset=UTF-8');
          this._finish({ status: r.status, url: r.url, headers: r.headers, text: r.body, bytes: null });
        }
      } catch (e) {
        this._fail('error');
      }
      return;
    }
    this._emit('loadstart');
    if (local) {
      addTimer(() => {
        try { this._finish(localResponse(url)); } catch (e) { this._fail('error'); }
      }, 0, [], false);
      return;
    }
    const headers = Object.entries(this._headers);
    if (b.type && !('content-type' in this._headers)) headers.push(['content-type', b.type]);
    const go = (payload) => {
      try {
        this._id = startHttp(method, url, payload, headers, (r) => {
          if (r.error !== undefined) this._fail('error');
          else this._finish({ status: r.status, url: r.url, headers: r.headers, bytes: new Uint8Array(r.body) });
        });
      } catch (e) {
        addTimer(() => this._fail('error'), 0, [], false);
        return;
      }
      if (this.timeout > 0) {
        const id = this._id;
        addTimer(() => {
          if (this._id !== id) return;
          cancelHttp(id);
          this._fail('timeout');
        }, this.timeout, [], false);
      }
    };
    if (b.stream) readAll(b.stream).then(go);
    else go(b.bytes ?? b.text ?? null);
  }
}
Object.assign(XMLHttpRequest, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 });
Object.assign(XMLHttpRequest.prototype, eventTargetMethods);
g.XMLHttpRequest = XMLHttpRequest;

// Media Source Extensions: the page downloads the media itself and appends it to SourceBuffers.
const toRanges = (flat) => {
  const ranges = [];
  for (let i = 0; i + 1 < flat.length; i += 2) ranges.push([flat[i], flat[i + 1]]);
  const pick = (i, side) => {
    if (!ranges[i]) throw new DOMException('The index provided is not in the allowed range.', 'IndexSizeError');
    return ranges[i][side];
  };
  return { get length() { return ranges.length; }, start: (i) => pick(i, 0), end: (i) => pick(i, 1) };
};
const invalidState = (message) => new DOMException(message, 'InvalidStateError');
class SourceBufferList {
  constructor() { this._list = []; }
  get length() { return this._list.length; }
  _sync() {
    for (let i = 0; i < 16; i++) delete this[i];
    this._list.forEach((sb, i) => { this[i] = sb; });
  }
  [Symbol.iterator]() { return this._list[Symbol.iterator](); }
}
Object.assign(SourceBufferList.prototype, eventTargetMethods);
class SourceBuffer {
  constructor(ms, id, type) {
    this._ms = ms;
    this._id = id;
    this._type = type;
    this._mode = /^audio\/(mpeg|mp3|aac)/i.test(type) ? 'sequence' : 'segments';
    this._offset = 0;
    this._windowStart = 0;
    this._windowEnd = Infinity;
    this._poll = 0;
    this._removed = false;
    this.updating = false;
    this.audioTracks = [];
    this.videoTracks = [];
    this.textTracks = [];
    for (const t of ['updatestart', 'update', 'updateend', 'error', 'abort']) this['on' + t] = null;
  }
  _check() {
    if (this._removed) throw invalidState('This SourceBuffer has been removed from the parent media source.');
    if (this.updating) throw invalidState('This SourceBuffer is still processing an appendBuffer or remove operation.');
  }
  _fire(type) { dispatch(this, new Event(type)); }
  get mode() { return this._mode; }
  set mode(v) {
    this._check();
    this._mode = String(v) === 'sequence' ? 'sequence' : 'segments';
  }
  get timestampOffset() { return this._offset; }
  set timestampOffset(v) {
    this._check();
    this._offset = Number(v) || 0;
    V.mse('set', this._id, 'offset', this._offset);
  }
  get appendWindowStart() { return this._windowStart; }
  set appendWindowStart(v) {
    this._check();
    this._windowStart = Math.max(0, Number(v) || 0);
    V.mse('set', this._id, 'window_start', this._windowStart);
  }
  get appendWindowEnd() { return this._windowEnd; }
  set appendWindowEnd(v) {
    this._check();
    this._windowEnd = Number(v);
    V.mse('set', this._id, 'window_end', this._windowEnd);
  }
  get buffered() {
    if (this._removed) throw invalidState('This SourceBuffer has been removed from the parent media source.');
    return toRanges(V.mse('buffered', this._id));
  }
  appendBuffer(data) {
    this._check();
    const bytes = toU8(data);
    if (!bytes) throw new TypeError("Failed to execute 'appendBuffer' on 'SourceBuffer': The provided value is not an ArrayBuffer or ArrayBufferView.");
    if (this._ms.readyState === 'ended') this._ms._setState('open');
    if (!V.mse('append', this._id, bytes)) {
      throw new DOMException('The SourceBuffer is full, and cannot free space to append additional buffers.', 'QuotaExceededError');
    }
    this.updating = true;
    queueMicrotask(() => this._fire('updatestart'));
    const check = () => {
      this._poll = 0;
      if (!this.updating) return;
      const state = V.mse('pending', this._id);
      if (state === 1) {
        this._poll = addTimer(check, 4, [], false);
        return;
      }
      this.updating = false;
      if (state < 0) {
        this._fire('error');
        this._fire('updateend');
        return;
      }
      this._fire('update');
      this._fire('updateend');
    };
    this._poll = addTimer(check, 1, [], false);
  }
  remove(start, end) {
    this._check();
    start = Number(start);
    end = Number(end);
    if (!(start >= 0) || !(end > start)) throw new TypeError("Failed to execute 'remove' on 'SourceBuffer': The start and end are not valid.");
    if (this._ms.readyState === 'ended') this._ms._setState('open');
    V.mse('remove', this._id, start, end);
    this.updating = true;
    this._poll = addTimer(() => {
      this._poll = 0;
      this._fire('updatestart');
      this.updating = false;
      this._fire('update');
      this._fire('updateend');
    }, 0, [], false);
  }
  abort() {
    if (this._removed || this._ms.readyState !== 'open') throw invalidState('The MediaSource is not open.');
    V.mse('abort', this._id);
    if (this.updating) {
      if (this._poll) g.clearTimeout(this._poll);
      this._poll = 0;
      this.updating = false;
      this._fire('abort');
      this._fire('updateend');
    }
    this._windowStart = 0;
    this._windowEnd = Infinity;
    V.mse('set', this._id, 'window_start', 0);
    V.mse('set', this._id, 'window_end', Infinity);
  }
  changeType(type) {
    this._check();
    if (!V.mse('type', this._id, String(type))) throw new DOMException('The type provided is not supported.', 'NotSupportedError');
    this._type = String(type);
  }
}
Object.assign(SourceBuffer.prototype, eventTargetMethods);
class MediaSource {
  constructor() {
    this._id = V.mse('create');
    this._duration = NaN;
    this._element = null;
    this.readyState = 'closed';
    this.sourceBuffers = new SourceBufferList();
    this.activeSourceBuffers = new SourceBufferList();
    for (const t of ['sourceopen', 'sourceended', 'sourceclose']) this['on' + t] = null;
  }
  static isTypeSupported(type) { return V.mse('supported', String(type)); }
  static get canConstructInDedicatedWorker() { return false; }
  get handle() { return this; }
  get duration() { return this.readyState === 'closed' ? NaN : this._duration; }
  set duration(v) {
    const d = Number(v);
    if (Number.isNaN(d) || d < 0) throw new TypeError("Failed to set the 'duration' property on 'MediaSource': The value provided is invalid.");
    if (this.readyState !== 'open') throw invalidState("The MediaSource's readyState is not 'open'.");
    if (this.sourceBuffers._list.some((sb) => sb.updating)) throw invalidState('A SourceBuffer is still updating.');
    this._duration = d;
    V.mse('duration', this._id, d);
  }
  _setState(state) {
    if (this.readyState === state) return;
    this.readyState = state;
    dispatch(this, new Event(state === 'open' ? 'sourceopen' : state === 'ended' ? 'sourceended' : 'sourceclose'));
  }
  addSourceBuffer(type) {
    type = String(type);
    if (!type) throw new TypeError("Failed to execute 'addSourceBuffer' on 'MediaSource': The type provided is empty.");
    if (!MediaSource.isTypeSupported(type)) {
      throw new DOMException(`The type provided ('${type}') is unsupported.`, 'NotSupportedError');
    }
    if (this.readyState !== 'open') throw invalidState("The MediaSource's readyState is not 'open'.");
    const id = V.mse('add', this._id, type);
    if (id < 0) throw new DOMException('This MediaSource has reached the limit of SourceBuffer objects it can handle.', 'QuotaExceededError');
    const sb = new SourceBuffer(this, id, type);
    for (const list of [this.sourceBuffers, this.activeSourceBuffers]) {
      list._list.push(sb);
      list._sync();
      queueMicrotask(() => dispatch(list, new Event('addsourcebuffer')));
    }
    return sb;
  }
  removeSourceBuffer(sb) {
    const i = this.sourceBuffers._list.indexOf(sb);
    if (i < 0) throw new DOMException('The SourceBuffer provided is not contained in this MediaSource.', 'NotFoundError');
    if (sb.updating) {
      if (sb._poll) g.clearTimeout(sb._poll);
      sb._poll = 0;
      sb.updating = false;
      sb._fire('abort');
      sb._fire('updateend');
    }
    V.mse('drop', sb._id);
    sb._removed = true;
    for (const list of [this.sourceBuffers, this.activeSourceBuffers]) {
      const at = list._list.indexOf(sb);
      if (at < 0) continue;
      list._list.splice(at, 1);
      list._sync();
      queueMicrotask(() => dispatch(list, new Event('removesourcebuffer')));
    }
  }
  endOfStream(error) {
    if (this.readyState !== 'open') throw invalidState("The MediaSource's readyState is not 'open'.");
    if (this.sourceBuffers._list.some((sb) => sb.updating)) throw invalidState('A SourceBuffer is still updating.');
    if (!error) {
      let end = 0;
      for (const sb of this.sourceBuffers._list) {
        const r = V.mse('buffered', sb._id);
        if (r.length) end = Math.max(end, r[r.length - 1]);
      }
      if (end > 0 && end !== this._duration) {
        this._duration = end;
        V.mse('duration', this._id, end);
      }
    }
    V.mse('end', this._id);
    this._setState('ended');
  }
  setLiveSeekableRange() {}
  clearLiveSeekableRange() {}
}
Object.assign(MediaSource.prototype, eventTargetMethods);
Object.assign(g, { MediaSource, SourceBuffer, SourceBufferList });

const mediaSources = new WeakMap();
const detachSource = (el) => {
  const ms = mediaSources.get(el);
  if (!ms) return;
  mediaSources.delete(el);
  ms._element = null;
  for (const sb of ms.sourceBuffers._list) {
    if (sb._poll) g.clearTimeout(sb._poll);
    sb._poll = 0;
    sb.updating = false;
    sb._removed = true;
    V.mse('drop', sb._id);
  }
  for (const list of [ms.sourceBuffers, ms.activeSourceBuffers]) {
    list._list = [];
    list._sync();
  }
  V.mse('detach', ms._id);
  ms._duration = NaN;
  ms._setState('closed');
};
const attachSource = (el, value) => {
  detachSource(el);
  const url = String(value).trim();
  if (!/^blob:/i.test(url)) return;
  const obj = objectUrls.get(url);
  if (obj instanceof MediaSource) {
    if (obj.readyState !== 'closed' || !V.mse('attach', el, obj._id, url)) return;
    mediaSources.set(el, obj);
    obj._element = el;
    addTimer(() => { if (obj._element === el) obj._setState('open'); }, 0, [], false);
  } else if (obj instanceof Blob) {
    V.mse('blob', url, obj._bytes);
    V.media_control(el, 'load', 0);
  }
};
define('srcObject', function () { return isMedia(this) ? (mediaSources.get(this) ?? null) : undefined; }, function (v) {
  if (!isMedia(this)) return;
  if (v instanceof MediaSource) this.setAttribute('src', g.URL.createObjectURL(v));
  else if (v === null || v === undefined) this.removeAttribute('src');
});
g.navigator.mediaCapabilities = {
  decodingInfo(config = {}) {
    const parts = [config.video, config.audio].filter(Boolean);
    const ok = parts.length > 0 && parts.every((c) => MediaSource.isTypeSupported(String(c.contentType || '')));
    return Promise.resolve({ supported: ok, smooth: ok, powerEfficient: false, keySystemAccess: null });
  },
  encodingInfo() { return Promise.resolve({ supported: false, smooth: false, powerEfficient: false }); },
};
g.navigator.mediaSession = { metadata: null, playbackState: 'none', setActionHandler() {}, setPositionState() {} };
g.navigator.requestMediaKeySystemAccess = () =>
  Promise.reject(new DOMException('Protected (DRM) media is not supported.', 'NotSupportedError'));
g.MediaMetadata = class MediaMetadata {
  constructor(init = {}) { Object.assign(this, { title: '', artist: '', album: '', artwork: [] }, init); }
};

// Custom elements and shadow roots. A shadow root is a <vasco-shadow-root> element placed first
// inside its host, so its content is laid out like the host's own children.
const nativeCreateElement = NodeProto.createElement;
const nativeInsertBefore = NodeProto.insertBefore;
const ceDefs = new Map();
const ceByCtor = new Map();
const ceUpgraded = new WeakSet();
const ceWaiting = new Map();
let ceConstructing = null;
function HTMLElement() {
  const target = new.target;
  if (!target) throw new TypeError("Failed to construct 'HTMLElement': Please use the 'new' operator.");
  let el = ceConstructing;
  ceConstructing = null;
  if (!el) {
    const def = ceByCtor.get(target);
    if (!def) throw new TypeError("Failed to construct 'HTMLElement': Illegal constructor");
    el = nativeCreateElement.call(doc, def.name);
    ceUpgraded.add(el);
  }
  Object.setPrototypeOf(el, target.prototype);
  return el;
}
HTMLElement.prototype = NodeProto;
g.HTMLElement = HTMLElement;
for (const name of ['HTMLDivElement', 'HTMLSpanElement', 'HTMLAnchorElement', 'HTMLButtonElement', 'HTMLInputElement',
                    'HTMLImageElement', 'HTMLFormElement', 'HTMLScriptElement', 'HTMLStyleElement', 'HTMLLinkElement',
                    'HTMLIFrameElement', 'HTMLCanvasElement', 'HTMLTemplateElement', 'HTMLSlotElement', 'HTMLUnknownElement',
                    'HTMLBodyElement', 'HTMLHeadElement', 'HTMLHtmlElement', 'HTMLParagraphElement', 'HTMLTextAreaElement',
                    'HTMLSelectElement', 'HTMLOptionElement', 'HTMLLabelElement', 'HTMLUListElement', 'HTMLLIElement',
                    'HTMLTableElement', 'HTMLMetaElement', 'HTMLHeadingElement', 'HTMLPreElement', 'HTMLDialogElement',
                    'ShadowRoot']) {
  if (typeof g[name] !== 'function') g[name] = HTMLElement;
}
const ceActive = () => ceDefs.size > 0;
const ceWalk = (root, fn) => {
  if (!isNode(root)) return;
  const stack = [root];
  while (stack.length) {
    const n = stack.pop();
    if (n.nodeType === 1 && n !== root) fn(n);
    else if (n === root && n.nodeType === 1) fn(n);
    const kids = n.children;
    for (let i = kids.length - 1; i >= 0; i--) stack.push(kids[i]);
  }
};
const ceCall = (el, name, ...args) => {
  if (typeof el[name] !== 'function') return;
  try { el[name](...args); } catch (e) { report(e); }
};
const ceUpgrade = (el) => {
  if (ceUpgraded.has(el)) return;
  const def = ceDefs.get(el.localName);
  if (!def) return;
  ceUpgraded.add(el);
  ceConstructing = el;
  try { new def.ctor(); } catch (e) { report(e); } finally { ceConstructing = null; }
  if (def.observed.size) {
    for (const name of el.getAttributeNames()) {
      if (def.observed.has(name)) ceCall(el, 'attributeChangedCallback', name, null, el.getAttribute(name), null);
    }
  }
  if (el.isConnected) ceCall(el, 'connectedCallback');
};
const ceConnect = (root) => {
  if (!ceActive() || !isNode(root) || !root.isConnected) return;
  ceWalk(root, (el) => {
    if (!ceUpgraded.has(el)) ceUpgrade(el);
    else if (ceDefs.has(el.localName)) ceCall(el, 'connectedCallback');
  });
};
const ceDisconnect = (root) => {
  if (!ceActive() || !isNode(root)) return;
  ceWalk(root, (el) => { if (ceUpgraded.has(el) && ceDefs.has(el.localName)) ceCall(el, 'disconnectedCallback'); });
};
const insertedNodes = (child) => (child && child.nodeType === 11 ? [...child.childNodes] : [child]);
const wrapNode = (name, make) => {
  const native = NodeProto[name];
  Object.defineProperty(NodeProto, name, { value: make(native), writable: true, configurable: true });
};
const afterInsert = (nodes, was) => {
  nodes.forEach((n, i) => {
    if (was[i] && !n.isConnected) ceDisconnect(n);
    else if (n.isConnected) {
      if (was[i]) ceDisconnect(n);
      ceConnect(n);
    }
  });
};
wrapNode('appendChild', (native) => function (child) {
  if (!ceActive()) return native.call(this, child);
  const nodes = insertedNodes(child);
  const was = nodes.map((n) => isNode(n) && n.isConnected);
  const r = native.call(this, child);
  afterInsert(nodes, was);
  return r;
});
wrapNode('insertBefore', (native) => function (child, ref) {
  if (!ceActive()) return native.call(this, child, ref);
  const nodes = insertedNodes(child);
  const was = nodes.map((n) => isNode(n) && n.isConnected);
  const r = native.call(this, child, ref);
  afterInsert(nodes, was);
  return r;
});
wrapNode('replaceChild', (native) => function (child, old) {
  if (!ceActive()) return native.call(this, child, old);
  const oldWas = isNode(old) && old.isConnected;
  const nodes = insertedNodes(child);
  const was = nodes.map((n) => isNode(n) && n.isConnected);
  const r = native.call(this, child, old);
  if (oldWas && !old.isConnected) ceDisconnect(old);
  afterInsert(nodes, was);
  return r;
});
wrapNode('removeChild', (native) => function (child) {
  const was = ceActive() && isNode(child) && child.isConnected;
  const r = native.call(this, child);
  if (was) ceDisconnect(child);
  return r;
});
wrapNode('remove', (native) => function () {
  const was = ceActive() && this.isConnected;
  native.call(this);
  if (was) ceDisconnect(this);
});
wrapNode('createElement', (native) => function (tag) {
  const el = native.call(this, tag);
  if (ceActive() && ceDefs.has(el.localName)) ceUpgrade(el);
  return el;
});
wrapNode('setAttribute', (native) => function (name, value) {
  const n = String(name).toLowerCase();
  const def = ceUpgraded.has(this) ? ceDefs.get(this.localName) : null;
  const old = def && def.observed.has(n) ? this.getAttribute(n) : undefined;
  native.call(this, name, value);
  if (n === 'src' && isMedia(this)) attachSource(this, String(value));
  if (old !== undefined) ceCall(this, 'attributeChangedCallback', n, old, String(value), null);
});
wrapNode('removeAttribute', (native) => function (name) {
  const n = String(name).toLowerCase();
  const def = ceUpgraded.has(this) ? ceDefs.get(this.localName) : null;
  const old = def && def.observed.has(n) ? this.getAttribute(n) : undefined;
  native.call(this, name);
  if (n === 'src' && isMedia(this)) detachSource(this);
  if (old !== undefined && old !== null) ceCall(this, 'attributeChangedCallback', n, old, null, null);
});
const shadowRoots = new WeakMap();
for (const prop of ['innerHTML', 'textContent']) {
  const d = Object.getOwnPropertyDescriptor(NodeProto, prop);
  if (!d || !d.set) continue;
  Object.defineProperty(NodeProto, prop, {
    get: d.get,
    set(v) {
      const connected = ceActive() && this.nodeType === 1 && this.isConnected;
      const old = connected ? [...this.children] : [];
      d.set.call(this, v);
      const root = shadowRoots.get(this);
      if (root) nativeInsertBefore.call(this, root, this.firstChild);
      for (const n of old) if (n !== root) ceDisconnect(n);
      if (connected) for (const n of [...this.children]) if (n !== root) ceConnect(n);
    },
    configurable: true,
    enumerable: true,
  });
}
g.customElements = {
  define(name, ctor, options = {}) {
    name = String(name);
    if (!/^[a-z][a-z0-9._\u00b7-\uffff]*-[a-z0-9._\u00b7-\uffff-]*$/.test(name)) {
      throw new DOMException(`Failed to execute 'define' on 'CustomElementRegistry': "${name}" is not a valid custom element name`, 'SyntaxError');
    }
    if (ceDefs.has(name)) {
      throw new DOMException(`Failed to execute 'define' on 'CustomElementRegistry': the name "${name}" has already been used with this registry`, 'NotSupportedError');
    }
    if (typeof ctor !== 'function') throw new TypeError("Failed to execute 'define' on 'CustomElementRegistry': The callback provided as parameter 2 is not a function.");
    if (ceByCtor.has(ctor)) {
      throw new DOMException("Failed to execute 'define' on 'CustomElementRegistry': this constructor has already been used with this registry", 'NotSupportedError');
    }
    let observed = [];
    try { observed = ctor.observedAttributes || []; } catch (e) { report(e); }
    const def = { name, ctor, observed: new Set([...observed].map((a) => String(a).toLowerCase())) };
    ceDefs.set(name, def);
    ceByCtor.set(ctor, def);
    let found = [];
    try { found = doc.querySelectorAll(name); } catch (e) {}
    for (const el of found) ceUpgrade(el);
    const waiting = ceWaiting.get(name);
    if (waiting) {
      ceWaiting.delete(name);
      for (const resolve of waiting) resolve(ctor);
    }
  },
  get(name) { const d = ceDefs.get(String(name)); return d ? d.ctor : undefined; },
  getName(ctor) { const d = ceByCtor.get(ctor); return d ? d.name : null; },
  whenDefined(name) {
    name = String(name);
    const d = ceDefs.get(name);
    if (d) return Promise.resolve(d.ctor);
    return new Promise((resolve) => {
      if (!ceWaiting.has(name)) ceWaiting.set(name, []);
      ceWaiting.get(name).push(resolve);
    });
  },
  upgrade(root) { ceWalk(root, ceUpgrade); },
};
g.CustomElementRegistry = function CustomElementRegistry() { throw new TypeError('Illegal constructor'); };

const adoptedSheets = new WeakMap();
const isShadowRoot = (n) => isNode(n) && n.localName === 'vasco-shadow-root';
const refreshAdopted = (root) => {
  const entry = adoptedSheets.get(root);
  if (!entry) return;
  if (!entry.style) {
    entry.style = nativeCreateElement.call(doc, 'style');
    entry.style.setAttribute('data-vasco-adopted', '');
    const parent = root === doc ? (doc.head || doc.documentElement) : root;
    if (!parent) return;
    nativeInsertBefore.call(parent, entry.style, parent.firstChild);
  }
  entry.style.textContent = entry.sheets.map((s) => s._text).join('\n');
};
class CSSStyleSheet {
  constructor(options = {}) {
    this._text = '';
    this._owners = new Set();
    this.media = String((options && options.media) || '');
    this.disabled = !!(options && options.disabled);
  }
  get cssRules() { return this._text.split('}').filter((r) => r.trim()).map((r) => ({ cssText: r.trim() + ' }' })); }
  get rules() { return this.cssRules; }
  replaceSync(text) {
    this._text = String(text);
    for (const owner of this._owners) refreshAdopted(owner);
  }
  replace(text) {
    this.replaceSync(text);
    return Promise.resolve(this);
  }
  insertRule(rule, index = 0) {
    this.replaceSync(index === 0 ? rule + '\n' + this._text : this._text + '\n' + rule);
    return index;
  }
  deleteRule() {}
  addRule(selector, style) {
    this.insertRule(`${selector} { ${style} }`, -1);
    return -1;
  }
}
if (typeof g.CSSStyleSheet !== 'function') g.CSSStyleSheet = CSSStyleSheet;
Object.defineProperty(NodeProto, 'adoptedStyleSheets', {
  get() { const e = adoptedSheets.get(this); return e ? e.sheets : []; },
  set(list) {
    if (this !== doc && !isShadowRoot(this)) return;
    let entry = adoptedSheets.get(this);
    if (!entry) {
      entry = { sheets: [], style: null };
      adoptedSheets.set(this, entry);
    }
    for (const s of entry.sheets) if (s._owners) s._owners.delete(this);
    entry.sheets = [...(list || [])].filter((s) => s instanceof CSSStyleSheet);
    for (const s of entry.sheets) s._owners.add(this);
    refreshAdopted(this);
  },
  configurable: true,
});
Object.defineProperty(NodeProto, 'attachShadow', {
  value(init = {}) {
    if (this.nodeType !== 1) throw new DOMException('This element does not support attachShadow', 'NotSupportedError');
    if (shadowRoots.has(this)) {
      throw new DOMException('Shadow root cannot be created on a host which already hosts a shadow tree.', 'NotSupportedError');
    }
    const root = nativeCreateElement.call(doc, 'vasco-shadow-root');
    Object.defineProperties(root, {
      host: { value: this, configurable: true },
      mode: { value: init && init.mode === 'closed' ? 'closed' : 'open', configurable: true },
      delegatesFocus: { value: !!(init && init.delegatesFocus), configurable: true },
      activeElement: { get: () => null, configurable: true },
    });
    nativeInsertBefore.call(this, root, this.firstChild);
    shadowRoots.set(this, root);
    return root;
  },
  writable: true,
  configurable: true,
});
define('shadowRoot', function () {
  const root = shadowRoots.get(this);
  return root && root.mode === 'open' ? root : null;
});
Object.defineProperty(NodeProto, 'getRootNode', {
  value(options) {
    const composed = !!(options && options.composed);
    let n = this;
    while (n.parentNode && (composed || !isShadowRoot(n))) n = n.parentNode;
    return n;
  },
  writable: true,
  configurable: true,
});
Object.defineProperty(NodeProto, 'attachInternals', {
  value() {
    return {
      form: null, labels: [], states: new Set(), validity: { valid: true }, validationMessage: '', willValidate: false,
      setFormValue() {}, setValidity() {}, checkValidity: () => true, reportValidity: () => true,
    };
  },
  writable: true,
  configurable: true,
});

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

// Layout: element sizes and positions, scrolling and computed styles come from the browser's
// layout of the page. A read after the page changed lays it out again first.
class DOMRectReadOnly {
  constructor(x = 0, y = 0, width = 0, height = 0) {
    this.x = Number(x);
    this.y = Number(y);
    this.width = Number(width);
    this.height = Number(height);
  }
  get top() { return Math.min(this.y, this.y + this.height); }
  get left() { return Math.min(this.x, this.x + this.width); }
  get right() { return Math.max(this.x, this.x + this.width); }
  get bottom() { return Math.max(this.y, this.y + this.height); }
  toJSON() {
    const { x, y, width, height, top, left, right, bottom } = this;
    return { x, y, width, height, top, left, right, bottom };
  }
  static fromRect(r = {}) { return new this(r.x, r.y, r.width, r.height); }
}
class DOMRect extends DOMRectReadOnly {}
Object.assign(g, { DOMRect, DOMRectReadOnly });

const boxOf = (el, flush = true) => (isNode(el) && el.nodeType === 1 && el.isConnected ? V.layout_box(el, flush) : null);
const pageScroll = () => V.layout_scroll();
const viewportW = () => V.viewport()[0];
const viewportH = () => V.viewport()[1];
const isPageRoot = (el) => el === doc.documentElement || el === doc.body;
const clientRectOf = (el, flush = true) => {
  const b = boxOf(el, flush);
  if (!b) return new DOMRect(0, 0, 0, 0);
  return new DOMRect(b[0], b[4] ? b[1] : b[1] - pageScroll(), b[2], b[3]);
};
const nodeMethod = (name, fn) => Object.defineProperty(NodeProto, name, { value: fn, writable: true, configurable: true });
const scrollTarget = (a, b, base) => {
  if (a && typeof a === 'object') return a.top === undefined ? null : Number(a.top) + base;
  return b === undefined ? null : Number(b) + base;
};

nodeMethod('getBoundingClientRect', function () { return clientRectOf(this); });
nodeMethod('getClientRects', function () { return boxOf(this) ? [clientRectOf(this, false)] : []; });
nodeMethod('scrollIntoView', function (arg) {
  const b = boxOf(this);
  if (!b || b[4]) return;
  const options = arg && typeof arg === 'object' ? arg : { block: arg === false ? 'end' : 'start' };
  const h = viewportH();
  let y = b[1];
  if (options.block === 'center') {
    y = b[1] - (h - b[3]) / 2;
  } else if (options.block === 'end') {
    y = b[1] + b[3] - h;
  } else if (options.block === 'nearest') {
    const top = pageScroll();
    if (b[1] >= top && b[1] + b[3] <= top + h) return;
    y = b[1] < top ? b[1] : b[1] + b[3] - h;
  }
  V.layout_scroll(Math.max(0, Math.round(y)));
});
nodeMethod('scrollIntoViewIfNeeded', function () { this.scrollIntoView({ block: 'nearest' }); });
nodeMethod('scrollTo', function (a, b) {
  const y = scrollTarget(a, b, 0);
  if (y !== null && Number.isFinite(y)) this.scrollTop = y;
});
nodeMethod('scroll', function (a, b) { this.scrollTo(a, b); });
nodeMethod('scrollBy', function (a, b) {
  const y = scrollTarget(a, b, this.scrollTop);
  if (y !== null && Number.isFinite(y)) this.scrollTop = y;
});

define('offsetWidth', function () { const b = boxOf(this); return b ? b[2] : 0; });
define('offsetHeight', function () { const b = boxOf(this); return b ? b[3] : 0; });
define('offsetLeft', function () { const b = boxOf(this); return b ? b[0] : 0; });
define('offsetTop', function () { const b = boxOf(this); return b ? b[1] : 0; });
define('offsetParent', function () {
  if (isPageRoot(this)) return null;
  const b = boxOf(this, false);
  return b && !b[4] ? doc.body : null;
});
define('clientWidth', function () {
  if (this === doc.documentElement) return viewportW();
  const b = boxOf(this);
  return b ? Math.max(0, b[2] - b[6] - b[8]) : 0;
});
define('clientHeight', function () {
  if (this === doc.documentElement) return viewportH();
  const b = boxOf(this);
  return b ? Math.max(0, b[3] - b[5] - b[7]) : 0;
});
define('clientTop', function () { const b = boxOf(this); return b ? b[5] : 0; });
define('clientLeft', function () { const b = boxOf(this); return b ? b[8] : 0; });
define('scrollWidth', function () { return isPageRoot(this) ? viewportW() : this.clientWidth; });
define('scrollHeight', function () {
  if (isPageRoot(this)) return Math.max(viewportH(), V.layout_height());
  const s = V.layout_box_scroll(this);
  return this.clientHeight + (s ? s[1] : 0);
});
define('scrollTop', function () {
  if (isPageRoot(this)) return pageScroll();
  const s = isNode(this) && this.nodeType === 1 ? V.layout_box_scroll(this) : null;
  return s ? s[0] : 0;
}, function (v) {
  const y = Math.max(0, Math.round(Number(v) || 0));
  if (isPageRoot(this)) V.layout_scroll(y);
  else if (isNode(this) && this.nodeType === 1) V.layout_box_scroll(this, y);
});
define('scrollLeft', () => 0);

for (const name of ['scrollY', 'pageYOffset']) {
  Object.defineProperty(g, name, { get: pageScroll, set() {}, configurable: true, enumerable: true });
}
for (const name of ['scrollX', 'pageXOffset']) {
  Object.defineProperty(g, name, { get: () => 0, set() {}, configurable: true, enumerable: true });
}
g.scrollTo = g.scroll = (a, b) => {
  const y = scrollTarget(a, b, 0);
  if (y !== null && Number.isFinite(y)) V.layout_scroll(Math.max(0, Math.round(y)));
};
g.scrollBy = (a, b) => {
  const y = scrollTarget(a, b, pageScroll());
  if (y !== null && Number.isFinite(y)) V.layout_scroll(Math.max(0, Math.round(y)));
};

doc.elementFromPoint = (x, y) => V.layout_at(Number(x), Number(y));
doc.elementsFromPoint = (x, y) => {
  const out = [];
  for (let n = doc.elementFromPoint(x, y); n && n.nodeType === 1; n = n.parentNode) out.push(n);
  return out;
};
doc.caretRangeFromPoint = () => null;

const toKebab = (k) => (k.startsWith('--') ? k : k.replace(/[A-Z]/g, (c) => '-' + c.toLowerCase()));
const toCamel = (k) => k.replace(/-([a-z])/g, (_, c) => c.toUpperCase());
const readOnlyStyle = () => {
  throw new DOMException('These styles are computed, and therefore read-only.', 'NoModificationAllowedError');
};
g.getComputedStyle = (el, pseudo) => {
  if (!isNode(el) || el.nodeType !== 1) {
    throw new TypeError("Failed to execute 'getComputedStyle' on 'Window': parameter 1 is not of type 'Element'.");
  }
  const props = pseudo ? null : V.layout_style(el);
  const names = props ? Object.keys(props) : [];
  const inline = el.style;
  const value = (name) => {
    const k = toKebab(String(name));
    if (k.startsWith('--')) return V.layout_var(el, k);
    if (props && k in props) return props[k];
    if (!inline) return '';
    const v = typeof inline.getPropertyValue === 'function' ? inline.getPropertyValue(k) : inline[toCamel(k)];
    return v === undefined || v === null ? '' : String(v);
  };
  const decl = {
    getPropertyValue: value,
    getPropertyPriority: () => '',
    setProperty: readOnlyStyle,
    removeProperty: readOnlyStyle,
    item: (i) => names[i] || '',
    get length() { return names.length; },
    get cssText() { return names.map((n) => `${n}: ${props[n]};`).join(' '); },
    parentRule: null,
    [Symbol.iterator]() { return names[Symbol.iterator](); },
  };
  return new Proxy(decl, {
    get(target, prop) {
      if (typeof prop === 'symbol' || prop in target) return target[prop];
      if (/^\d+$/.test(prop)) return names[Number(prop)];
      return value(prop);
    },
    set() { return true; },
    has(target, prop) { return prop in target || (typeof prop === 'string' && !!props && toKebab(prop) in props); },
  });
};

// MutationObserver: every DOM change made through the page's API is recorded and delivered to the
// observers of the changed node (or of an ancestor, with subtree) in a microtask.
const moRegistry = new Map();
const moPending = new Set();
let moCount = 0;
let moScheduled = false;
const nodeList = (list) => {
  list.item = (i) => list[i] ?? null;
  return list;
};
class MutationObserver {
  constructor(callback) {
    if (typeof callback !== 'function') {
      throw new TypeError("Failed to construct 'MutationObserver': The callback provided as parameter 1 is not a function.");
    }
    this._callback = callback;
    this._records = [];
    this._nodes = [];
  }
  observe(target, options = {}) {
    if (!isNode(target)) throw new TypeError("Failed to execute 'observe' on 'MutationObserver': parameter 1 is not of type 'Node'.");
    const o = { ...options };
    if ((o.attributeOldValue || o.attributeFilter) && o.attributes === undefined) o.attributes = true;
    if (o.characterDataOldValue && o.characterData === undefined) o.characterData = true;
    if (!o.childList && !o.attributes && !o.characterData) {
      throw new TypeError("Failed to execute 'observe' on 'MutationObserver': The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
    }
    if (o.attributeFilter) o.attributeFilter = new Set([...o.attributeFilter].map((a) => String(a).toLowerCase()));
    let list = moRegistry.get(target);
    if (!list) {
      list = [];
      moRegistry.set(target, list);
    }
    const existing = list.find((r) => r.observer === this);
    if (existing) {
      existing.options = o;
    } else {
      list.push({ observer: this, options: o });
      this._nodes.push(target);
      moCount++;
    }
  }
  disconnect() {
    for (const n of this._nodes) {
      const list = moRegistry.get(n);
      if (!list) continue;
      const i = list.findIndex((r) => r.observer === this);
      if (i >= 0) {
        list.splice(i, 1);
        moCount--;
      }
      if (!list.length) moRegistry.delete(n);
    }
    this._nodes = [];
    this._records = [];
    moPending.delete(this);
  }
  takeRecords() {
    const records = this._records;
    this._records = [];
    return records;
  }
}
const moDeliver = () => {
  moScheduled = false;
  const observers = [...moPending];
  moPending.clear();
  for (const o of observers) {
    const records = o.takeRecords();
    if (!records.length) continue;
    try { o._callback.call(o, records, o); } catch (e) { report(e); }
  }
};
const moQueue = (target, type, extra) => {
  const chosen = new Map();
  for (let n = target; n; n = n.parentNode) {
    const list = moRegistry.get(n);
    if (!list) continue;
    for (const { observer, options } of list) {
      if (n !== target && !options.subtree) continue;
      if (type === 'attributes') {
        if (!options.attributes) continue;
        if (options.attributeFilter && !options.attributeFilter.has(extra.attributeName)) continue;
      } else if (type === 'characterData') {
        if (!options.characterData) continue;
      } else if (!options.childList) {
        continue;
      }
      if (chosen.has(observer)) continue;
      chosen.set(observer, type === 'attributes' ? !!options.attributeOldValue
                         : type === 'characterData' ? !!options.characterDataOldValue : false);
    }
  }
  for (const [observer, wantOld] of chosen) {
    observer._records.push({
      type,
      target,
      addedNodes: extra.addedNodes || nodeList([]),
      removedNodes: extra.removedNodes || nodeList([]),
      previousSibling: extra.previousSibling ?? null,
      nextSibling: extra.nextSibling ?? null,
      attributeName: extra.attributeName ?? null,
      attributeNamespace: null,
      oldValue: wantOld ? (extra.oldValue ?? null) : null,
    });
    moPending.add(observer);
  }
  if (moPending.size && !moScheduled) {
    moScheduled = true;
    queueMicrotask(moDeliver);
  }
};
const moChildList = (parent, added, removed, previous, next) => {
  if (!added.length && !removed.length) return;
  moQueue(parent, 'childList', {
    addedNodes: nodeList(added), removedNodes: nodeList(removed), previousSibling: previous, nextSibling: next,
  });
};
const moLeave = (child) => {
  const parent = isNode(child) && child.nodeType !== 11 ? child.parentNode : null;
  return parent ? { parent, previous: child.previousSibling, next: child.nextSibling } : null;
};
const moLeft = (child, left) => {
  if (left && child.parentNode !== left.parent) moChildList(left.parent, [], [child], left.previous, left.next);
};
const moOwnChildren = (el) => {
  const root = shadowRoots.get(el);
  return [...el.childNodes].filter((n) => n !== root);
};
wrapNode('appendChild', (native) => function (child) {
  if (!moCount || !isNode(child)) return native.call(this, child);
  const nodes = child.nodeType === 11 ? [...child.childNodes] : [child];
  const left = moLeave(child);
  const previous = this.lastChild === child ? child.previousSibling : this.lastChild;
  const r = native.call(this, child);
  moLeft(child, left);
  moChildList(this, nodes, [], previous, null);
  return r;
});
wrapNode('insertBefore', (native) => function (child, ref) {
  if (!moCount || !isNode(child)) return native.call(this, child, ref);
  const nodes = child.nodeType === 11 ? [...child.childNodes] : [child];
  const left = moLeave(child);
  let previous = ref ? ref.previousSibling : this.lastChild;
  if (previous === child) previous = child.previousSibling;
  const r = native.call(this, child, ref);
  moLeft(child, left);
  moChildList(this, nodes, [], previous, ref ?? null);
  return r;
});
wrapNode('replaceChild', (native) => function (child, old) {
  if (!moCount || !isNode(child) || !isNode(old)) return native.call(this, child, old);
  const nodes = child.nodeType === 11 ? [...child.childNodes] : [child];
  const left = moLeave(child);
  const previous = old.previousSibling;
  const next = old.nextSibling;
  const r = native.call(this, child, old);
  moLeft(child, left);
  moChildList(this, nodes, [old], previous === child ? null : previous, next === child ? null : next);
  return r;
});
wrapNode('removeChild', (native) => function (child) {
  if (!moCount || !isNode(child)) return native.call(this, child);
  const previous = child.previousSibling;
  const next = child.nextSibling;
  const r = native.call(this, child);
  moChildList(this, [], [child], previous, next);
  return r;
});
wrapNode('remove', (native) => function () {
  const parent = moCount ? this.parentNode : null;
  if (!parent) return native.call(this);
  const previous = this.previousSibling;
  const next = this.nextSibling;
  native.call(this);
  moChildList(parent, [], [this], previous, next);
});
wrapNode('setAttribute', (native) => function (name, value) {
  if (!moCount || !isNode(this)) return native.call(this, name, value);
  const n = String(name).toLowerCase();
  const old = this.getAttribute(n);
  native.call(this, name, value);
  moQueue(this, 'attributes', { attributeName: n, oldValue: old });
});
wrapNode('removeAttribute', (native) => function (name) {
  if (!moCount || !isNode(this)) return native.call(this, name);
  const n = String(name).toLowerCase();
  const old = this.getAttribute(n);
  native.call(this, name);
  if (old !== null) moQueue(this, 'attributes', { attributeName: n, oldValue: old });
});
for (const prop of ['innerHTML', 'textContent']) {
  const d = Object.getOwnPropertyDescriptor(NodeProto, prop);
  if (!d || !d.set) continue;
  Object.defineProperty(NodeProto, prop, {
    get: d.get,
    set(v) {
      if (!moCount || !isNode(this)) return d.set.call(this, v);
      if (this.nodeType === 3 || this.nodeType === 8) {
        const old = this.data;
        d.set.call(this, v);
        moQueue(this, 'characterData', { oldValue: old });
        return;
      }
      const removed = moOwnChildren(this);
      d.set.call(this, v);
      moChildList(this, moOwnChildren(this), removed, null, null);
    },
    configurable: true,
    enumerable: true,
  });
}
for (const prop of ['data', 'nodeValue']) {
  const d = Object.getOwnPropertyDescriptor(NodeProto, prop);
  if (!d || !d.set) continue;
  Object.defineProperty(NodeProto, prop, {
    get: d.get,
    set(v) {
      if (!moCount || !isNode(this) || (this.nodeType !== 3 && this.nodeType !== 8)) return d.set.call(this, v);
      const old = this.data;
      d.set.call(this, v);
      moQueue(this, 'characterData', { oldValue: old });
    },
    configurable: true,
    enumerable: d.enumerable,
  });
}

// ResizeObserver and IntersectionObserver: checked every 100 ms against the latest layout, and
// only recomputed when the layout, the scroll position or the window size changed.
const resizeObservers = new Set();
const intersectionObservers = new Set();
let observerTimer = 0;
let observerStamp = '';
const observerTick = () => {
  observerTimer = 0;
  if (!resizeObservers.size && !intersectionObservers.size) return;
  const stamp = V.layout_gen() + ':' + pageScroll() + ':' + V.viewport().join('x');
  const changed = stamp !== observerStamp;
  observerStamp = stamp;
  for (const o of [...resizeObservers]) o._check(changed);
  for (const o of [...intersectionObservers]) o._check(changed);
  if ((resizeObservers.size || intersectionObservers.size) && !observerTimer) {
    observerTimer = addTimer(observerTick, 100, [], false);
  }
};
const wakeObservers = () => {
  if (observerTimer) g.clearTimeout(observerTimer);
  observerTimer = addTimer(observerTick, 0, [], false);
};
class ResizeObserver {
  constructor(callback) {
    if (typeof callback !== 'function') {
      throw new TypeError("Failed to construct 'ResizeObserver': The callback provided as parameter 1 is not a function.");
    }
    this._callback = callback;
    this._targets = new Map();
    this._fresh = false;
  }
  observe(target) {
    if (!isNode(target)) throw new TypeError("Failed to execute 'observe' on 'ResizeObserver': parameter 1 is not of type 'Element'.");
    if (!this._targets.has(target)) this._targets.set(target, null);
    resizeObservers.add(this);
    this._fresh = true;
    wakeObservers();
  }
  unobserve(target) {
    this._targets.delete(target);
    if (!this._targets.size) resizeObservers.delete(this);
  }
  disconnect() {
    this._targets.clear();
    resizeObservers.delete(this);
  }
  _check(changed) {
    if (!changed && !this._fresh) return;
    this._fresh = false;
    const entries = [];
    for (const [target, last] of this._targets) {
      const b = boxOf(target, false);
      const bw = b ? b[2] : 0;
      const bh = b ? b[3] : 0;
      const w = b ? Math.max(0, bw - b[6] - b[8] - b[10] - b[12]) : 0;
      const h = b ? Math.max(0, bh - b[5] - b[7] - b[9] - b[11]) : 0;
      const key = `${w}x${h}/${bw}x${bh}`;
      if (last === key) continue;
      this._targets.set(target, key);
      const size = (inlineSize, blockSize) => [{ inlineSize, blockSize }];
      entries.push({
        target,
        contentRect: new DOMRectReadOnly(0, 0, w, h),
        contentBoxSize: size(w, h),
        borderBoxSize: size(bw, bh),
        devicePixelContentBoxSize: size(w, h),
      });
    }
    if (!entries.length) return;
    try { this._callback.call(this, entries, this); } catch (e) { report(e); }
  }
}
const parseRootMargin = (text) => {
  const parts = String(text || '0px').trim().split(/\s+/).slice(0, 4);
  const px = (p, base) => (String(p).endsWith('%') ? (parseFloat(p) || 0) * base / 100 : parseFloat(p) || 0);
  const [t, r = t, b = t, l = r] = parts;
  return [px(t, viewportH()), px(r, viewportW()), px(b, viewportH()), px(l, viewportW())];
};
class IntersectionObserver {
  constructor(callback, options = {}) {
    if (typeof callback !== 'function') {
      throw new TypeError("Failed to construct 'IntersectionObserver': The callback provided as parameter 1 is not a function.");
    }
    options = options || {};
    this._callback = callback;
    this.root = options.root ?? null;
    this.rootMargin = options.rootMargin ?? '0px';
    const t = options.threshold ?? 0;
    this.thresholds = (Array.isArray(t) ? t : [t]).map(Number).sort((a, b) => a - b);
    this.scrollMargin = '0px';
    this.delay = 0;
    this.trackVisibility = false;
    this._targets = new Map();
    this._fresh = false;
  }
  observe(target) {
    if (!isNode(target)) throw new TypeError("Failed to execute 'observe' on 'IntersectionObserver': parameter 1 is not of type 'Element'.");
    if (!this._targets.has(target)) this._targets.set(target, null);
    intersectionObservers.add(this);
    this._fresh = true;
    wakeObservers();
  }
  unobserve(target) {
    this._targets.delete(target);
    if (!this._targets.size) intersectionObservers.delete(this);
  }
  disconnect() {
    this._targets.clear();
    intersectionObservers.delete(this);
  }
  takeRecords() { return []; }
  _check(changed) {
    if (!changed && !this._fresh) return;
    this._fresh = false;
    const root = isNode(this.root) && this.root.nodeType === 1 ? clientRectOf(this.root, false)
                                                                : new DOMRect(0, 0, viewportW(), viewportH());
    const [mt, mr, mb, ml] = parseRootMargin(this.rootMargin);
    const rl = root.left - ml;
    const rt = root.top - mt;
    const rr = root.right + mr;
    const rb = root.bottom + mb;
    const time = g.performance.now();
    const entries = [];
    for (const [target, last] of this._targets) {
      const box = boxOf(target, false);
      const r = box ? new DOMRectReadOnly(box[0], box[4] ? box[1] : box[1] - pageScroll(), box[2], box[3])
                    : new DOMRectReadOnly(0, 0, 0, 0);
      const il = Math.max(r.left, rl);
      const it = Math.max(r.top, rt);
      const ir = Math.min(r.right, rr);
      const ib = Math.min(r.bottom, rb);
      const intersecting = !!box && ir >= il && ib >= it;
      const area = r.width * r.height;
      const ratio = !intersecting ? 0 : area > 0 ? ((ir - il) * (ib - it)) / area : 1;
      const state = intersecting ? this.thresholds.filter((x) => ratio >= x).length : -1;
      if (last === state) continue;
      this._targets.set(target, state);
      entries.push({
        time,
        target,
        rootBounds: new DOMRectReadOnly(rl, rt, rr - rl, rb - rt),
        boundingClientRect: r,
        intersectionRect: intersecting ? new DOMRectReadOnly(il, it, ir - il, ib - it) : new DOMRectReadOnly(0, 0, 0, 0),
        isIntersecting: intersecting,
        intersectionRatio: ratio,
        isVisible: false,
      });
    }
    if (!entries.length) return;
    try { this._callback.call(this, entries, this); } catch (e) { report(e); }
  }
}
Object.assign(g, { MutationObserver, ResizeObserver, IntersectionObserver });
// Web Workers: each one runs on its own thread in its own engine (src/js/worker.cpp). Messages
// are packed by __vasco_codec, and the page collects the worker's replies every 15 ms.
{
  const codec = g.__vasco_codec;
  class MessageEvent extends Event {
    constructor(type, init = {}) {
      super(type, init);
      this.data = init.data;
      this.origin = String(init.origin ?? '');
      this.lastEventId = String(init.lastEventId ?? '');
      this.source = init.source ?? null;
      this.ports = init.ports ? [...init.ports] : [];
    }
  }
  class ErrorEvent extends Event {
    constructor(type, init = {}) {
      super(type, init);
      this.message = String(init.message ?? '');
      this.filename = String(init.filename ?? '');
      this.lineno = init.lineno ?? 0;
      this.colno = init.colno ?? 0;
      this.error = init.error ?? null;
    }
  }
  g.MessageEvent = MessageEvent;
  g.ErrorEvent = ErrorEvent;

  const workers = new Map();
  let pollTimer = 0;
  const poll = () => {
    for (const [id, kind, data] of V.worker('poll')) {
      const w = workers.get(id);
      if (kind === 'log') {
        const cut = data.indexOf('\n');
        V.log(data.slice(0, cut), '[worker] ' + data.slice(cut + 1));
        continue;
      }
      if (!w) continue;
      if (kind === 'message') {
        let value;
        try { value = codec.unpack(data); } catch (e) {
          dispatch(w, new MessageEvent('messageerror'));
          continue;
        }
        dispatch(w, new MessageEvent('message', { data: value }));
      } else if (kind === 'error') {
        const first = data.split('\n')[0];
        const event = new ErrorEvent('error', { cancelable: true, message: first, filename: w._url });
        dispatch(w, event);
        if (!event.defaultPrevented) V.log('error', 'Uncaught (in worker ' + w._url + ') ' + data);
      } else if (kind === 'closed') {
        workers.delete(id);
      }
    }
    if (!workers.size && pollTimer) { g.clearInterval(pollTimer); pollTimer = 0; }
  };
  const dataUrlText = (href) => {
    const comma = href.indexOf(',');
    const meta = href.slice(5, comma);
    const body = href.slice(comma + 1);
    return /;base64$/i.test(meta) ? fromUtf8(codec.fromB64(decodeURIComponent(body))) : decodeURIComponent(body);
  };
  class Worker {
    constructor(url, options = {}) {
      if (!new.target) throw new TypeError("Failed to construct 'Worker': Please use the 'new' operator.");
      const raw = String(url);
      const href = /^(blob|data):/i.test(raw) ? raw : new g.URL(raw, doc.baseURI || location.href).href;
      let source = '';
      if (href.startsWith('blob:')) {
        const blob = objectUrls.get(href);
        if (!(blob instanceof Blob)) throw new g.DOMException("Failed to construct 'Worker': the blob URL is not valid.", 'SecurityError');
        source = fromUtf8(blob._bytes);
      } else if (href.startsWith('data:')) {
        source = dataUrlText(href);
      } else if (new g.URL(href).origin !== location.origin) {
        throw new g.DOMException("Failed to construct 'Worker': Script at '" + href + "' cannot be accessed from origin '" +
                                 location.origin + "'.", 'SecurityError');
      }
      const base = href.startsWith('blob:') || href.startsWith('data:') ? location.href : href;
      Object.defineProperty(this, '_url', { value: href });
      Object.defineProperty(this, '_id', {
        value: V.worker('start', base, source, options && options.type === 'module' ? 'module' : 'classic',
                        String((options && options.name) || '')),
      });
      this.onmessage = null;
      this.onerror = null;
      this.onmessageerror = null;
      workers.set(this._id, this);
      if (!pollTimer) pollTimer = g.setInterval(poll, 15);
    }
    postMessage(message) {
      if (workers.has(this._id)) V.worker('post', this._id, codec.pack(message));
    }
    terminate() {
      V.worker('stop', this._id);
      workers.delete(this._id);
    }
  }
  Object.assign(Worker.prototype, eventTargetMethods);
  g.Worker = Worker;

  class MessagePort {
    constructor() { this._other = null; this._open = false; this._queue = []; this.onmessage = null; }
    postMessage(message) {
      const other = this._other;
      if (!other) return;
      const data = codec.unpack(codec.pack(message));
      g.setTimeout(() => {
        if (other._open || other.onmessage) dispatch(other, new MessageEvent('message', { data }));
        else other._queue.push(data);
      }, 0);
    }
    start() {
      this._open = true;
      for (const data of this._queue.splice(0)) dispatch(this, new MessageEvent('message', { data }));
    }
    close() { if (this._other) this._other._other = null; this._other = null; }
  }
  Object.assign(MessagePort.prototype, eventTargetMethods);
  class MessageChannel {
    constructor() {
      this.port1 = new MessagePort();
      this.port2 = new MessagePort();
      this.port1._other = this.port2;
      this.port2._other = this.port1;
    }
  }
  g.MessagePort = MessagePort;
  g.MessageChannel = MessageChannel;

  g.postMessage = (message, targetOrigin = '*') => {
    const data = codec.unpack(codec.pack(message));
    g.setTimeout(() => dispatch(g, new MessageEvent('message', { data, origin: location.origin, source: g })), 0);
  };
  const channels = new Map();
  class BroadcastChannel {
    constructor(name) {
      this.name = String(name);
      this.onmessage = null;
      if (!channels.has(this.name)) channels.set(this.name, new Set());
      channels.get(this.name).add(this);
    }
    postMessage(message) {
      const packed = codec.pack(message);
      for (const other of channels.get(this.name) || []) {
        if (other === this) continue;
        g.setTimeout(() => dispatch(other, new MessageEvent('message', { data: codec.unpack(packed) })), 0);
      }
    }
    close() { const set = channels.get(this.name); if (set) set.delete(this); }
  }
  Object.assign(BroadcastChannel.prototype, eventTargetMethods);
  g.BroadcastChannel = BroadcastChannel;
}
// <canvas> 2D: the drawing happens in C++ (src/ui/canvas.cpp); this is the script-facing API.
{
  const isCanvas = (n) => isNode(n) && n.localName === 'canvas';
  const isImg = (n) => isNode(n) && n.localName === 'img';
  const sizeOf = (el, name, fallback) => {
    const v = parseInt(el.getAttribute(name), 10);
    return Number.isFinite(v) && v >= 0 ? v : fallback;
  };
  for (const [name, fallback] of [['width', 300], ['height', 150]]) {
    const d = Object.getOwnPropertyDescriptor(NodeProto, name);
    Object.defineProperty(NodeProto, name, {
      get() {
        if (isCanvas(this)) return sizeOf(this, name, fallback);
        if (isImg(this) && !this.hasAttribute(name)) {
          const s = V.canvas('imageSize', this);
          return s ? s[name === 'width' ? 0 : 1] : 0;
        }
        return d.get.call(this);
      },
      set(v) {
        if (isCanvas(this)) {
          const n = Math.max(0, Math.floor(Number(v)) || 0);
          this.setAttribute(name, String(n));
          V.canvas('size', this, sizeOf(this, 'width', 300), sizeOf(this, 'height', 150));
          const ctx = contexts.get(this);
          if (ctx) ctx._resetState();
          return;
        }
        d.set.call(this, v);
      },
      configurable: true,
      enumerable: true,
    });
  }
  const srcDesc = Object.getOwnPropertyDescriptor(NodeProto, 'src');
  Object.defineProperty(NodeProto, 'src', {
    get() { return srcDesc.get.call(this); },
    set(v) {
      srcDesc.set.call(this, v);
      if (isImg(this) && !this.isConnected) V.canvas('loadImage', this);
    },
    configurable: true,
    enumerable: true,
  });
  define('naturalWidth', function () {
    if (!isImg(this)) return undefined;
    const s = V.canvas('imageSize', this);
    return s ? s[0] : 0;
  });
  define('naturalHeight', function () {
    if (!isImg(this)) return undefined;
    const s = V.canvas('imageSize', this);
    return s ? s[1] : 0;
  });
  define('complete', function () {
    if (!isImg(this)) return undefined;
    return !this.getAttribute('src') || !!V.canvas('imageSize', this);
  });
  Object.defineProperty(NodeProto, 'decode', {
    value() {
      return new Promise((resolve, reject) => {
        if (!isImg(this) || this.complete) { resolve(); return; }
        this.addEventListener('load', () => resolve(), { once: true });
        this.addEventListener('error', () => reject(new g.DOMException('The image could not be decoded.', 'EncodingError')), { once: true });
      });
    },
    writable: true,
    configurable: true,
  });

  class ImageData {
    constructor(a, b, c) {
      if (a instanceof Uint8ClampedArray) {
        const w = b >>> 0;
        const h = c === undefined ? a.length / 4 / w : c >>> 0;
        if (!w || a.length !== w * h * 4) throw new g.DOMException('The input data has an invalid length.', 'IndexSizeError');
        this.data = a;
        this.width = w;
        this.height = h;
      } else {
        const w = a >>> 0, h = b >>> 0;
        if (!w || !h) throw new g.DOMException('The source width is 0.', 'IndexSizeError');
        this.width = w;
        this.height = h;
        this.data = new Uint8ClampedArray(w * h * 4);
      }
      this.colorSpace = 'srgb';
    }
  }
  g.ImageData = ImageData;

  class CanvasGradient {
    constructor(spec) { this._spec = spec; this._stops = []; this._v = 0; }
    addColorStop(offset, color) {
      const o = Number(offset);
      if (!(o >= 0 && o <= 1)) throw new g.DOMException('The provided value is outside the range [0, 1].', 'IndexSizeError');
      this._stops.push(o, String(color));
      this._v++;
    }
    _list() { return [...this._spec, ...this._stops]; }
  }
  class CanvasPattern { setTransform() {} }
  g.CanvasGradient = CanvasGradient;
  g.CanvasPattern = CanvasPattern;

  class Path2D {
    constructor(init) {
      this._ops = [];
      if (init instanceof Path2D) this._ops = init._ops.slice();
      else if (typeof init === 'string') this._svg(init);
    }
    addPath(p) { if (p instanceof Path2D) this._ops.push(...p._ops); }
    _svg(d) {
      const tokens = String(d).match(/[a-zA-Z]|-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?/g) || [];
      let i = 0, cmd = '', x = 0, y = 0, sx = 0, sy = 0, cx = 0, cy = 0, prev = '';
      const n = () => parseFloat(tokens[i++]);
      while (i < tokens.length) {
        if (/[a-zA-Z]/.test(tokens[i])) cmd = tokens[i++];
        const rel = cmd === cmd.toLowerCase();
        const C = cmd.toUpperCase();
        const ox = rel ? x : 0, oy = rel ? y : 0;
        if (C === 'M') { x = ox + n(); y = oy + n(); sx = x; sy = y; this.moveTo(x, y); cmd = rel ? 'l' : 'L'; }
        else if (C === 'L') { x = ox + n(); y = oy + n(); this.lineTo(x, y); }
        else if (C === 'H') { x = ox + n(); this.lineTo(x, y); }
        else if (C === 'V') { y = oy + n(); this.lineTo(x, y); }
        else if (C === 'C') { const a = ox + n(), b = oy + n(); cx = ox + n(); cy = oy + n(); x = ox + n(); y = oy + n(); this.bezierCurveTo(a, b, cx, cy, x, y); }
        else if (C === 'S') {
          const a = /[CS]/.test(prev) ? 2 * x - cx : x, b = /[CS]/.test(prev) ? 2 * y - cy : y;
          cx = ox + n(); cy = oy + n(); x = ox + n(); y = oy + n(); this.bezierCurveTo(a, b, cx, cy, x, y);
        }
        else if (C === 'Q') { cx = ox + n(); cy = oy + n(); x = ox + n(); y = oy + n(); this.quadraticCurveTo(cx, cy, x, y); }
        else if (C === 'T') {
          cx = /[QT]/.test(prev) ? 2 * x - cx : x; cy = /[QT]/.test(prev) ? 2 * y - cy : y;
          x = ox + n(); y = oy + n(); this.quadraticCurveTo(cx, cy, x, y);
        }
        else if (C === 'A') {
          const rx = Math.abs(n()), ry = Math.abs(n()), rot = n() * Math.PI / 180, large = n(), sweep = n();
          const ex = ox + n(), ey = oy + n();
          this._arcSvg(x, y, rx, ry, rot, large, sweep, ex, ey);
          x = ex; y = ey;
        }
        else if (C === 'Z') { this.closePath(); x = sx; y = sy; }
        else { i++; }
        prev = C;
      }
    }
    _arcSvg(x1, y1, rx, ry, phi, large, sweep, x2, y2) {
      if (!rx || !ry) { this.lineTo(x2, y2); return; }
      const cos = Math.cos(phi), sin = Math.sin(phi);
      const dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
      const x1p = cos * dx + sin * dy, y1p = -sin * dx + cos * dy;
      const lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
      if (lambda > 1) { rx *= Math.sqrt(lambda); ry *= Math.sqrt(lambda); }
      const sign = large === sweep ? -1 : 1;
      const num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
      const coef = sign * Math.sqrt(Math.max(0, num / (rx * rx * y1p * y1p + ry * ry * x1p * x1p)));
      const cxp = coef * (rx * y1p) / ry, cyp = coef * -(ry * x1p) / rx;
      const cx = cos * cxp - sin * cyp + (x1 + x2) / 2, cy = sin * cxp + cos * cyp + (y1 + y2) / 2;
      const ang = (ux, uy, vx, vy) => Math.atan2(ux * vy - uy * vx, ux * vx + uy * vy);
      const a1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
      let da = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
      if (!sweep && da > 0) da -= 2 * Math.PI;
      if (sweep && da < 0) da += 2 * Math.PI;
      this.ellipse(cx, cy, rx, ry, phi, a1, a1 + da, !sweep);
    }
  }
  for (const name of ['moveTo', 'lineTo', 'quadraticCurveTo', 'bezierCurveTo', 'arc', 'arcTo', 'ellipse', 'rect',
                      'roundRect', 'closePath']) {
    Path2D.prototype[name] = function (...args) { this._ops.push([name, args]); };
  }
  g.Path2D = Path2D;

  const radiusOf = (r) => {
    if (Array.isArray(r)) r = r[0];
    if (r && typeof r === 'object') r = r.x || 0;
    return Number(r) || 0;
  };
  const styleProps = { fillStyle: '#000000', strokeStyle: '#000000' };
  const simple = {
    lineWidth: 1, miterLimit: 10, globalAlpha: 1, lineDashOffset: 0, shadowBlur: 0, shadowOffsetX: 0, shadowOffsetY: 0,
  };
  const named = {
    lineCap: 'butt', lineJoin: 'miter', globalCompositeOperation: 'source-over', textAlign: 'start',
    textBaseline: 'alphabetic', font: '10px sans-serif', shadowColor: 'rgba(0, 0, 0, 0)',
  };
  const nativeName = { globalCompositeOperation: 'composite' };
  const normalizeColor = (c) => {
    const m = /^#([0-9a-f]{6})$/i.exec(c);
    return m ? '#' + m[1].toLowerCase() : c;
  };

  class CanvasRenderingContext2D {
    constructor(canvas) {
      Object.defineProperty(this, 'canvas', { value: canvas, enumerable: true });
      this._stack = [];
      this._resetState();
    }
    _resetState() {
      this._s = Object.assign({}, styleProps, simple, named, { dash: [], smoothing: true, sentFill: null, sentStroke: null });
      this._stack = [];
    }
    _call(op, ...args) { return V.canvas(op, this.canvas, ...args); }
    _paint(which) {
      const v = this._s[which];
      if (v instanceof CanvasGradient) {
        const key = which === 'fillStyle' ? 'sentFill' : 'sentStroke';
        if (this._s[key] !== v || this._s[key + 'V'] !== v._v) {
          this._call(which === 'fillStyle' ? 'fillGradient' : 'strokeGradient', v._list());
          this._s[key] = v;
          this._s[key + 'V'] = v._v;
        }
      }
    }
    save() { this._stack.push(Object.assign({}, this._s, { dash: this._s.dash.slice() })); this._call('save'); }
    restore() { if (this._stack.length) this._s = this._stack.pop(); this._call('restore'); }
    reset() { this._resetState(); this._call('reset'); }
    scale(x, y) { this._call('transform', x, 0, 0, y, 0, 0); }
    rotate(a) { const c = Math.cos(a), s = Math.sin(a); this._call('transform', c, s, -s, c, 0, 0); }
    translate(x, y) { this._call('transform', 1, 0, 0, 1, x, y); }
    transform(a, b, c, d, e, f) { this._call('transform', a, b, c, d, e, f); }
    setTransform(a, b, c, d, e, f) {
      if (a && typeof a === 'object') {
        const m = a;
        this._call('setTransform', m.a ?? m.m11 ?? 1, m.b ?? m.m12 ?? 0, m.c ?? m.m21 ?? 0, m.d ?? m.m22 ?? 1, m.e ?? m.m41 ?? 0, m.f ?? m.m42 ?? 0);
      } else if (a === undefined) {
        this._call('setTransform', 1, 0, 0, 1, 0, 0);
      } else {
        this._call('setTransform', a, b, c, d, e, f);
      }
    }
    resetTransform() { this._call('setTransform', 1, 0, 0, 1, 0, 0); }
    getTransform() {
      const [a, b, c, d, e, f] = this._call('getTransform');
      const M = g.DOMMatrix;
      return typeof M === 'function' ? new M([a, b, c, d, e, f]) : { a, b, c, d, e, f, is2D: true, isIdentity: a === 1 && !b && !c && d === 1 && !e && !f };
    }
    beginPath() { this._call('beginPath'); }
    closePath() { this._call('closePath'); }
    moveTo(x, y) { this._call('moveTo', x, y); }
    lineTo(x, y) { this._call('lineTo', x, y); }
    quadraticCurveTo(a, b, x, y) { this._call('quadraticCurveTo', a, b, x, y); }
    bezierCurveTo(a, b, c, d, x, y) { this._call('bezierCurveTo', a, b, c, d, x, y); }
    arc(x, y, r, s, e, ccw) {
      if (r < 0) throw new g.DOMException('The radius provided is negative.', 'IndexSizeError');
      this._call('arc', x, y, r, s, e, !!ccw);
    }
    arcTo(x1, y1, x2, y2, r) { this._call('arcTo', x1, y1, x2, y2, r); }
    ellipse(x, y, rx, ry, rot, s, e, ccw) { this._call('ellipse', x, y, rx, ry, rot, s, e, !!ccw); }
    rect(x, y, w, h) { this._call('rect', x, y, w, h); }
    roundRect(x, y, w, h, r) { this._call('roundRect', x, y, w, h, radiusOf(r)); }
    _usePath(path) {
      this._call('beginPath');
      for (const [name, args] of path._ops) {
        if (name === 'roundRect') this._call(name, args[0], args[1], args[2], args[3], radiusOf(args[4]));
        else this._call(name, ...args);
      }
    }
    _withPath(path, fn) {
      if (!(path instanceof Path2D)) return fn();
      this._call('save');
      this._usePath(path);
      const r = fn();
      this._call('restore');
      return r;
    }
    fill(a, b) {
      this._paint('fillStyle');
      const path = a instanceof Path2D ? a : null;
      const rule = (path ? b : a) === 'evenodd';
      if (!path) { this._call('fill', rule); return; }
      this._call('save');
      this._usePath(path);
      this._call('restore');
      this._call('fill', rule);
    }
    stroke(path) {
      this._paint('strokeStyle');
      if (path instanceof Path2D) this._usePath(path);
      this._call('stroke');
    }
    clip(a, b) {
      const path = a instanceof Path2D ? a : null;
      if (path) this._usePath(path);
      this._call('clip', (path ? b : a) === 'evenodd');
    }
    isPointInPath(a, b, c, d) {
      if (a instanceof Path2D) { this._usePath(a); return this._call('isPointInPath', b, c, d === 'evenodd'); }
      return this._call('isPointInPath', a, b, c === 'evenodd');
    }
    isPointInStroke() { return false; }
    fillRect(x, y, w, h) { this._paint('fillStyle'); this._call('fillRect', x, y, w, h); }
    strokeRect(x, y, w, h) { this._paint('strokeStyle'); this._call('strokeRect', x, y, w, h); }
    clearRect(x, y, w, h) { this._call('clearRect', x, y, w, h); }
    fillText(t, x, y, max) { this._paint('fillStyle'); this._call('fillText', String(t), x, y, max); }
    strokeText(t, x, y, max) { this._paint('strokeStyle'); this._call('strokeText', String(t), x, y, max); }
    measureText(t) {
      const [width, ascent, descent] = this._call('measureText', String(t));
      const left = this._s.textAlign === 'center' ? width / 2 : (this._s.textAlign === 'right' || this._s.textAlign === 'end') ? width : 0;
      return {
        width, actualBoundingBoxLeft: left, actualBoundingBoxRight: width - left,
        actualBoundingBoxAscent: ascent, actualBoundingBoxDescent: descent,
        fontBoundingBoxAscent: ascent, fontBoundingBoxDescent: descent,
        emHeightAscent: ascent, emHeightDescent: descent, alphabeticBaseline: 0, hangingBaseline: ascent * 0.8, ideographicBaseline: -descent,
      };
    }
    setLineDash(list) {
      const l = [...(list || [])].map(Number);
      if (l.some((v) => !Number.isFinite(v) || v < 0)) return;
      this._s.dash = l.length % 2 ? l.concat(l) : l;
      this._call('lineDash', this._s.dash);
    }
    getLineDash() { return this._s.dash.slice(); }
    createLinearGradient(x0, y0, x1, y1) { return new CanvasGradient([0, x0, y0, 0, x1, y1, 0]); }
    createRadialGradient(x0, y0, r0, x1, y1, r1) {
      if (r0 < 0 || r1 < 0) throw new g.DOMException('The radius provided is negative.', 'IndexSizeError');
      return new CanvasGradient([1, x0, y0, r0, x1, y1, r1]);
    }
    createConicGradient(angle, x, y) { return new CanvasGradient([1, x, y, 0, x, y, 1e6]); }
    createPattern() { return new CanvasPattern(); }
    createImageData(a, b) {
      if (a instanceof ImageData) return new ImageData(a.width, a.height);
      return new ImageData(Math.abs(a | 0), Math.abs(b | 0));
    }
    getImageData(x, y, w, h) {
      if (!w || !h) throw new g.DOMException('The source width is 0.', 'IndexSizeError');
      if (w < 0) { x += w; w = -w; }
      if (h < 0) { y += h; h = -h; }
      w = Math.ceil(w); h = Math.ceil(h);
      const buf = this._call('getImageData', x, y, w, h);
      return new ImageData(new Uint8ClampedArray(buf), w, h);
    }
    putImageData(img, dx, dy, x = 0, y = 0, w, h) {
      const d = img.data;
      this._call('putImageData', new Uint8Array(d.buffer, d.byteOffset, d.byteLength), img.width, img.height, dx | 0, dy | 0,
                 x | 0, y | 0, w === undefined ? img.width : w | 0, h === undefined ? img.height : h | 0);
    }
    drawImage(image, ...a) {
      let src = image;
      if (src && src._source) src = src._source;
      if (!isNode(src) || (src.localName !== 'img' && src.localName !== 'canvas')) return;
      if (a.length === 2) this._call('drawImage', src, 0, 0, undefined, undefined, a[0], a[1]);
      else if (a.length === 4) this._call('drawImage', src, 0, 0, undefined, undefined, a[0], a[1], a[2], a[3]);
      else if (a.length >= 8) this._call('drawImage', src, ...a.slice(0, 8));
    }
    get imageSmoothingEnabled() { return this._s.smoothing; }
    set imageSmoothingEnabled(v) { this._s.smoothing = !!v; this._call('smoothing', !!v); }
    get imageSmoothingQuality() { return 'low'; }
    set imageSmoothingQuality(v) {}
    get filter() { return 'none'; }
    set filter(v) {}
    get direction() { return 'ltr'; }
    set direction(v) {}
    get letterSpacing() { return '0px'; }
    set letterSpacing(v) {}
    getContextAttributes() { return { alpha: true, desynchronized: false, colorSpace: 'srgb', willReadFrequently: false }; }
    isContextLost() { return false; }
    drawFocusIfNeeded() {}
  }
  for (const prop of Object.keys(styleProps)) {
    Object.defineProperty(CanvasRenderingContext2D.prototype, prop, {
      get() { return this._s[prop]; },
      set(v) {
        if (v instanceof CanvasGradient) { this._s[prop] = v; this._s[prop === 'fillStyle' ? 'sentFill' : 'sentStroke'] = null; return; }
        if (v instanceof CanvasPattern) return;
        const s = String(v);
        if (this._call(prop, s)) this._s[prop] = normalizeColor(s.trim());
      },
      configurable: true,
    });
  }
  for (const prop of Object.keys(simple)) {
    Object.defineProperty(CanvasRenderingContext2D.prototype, prop, {
      get() { return this._s[prop]; },
      set(v) {
        const n = Number(v);
        if (!Number.isFinite(n)) return;
        if ((prop === 'lineWidth' || prop === 'miterLimit') && n <= 0) return;
        if (prop === 'globalAlpha' && (n < 0 || n > 1)) return;
        if (prop === 'shadowBlur' && n < 0) return;
        this._s[prop] = n;
        this._call(prop, n);
      },
      configurable: true,
    });
  }
  for (const prop of Object.keys(named)) {
    Object.defineProperty(CanvasRenderingContext2D.prototype, prop, {
      get() { return this._s[prop]; },
      set(v) {
        const s = String(v);
        if (this._call(nativeName[prop] || prop, s)) this._s[prop] = s;
      },
      configurable: true,
    });
  }
  g.CanvasRenderingContext2D = CanvasRenderingContext2D;

  const contexts = new WeakMap();
  Object.defineProperty(NodeProto, 'getContext', {
    value(type) {
      if (!isCanvas(this)) return undefined;
      if (String(type) !== '2d') return null;
      let ctx = contexts.get(this);
      if (!ctx) {
        V.canvas('size', this, sizeOf(this, 'width', 300), sizeOf(this, 'height', 150));
        ctx = new CanvasRenderingContext2D(this);
        contexts.set(this, ctx);
      }
      return ctx;
    },
    writable: true,
    configurable: true,
  });
  Object.defineProperty(NodeProto, 'toDataURL', {
    value() { return isCanvas(this) ? V.canvas('toDataURL', this) : undefined; },
    writable: true,
    configurable: true,
  });
  Object.defineProperty(NodeProto, 'toBlob', {
    value(callback, type) {
      if (!isCanvas(this)) return;
      const url = V.canvas('toDataURL', this);
      const bin = g.atob(url.slice(url.indexOf(',') + 1));
      const bytes = new Uint8Array(bin.length);
      for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
      const blob = new g.Blob([bytes], { type: 'image/png' });
      g.setTimeout(() => callback(blob), 0);
    },
    writable: true,
    configurable: true,
  });
  Object.defineProperty(NodeProto, 'captureStream', { value() { return null; }, writable: true, configurable: true });
  g.createImageBitmap = (source) => new Promise((resolve, reject) => {
    const done = (el) => {
      const s = V.canvas('imageSize', el);
      if (!s) { reject(new g.DOMException('The source image could not be decoded.', 'InvalidStateError')); return; }
      resolve({ width: s[0], height: s[1], _source: el, close() {} });
    };
    if (source instanceof ImageData) {
      const c = doc.createElement('canvas');
      c.width = source.width;
      c.height = source.height;
      c.getContext('2d').putImageData(source, 0, 0);
      done(c);
    } else if (source instanceof g.Blob) {
      const img = doc.createElement('img');
      img.onload = () => done(img);
      img.onerror = () => reject(new g.DOMException('The source image could not be decoded.', 'InvalidStateError'));
      img.src = g.URL.createObjectURL(source);
    } else if (source && source._source) {
      done(source._source);
    } else if (isNode(source) && source.localName === 'img' && !source.complete) {
      source.addEventListener('load', () => done(source), { once: true });
      source.addEventListener('error', () => reject(new g.DOMException('The source image could not be decoded.', 'InvalidStateError')), { once: true });
    } else {
      done(source);
    }
  });
  if (typeof g.Image !== 'function') {
    g.Image = function Image(w, h) {
      const img = doc.createElement('img');
      if (w !== undefined) img.setAttribute('width', String(w));
      if (h !== undefined) img.setAttribute('height', String(h));
      return img;
    };
  }
}

// Picture-in-picture: the browser shows the video in its own small window.
g.PictureInPictureWindow = class PictureInPictureWindow {
  constructor() { this.onresize = null; }
  addEventListener() {}
  removeEventListener() {}
  dispatchEvent() { return true; }
};
{
  const pipVideo = () => {
    for (const v of doc.querySelectorAll('video')) {
      if (V.media_control(v, 'pip_state', 0)) return v;
    }
    return null;
  };
  Object.defineProperty(doc, 'pictureInPictureEnabled', { get: () => true, configurable: true });
  Object.defineProperty(doc, 'pictureInPictureElement', { get: pipVideo, configurable: true });
  doc.exitPictureInPicture = function exitPictureInPicture() {
    const v = pipVideo();
    if (!v) return Promise.reject(new DOMException('No video is in picture-in-picture.', 'InvalidStateError'));
    V.media_control(v, 'pip', 0);
    return Promise.resolve();
  };
  Object.defineProperty(NodeProto, 'disablePictureInPicture', {
    get() { return this.hasAttribute && this.hasAttribute('disablepictureinpicture'); },
    set(on) { if (on) this.setAttribute('disablepictureinpicture', ''); else this.removeAttribute('disablepictureinpicture'); },
    configurable: true,
  });
  g.PictureInPictureEvent = class PictureInPictureEvent extends Event {
    constructor(type, init = {}) { super(type, init); this.pictureInPictureWindow = init.pictureInPictureWindow || null; }
  };
}
})();
)JS";