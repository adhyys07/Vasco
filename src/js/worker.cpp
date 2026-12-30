#include "js/worker.h"

#include <openssl/rand.h>
#include <quickjs.h>

#include <chrono>
#include <cstdio>
#include <thread>

#include "net/http.h"

const char* const kWorkerCodec = R"JS(
(() => {
const ABC = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
const toB64 = (u8) => {
  let out = '';
  for (let i = 0; i < u8.length; i += 3) {
    const n = (u8[i] << 16) | ((u8[i + 1] || 0) << 8) | (u8[i + 2] || 0);
    out += ABC[(n >> 18) & 63] + ABC[(n >> 12) & 63] + (i + 1 < u8.length ? ABC[(n >> 6) & 63] : '=') +
           (i + 2 < u8.length ? ABC[n & 63] : '=');
  }
  return out;
};
const fromB64 = (s) => {
  const clean = s.replace(/=+$/, '');
  const out = new Uint8Array((clean.length * 3) >> 2);
  let bits = 0, value = 0, j = 0;
  for (let i = 0; i < clean.length; i++) {
    value = (value << 6) | ABC.indexOf(clean[i]);
    bits += 6;
    if (bits >= 8) { bits -= 8; out[j++] = (value >> bits) & 255; }
  }
  return out;
};
const fail = (what) => {
  const E = globalThis.DOMException || Error;
  return new E(what + ' could not be cloned.', 'DataCloneError');
};
const pack = (value) => {
  const seen = new Set();
  const walk = (v) => {
    if (v === undefined) return { $u: 1 };
    if (typeof v === 'number') {
      if (Number.isNaN(v)) return { $n: 'NaN' };
      if (!Number.isFinite(v)) return { $n: v > 0 ? 'Inf' : '-Inf' };
      if (Object.is(v, -0)) return { $n: '-0' };
      return v;
    }
    if (typeof v === 'bigint') return { $bi: String(v) };
    if (typeof v === 'function' || typeof v === 'symbol') throw fail(String(v));
    if (v === null || typeof v !== 'object') return v;
    if (seen.has(v)) throw fail('A cyclic value');
    if (v instanceof ArrayBuffer) return { $ab: toB64(new Uint8Array(v)) };
    if (ArrayBuffer.isView(v)) {
      return { $ta: v.constructor.name, d: toB64(new Uint8Array(v.buffer, v.byteOffset, v.byteLength)) };
    }
    if (v instanceof Date) return { $d: v.getTime() };
    if (v instanceof RegExp) return { $re: v.source, f: v.flags };
    if (v instanceof Error) return { $e: v.name, m: v.message };
    if (typeof Blob === 'function' && v instanceof Blob) return { $b: toB64(v._bytes), t: v.type, n: v.name };
    if (typeof v.nodeType === 'number' && typeof v.cloneNode === 'function') throw fail('A node');
    seen.add(v);
    let out;
    if (v instanceof Map) out = { $m: [...v].map(([k, x]) => [walk(k), walk(x)]) };
    else if (v instanceof Set) out = { $s: [...v].map(walk) };
    else if (Array.isArray(v)) out = v.map(walk);
    else {
      const o = {};
      let tagged = false;
      for (const k of Object.keys(v)) {
        if (k[0] === '$') tagged = true;
        o[k] = walk(v[k]);
      }
      out = tagged ? { $o: o } : o;
    }
    seen.delete(v);
    return out;
  };
  return JSON.stringify(walk(value));
};
const unpack = (text) => {
  const walk = (v) => {
    if (v === null || typeof v !== 'object') return v;
    if (Array.isArray(v)) return v.map(walk);
    if ('$u' in v) return undefined;
    if ('$n' in v) return v.$n === 'NaN' ? NaN : v.$n === 'Inf' ? Infinity : v.$n === '-Inf' ? -Infinity : -0;
    if ('$bi' in v) return BigInt(v.$bi);
    if ('$ab' in v) return fromB64(v.$ab).buffer;
    if ('$ta' in v) {
      const bytes = fromB64(v.d);
      const Ctor = globalThis[v.$ta];
      if (v.$ta === 'DataView') return new DataView(bytes.buffer);
      return typeof Ctor === 'function' ? new Ctor(bytes.buffer) : bytes;
    }
    if ('$d' in v) return new Date(v.$d);
    if ('$re' in v) return new RegExp(v.$re, v.f);
    if ('$e' in v) {
      const Ctor = typeof globalThis[v.$e] === 'function' ? globalThis[v.$e] : Error;
      const e = new Ctor(v.m);
      if (e.name !== v.$e) e.name = v.$e;
      return e;
    }
    if ('$b' in v) {
      const bytes = fromB64(v.$b);
      if (typeof File === 'function' && v.n !== undefined) return new File([bytes], v.n, { type: v.t });
      if (typeof Blob === 'function') return new Blob([bytes], { type: v.t });
      return bytes;
    }
    if ('$m' in v) return new Map(v.$m.map(([k, x]) => [walk(k), walk(x)]));
    if ('$s' in v) return new Set(v.$s.map(walk));
    const src = '$o' in v ? v.$o : v;
    const o = {};
    for (const k of Object.keys(src)) o[k] = walk(src[k]);
    return o;
  };
  return walk(JSON.parse(text));
};
Object.defineProperty(globalThis, '__vasco_codec', { value: { pack, unpack, toB64, fromB64 } });
})();
)JS";

namespace {

// The worker's global scope: self, postMessage, events, timers, fetch, importScripts and the
// small helpers scripts expect. Natives come in through __w.
const char* const kWorkerPrelude = R"JS(
(() => {
'use strict';
const g = globalThis;
const W = g.__w;
delete g.__w;
const codec = g.__vasco_codec;
g.self = g;

class DOMException extends Error {
  constructor(message = '', name = 'Error') { super(String(message)); this.name = String(name); }
}
g.DOMException = DOMException;

const describe = (v) => {
  if (typeof v === 'string') return v;
  if (v instanceof Error) return v.name + ': ' + v.message;
  try { const j = JSON.stringify(v); return j === undefined ? String(v) : j; } catch (e) { return String(v); }
};
const console = {};
for (const level of ['log', 'info', 'warn', 'error', 'debug', 'trace']) {
  console[level] = (...args) => W.log(level, args.map(describe).join(' '));
}
console.dir = console.log;
console.table = console.log;
console.assert = (ok, ...args) => { if (!ok) console.error('Assertion failed:', ...args); };
for (const name of ['group', 'groupCollapsed', 'groupEnd', 'time', 'timeEnd', 'timeLog', 'count', 'countReset', 'clear']) {
  console[name] = () => {};
}
g.console = console;

class Event {
  constructor(type, init = {}) {
    this.type = String(type);
    this.cancelable = !!init.cancelable;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.timeStamp = Date.now();
    this._stopNow = false;
  }
  preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
  stopPropagation() {}
  stopImmediatePropagation() { this._stopNow = true; }
}
class MessageEvent extends Event {
  constructor(type, init = {}) {
    super(type, init);
    this.data = init.data;
    this.origin = String(init.origin ?? '');
    this.lastEventId = '';
    this.source = init.source ?? null;
    this.ports = [];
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
Object.assign(g, { Event, MessageEvent, ErrorEvent });

const listeners = new Map();
g.addEventListener = (type, fn, options) => {
  if (!fn) return;
  const key = String(type);
  if (!listeners.has(key)) listeners.set(key, []);
  const list = listeners.get(key);
  if (list.some((l) => l.fn === fn)) return;
  list.push({ fn, once: !!(options && options.once) });
};
g.removeEventListener = (type, fn) => {
  const list = listeners.get(String(type));
  if (!list) return;
  const i = list.findIndex((l) => l.fn === fn);
  if (i >= 0) list.splice(i, 1);
};
const report = (e) => {
  const event = new ErrorEvent('error', { cancelable: true, message: describe(e), error: e });
  dispatch(event, false);
  if (!event.defaultPrevented) W.error(describe(e) + (e && e.stack ? '\n' + e.stack : ''));
};
const dispatch = (event, catching = true) => {
  event.target = g;
  event.currentTarget = g;
  const list = (listeners.get(event.type) || []).slice();
  const handler = g['on' + event.type];
  if (typeof handler === 'function') list.push({ fn: handler, once: false });
  for (const l of list) {
    if (event._stopNow) break;
    if (l.once) g.removeEventListener(event.type, l.fn);
    try {
      if (typeof l.fn === 'function') l.fn.call(g, event);
      else if (l.fn && typeof l.fn.handleEvent === 'function') l.fn.handleEvent(event);
    } catch (e) {
      if (catching) report(e); else throw e;
    }
  }
  return !event.defaultPrevented;
};
g.dispatchEvent = (event) => dispatch(event);
g.onmessage = null;
g.onerror = null;
g.onmessageerror = null;

g.postMessage = (message) => { W.post(codec.pack(message)); };
g.close = () => { W.close(); };
g.structuredClone = (value) => codec.unpack(codec.pack(value));

let nextTimerId = 1;
const timers = new Map();
const addTimer = (fn, ms, args, repeat) => {
  const id = nextTimerId++;
  const delay = Math.max(0, Number(ms) || 0);
  timers.set(id, { fn, args, due: Date.now() + delay, every: repeat ? Math.max(4, delay) : 0 });
  return id;
};
g.setTimeout = (fn, ms, ...args) => addTimer(fn, ms, args, false);
g.setInterval = (fn, ms, ...args) => addTimer(fn, ms, args, true);
g.clearTimeout = (id) => { timers.delete(id); };
g.clearInterval = g.clearTimeout;
g.queueMicrotask = (fn) => { Promise.resolve().then(fn); };
g.requestAnimationFrame = (fn) => addTimer(() => fn(Date.now() - startTime), 16, [], false);
g.cancelAnimationFrame = g.clearTimeout;
const startTime = Date.now();
g.performance = { now: () => Date.now() - startTime, timeOrigin: startTime, mark() {}, measure() {} };

g.__w_run_timers = () => {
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
g.__w_next_timer = () => {
  const now = Date.now();
  let best = -1;
  for (const t of timers.values()) {
    const wait = Math.max(0, t.due - now);
    if (best < 0 || wait < best) best = wait;
  }
  return best;
};
g.__w_message = (text) => {
  let data;
  try { data = codec.unpack(text); } catch (e) {
    dispatch(new MessageEvent('messageerror', { data: null }));
    return;
  }
  dispatch(new MessageEvent('message', { data }));
};
g.__w_report = report;

const href = W.href();
const parts = /^([a-z][a-z0-9+.-]*:)(?:\/\/([^/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/i.exec(href) || [];
g.location = {
  href, protocol: parts[1] || '', host: parts[2] || '', hostname: (parts[2] || '').replace(/:\d+$/, ''),
  port: ((parts[2] || '').match(/:(\d+)$/) || [, ''])[1], pathname: parts[3] || '/', search: parts[4] || '',
  hash: parts[5] || '', origin: (parts[1] || '') + '//' + (parts[2] || ''), toString() { return href; },
};
g.name = W.name();
g.navigator = {
  userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) Vasco/0.1', language: 'en-US', languages: ['en-US', 'en'], onLine: true,
  hardwareConcurrency: 4, platform: 'Win32',
};
g.isSecureContext = true;
g.origin = g.location.origin;

const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
g.btoa = (input) => {
  const s = String(input);
  let out = '';
  for (let i = 0; i < s.length; i += 3) {
    const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
    if (a > 255 || b > 255 || c > 255) throw new DOMException('Invalid character', 'InvalidCharacterError');
    const n = (a << 16) | ((b || 0) << 8) | (c || 0);
    out += B64[(n >> 18) & 63] + B64[(n >> 12) & 63] + (i + 1 < s.length ? B64[(n >> 6) & 63] : '=') +
           (i + 2 < s.length ? B64[n & 63] : '=');
  }
  return out;
};
g.atob = (input) => String.fromCharCode(...codec.fromB64(String(input).replace(/\s+/g, '')));

if (typeof g.TextEncoder !== 'function') {
  g.TextEncoder = class TextEncoder {
    get encoding() { return 'utf-8'; }
    encode(s = '') {
      const bin = unescape(encodeURIComponent(String(s)));
      const out = new Uint8Array(bin.length);
      for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
      return out;
    }
  };
}
if (typeof g.TextDecoder !== 'function') {
  g.TextDecoder = class TextDecoder {
    get encoding() { return 'utf-8'; }
    decode(input) {
      if (!input) return '';
      const u8 = input instanceof ArrayBuffer ? new Uint8Array(input) : new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
      return W.utf8(u8);
    }
  };
}
g.crypto = {
  getRandomValues(array) {
    const u8 = new Uint8Array(array.buffer, array.byteOffset, array.byteLength);
    u8.set(new Uint8Array(W.random(u8.length)));
    return array;
  },
  randomUUID() {
    const b = new Uint8Array(W.random(16));
    b[6] = (b[6] & 15) | 64;
    b[8] = (b[8] & 63) | 128;
    const h = [...b].map((x) => x.toString(16).padStart(2, '0')).join('');
    return h.slice(0, 8) + '-' + h.slice(8, 12) + '-' + h.slice(12, 16) + '-' + h.slice(16, 20) + '-' + h.slice(20);
  },
};

const resolve = (spec) => W.resolve(String(spec));
g.importScripts = (...urls) => {
  for (const u of urls) {
    const target = resolve(u);
    const r = W.http('GET', target, '', '[]');
    if (!r || r.status < 200 || r.status >= 300) {
      throw new DOMException("Failed to execute 'importScripts': the script at '" + target + "' failed to load.", 'NetworkError');
    }
    W.run(r.text, target);
  }
};

class Headers {
  constructor(init) {
    this._m = new Map();
    if (init instanceof Headers) init.forEach((v, k) => this.set(k, v));
    else if (Array.isArray(init)) for (const [k, v] of init) this.append(k, v);
    else if (init) for (const k of Object.keys(init)) this.set(k, init[k]);
  }
  get(k) { const v = this._m.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
  append(k, v) { const key = String(k).toLowerCase(); this._m.set(key, this._m.has(key) ? this._m.get(key) + ', ' + v : String(v)); }
  has(k) { return this._m.has(String(k).toLowerCase()); }
  delete(k) { this._m.delete(String(k).toLowerCase()); }
  forEach(fn) { for (const [k, v] of this._m) fn(v, k, this); }
  entries() { return this._m.entries(); }
  [Symbol.iterator]() { return this._m.entries(); }
}
class Response {
  constructor(r) {
    this.status = r.status;
    this.ok = r.status >= 200 && r.status < 300;
    this.statusText = '';
    this.url = r.url;
    this.headers = new Headers(r.headers);
    this._text = r.text;
    this._bytes = r.bytes;
  }
  text() { return Promise.resolve(this._text); }
  json() { return Promise.resolve().then(() => JSON.parse(this._text)); }
  arrayBuffer() { return Promise.resolve(this._bytes.slice(0)); }
  clone() { return this; }
}
g.Headers = Headers;
g.Response = Response;
g.fetch = (input, init = {}) => new Promise((ok, fail) => {
  const target = resolve(typeof input === 'string' ? input : input.url || String(input));
  const method = String(init.method || 'GET').toUpperCase();
  const headers = [...new Headers(init.headers || {})];
  let body = init.body;
  if (body instanceof ArrayBuffer || ArrayBuffer.isView(body)) body = new TextDecoder().decode(body);
  const r = W.http(method, target, body == null ? '' : String(body), JSON.stringify(headers));
  if (!r) fail(new TypeError('Failed to fetch'));
  else ok(new Response(r));
});
})();
)JS";

struct WorkerState {
    WorkerThread* worker = nullptr;
    bool closing = false;
};

WorkerThread* worker_of(JSContext* ctx) { return static_cast<WorkerState*>(JS_GetContextOpaque(ctx))->worker; }

std::string to_str(JSContext* ctx, JSValueConst v) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, v);
    if (!s) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return "";
    }
    std::string out(s, len);
    JS_FreeCString(ctx, s);
    return out;
}

std::string arg(JSContext* ctx, int argc, JSValueConst* argv, int i) { return i < argc ? to_str(ctx, argv[i]) : ""; }

JSValue js_str(JSContext* ctx, const std::string& s) { return JS_NewStringLen(ctx, s.data(), s.size()); }

// QuickJS releases differ in whether the callback receives a runtime or a context.
template<class InterruptContext>
int worker_interrupt(InterruptContext*, void* opaque) { return static_cast<WorkerThread*>(opaque)->stop ? 1 : 0; }

bool resolve_from(const Url& base, const std::string& spec, std::string& out) {
    Url target;
    std::string err;
    if (!resolve_url(base, spec, target, err)) return false;
    out = target.to_string();
    return true;
}

char* worker_normalize(JSContext* ctx, const char* base_name, const char* name, void* opaque) {
    WorkerThread* W = static_cast<WorkerThread*>(opaque);
    Url base = W->url;
    std::string err;
    if (base_name && *base_name) {
        Url parsed;
        if (parse_url(base_name, parsed, err)) base = parsed;
    }
    std::string out;
    if (!resolve_from(base, name, out)) {
        JS_ThrowTypeError(ctx, "Failed to resolve module specifier \"%s\"", name);
        return nullptr;
    }
    return js_strdup(ctx, out.c_str());
}

bool fetch_script(WorkerThread* W, const Url& target, std::string& body, std::string& err) {
    HttpResponse response;
    Url final_url;
    if (!http_fetch("GET", target, "", {}, &W->referer, response, final_url, err)) return false;
    if (response.status < 200 || response.status >= 300) {
        err = "HTTP " + std::to_string(response.status);
        return false;
    }
    body = std::move(response.body);
    return true;
}

JSModuleDef* worker_load(JSContext* ctx, const char* name, void* opaque) {
    WorkerThread* W = static_cast<WorkerThread*>(opaque);
    Url target;
    std::string err, code;
    if (!parse_url(name, target, err) || !fetch_script(W, target, code, err)) {
        JS_ThrowReferenceError(ctx, "could not load module '%s': %s", name, err.c_str());
        return nullptr;
    }
    JSValue func = JS_Eval(ctx, code.c_str(), code.size(), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(func)) return nullptr;
    JSModuleDef* m = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(func));
    JS_FreeValue(ctx, func);
    return m;
}

#define W_FN [](JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) -> JSValue

struct WorkerFunction {
    const char* name;
    int length;
    JSCFunction* fn;
};

const WorkerFunction kWorkerApi[] = {
    {"post", 1, W_FN {
         worker_of(ctx)->push_out("message", arg(ctx, argc, argv, 0));
         return JS_UNDEFINED;
     }},
    {"log", 2, W_FN {
         worker_of(ctx)->push_out("log", arg(ctx, argc, argv, 0) + "\n" + arg(ctx, argc, argv, 1));
         return JS_UNDEFINED;
     }},
    {"error", 1, W_FN {
         worker_of(ctx)->push_out("error", arg(ctx, argc, argv, 0));
         return JS_UNDEFINED;
     }},
    {"close", 0, W_FN {
         static_cast<WorkerState*>(JS_GetContextOpaque(ctx))->closing = true;
         return JS_UNDEFINED;
     }},
    {"href", 0, W_FN { return js_str(ctx, worker_of(ctx)->url.to_string()); }},
    {"name", 0, W_FN { return js_str(ctx, worker_of(ctx)->name); }},
    {"resolve", 1, W_FN {
         std::string out;
         std::string spec = arg(ctx, argc, argv, 0);
         if (!resolve_from(worker_of(ctx)->url, spec, out)) return JS_ThrowTypeError(ctx, "Invalid URL: %s", spec.c_str());
         return js_str(ctx, out);
     }},
    {"run", 2, W_FN {
         std::string code = arg(ctx, argc, argv, 0);
         std::string name = arg(ctx, argc, argv, 1);
         return JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
     }},
    {"utf8", 1, W_FN {
         size_t size = 0;
         uint8_t* data = argc > 0 ? JS_GetUint8Array(ctx, &size, argv[0]) : nullptr;
         if (!data) {
             JS_FreeValue(ctx, JS_GetException(ctx));
             return js_str(ctx, "");
         }
         return JS_NewStringLen(ctx, reinterpret_cast<const char*>(data), size);
     }},
    {"random", 1, W_FN {
         int32_t n = 0;
         if (argc > 0) JS_ToInt32(ctx, &n, argv[0]);
         if (n < 0 || n > 65536) n = 0;
         std::string bytes((size_t)n, '\0');
         if (n > 0) RAND_bytes(reinterpret_cast<unsigned char*>(&bytes[0]), n);
         return JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
     }},
    {"http", 4, W_FN {
         WorkerThread* W = worker_of(ctx);
         std::string method = arg(ctx, argc, argv, 0);
         Url target;
         std::string err;
         if (!parse_url(arg(ctx, argc, argv, 1), target, err)) return JS_NULL;
         HttpHeaders headers;
         JSValue list = JS_ParseJSON(ctx, arg(ctx, argc, argv, 3).c_str(), arg(ctx, argc, argv, 3).size(), "<headers>");
         if (JS_IsArray(list)) {
             int64_t n = 0;
             JS_GetLength(ctx, list, &n);
             for (int64_t i = 0; i < n; i++) {
                 JSValue pair = JS_GetPropertyInt64(ctx, list, i);
                 JSValue k = JS_GetPropertyInt64(ctx, pair, 0);
                 JSValue v = JS_GetPropertyInt64(ctx, pair, 1);
                 headers.emplace_back(to_str(ctx, k), to_str(ctx, v));
                 JS_FreeValue(ctx, k);
                 JS_FreeValue(ctx, v);
                 JS_FreeValue(ctx, pair);
             }
         } else if (JS_IsException(list)) {
             JS_FreeValue(ctx, JS_GetException(ctx));
         }
         JS_FreeValue(ctx, list);
         HttpResponse response;
         Url final_url;
         if (!http_fetch(method, target, arg(ctx, argc, argv, 2), headers, &W->referer, response, final_url, err)) {
             return JS_NULL;
         }
         JSValue result = JS_NewObject(ctx);
         JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, response.status));
         JS_SetPropertyStr(ctx, result, "url", js_str(ctx, final_url.to_string()));
         JS_SetPropertyStr(ctx, result, "text", js_str(ctx, response.body));
         JS_SetPropertyStr(ctx, result, "bytes",
                           JS_NewArrayBufferCopy(ctx, reinterpret_cast<const uint8_t*>(response.body.data()), response.body.size()));
         JSValue h = JS_NewObject(ctx);
         for (const auto& kv : response.headers) JS_SetPropertyStr(ctx, h, kv.first.c_str(), js_str(ctx, kv.second));
         JS_SetPropertyStr(ctx, result, "headers", h);
         return result;
     }},
};

std::string exception_text(JSContext* ctx) {
    JSValue error = JS_GetException(ctx);
    std::string message = to_str(ctx, error);
    if (JS_IsObject(error)) {
        JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
        if (JS_IsString(stack)) message += "\n" + to_str(ctx, stack);
        else if (JS_IsException(stack)) JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, stack);
    }
    JS_FreeValue(ctx, error);
    return message;
}

// Hands an uncaught exception to the worker's onerror first, as browsers do.
void report(JSContext* ctx) {
    JSValue error = JS_GetException(ctx);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, global, "__w_report");
    if (JS_IsFunction(ctx, fn)) {
        JSValue result = JS_Call(ctx, fn, global, 1, &error);
        if (JS_IsException(result)) worker_of(ctx)->push_out("error", exception_text(ctx));
        JS_FreeValue(ctx, result);
    } else {
        JS_Throw(ctx, JS_DupValue(ctx, error));
        worker_of(ctx)->push_out("error", exception_text(ctx));
    }
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, global);
    JS_FreeValue(ctx, error);
}

void run_jobs(JSRuntime* rt) {
    for (int i = 0; i < 100000; i++) {
        JSContext* job_ctx = nullptr;
        int status = JS_ExecutePendingJob(rt, &job_ctx);
        if (status == 0) break;
        if (status < 0 && job_ctx) report(job_ctx);
    }
}

bool call(JSContext* ctx, const char* name, int argc, JSValue* argv, int* number = nullptr) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, global, name);
    bool ok = true;
    if (JS_IsFunction(ctx, fn)) {
        JSValue result = JS_Call(ctx, fn, global, argc, argv);
        if (JS_IsException(result)) {
            report(ctx);
            ok = false;
        } else if (number && JS_IsNumber(result)) {
            int32_t n = -1;
            JS_ToInt32(ctx, &n, result);
            *number = n;
        }
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, global);
    return ok;
}

bool eval(JSContext* ctx, const std::string& code, const std::string& name, bool module) {
    int flags = module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL;
    JSValue result = JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), flags);
    if (JS_IsException(result)) {
        report(ctx);
        return false;
    }
    if (module) {
        run_jobs(JS_GetRuntime(ctx));
        if (JS_PromiseState(ctx, result) == JS_PROMISE_REJECTED) {
            JS_Throw(ctx, JS_DupValue(ctx, JS_PromiseResult(ctx, result)));
            report(ctx);
        }
    }
    JS_FreeValue(ctx, result);
    return true;
}

void worker_main(std::shared_ptr<WorkerThread> W) {
    JSRuntime* rt = JS_NewRuntime();
    if (!rt) {
        W->push_out("error", "The worker could not start.");
        W->finished = true;
        return;
    }
    JS_SetMemoryLimit(rt, 128u * 1024 * 1024);
    JS_SetMaxStackSize(rt, 1024 * 1024);
    JS_SetInterruptHandler(rt, worker_interrupt, W.get());
    JS_SetModuleLoaderFunc(rt, worker_normalize, worker_load, W.get());
    JSContext* ctx = JS_NewContext(rt);
    WorkerState state;
    state.worker = W.get();
    JS_SetContextOpaque(ctx, &state);

    JSValue global = JS_GetGlobalObject(ctx);
    JSValue api = JS_NewObject(ctx);
    for (const WorkerFunction& f : kWorkerApi) JS_SetPropertyStr(ctx, api, f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    JS_SetPropertyStr(ctx, global, "__w", api);
    JS_FreeValue(ctx, global);

    bool ok = eval(ctx, kWorkerCodec, "vasco-codec.js", false) && eval(ctx, kWorkerPrelude, "vasco-worker.js", false);
    std::string source = W->source;
    std::string err;
    if (ok && source.empty() && !fetch_script(W.get(), W->url, source, err)) {
        W->push_out("error", "Failed to load worker script " + W->url.to_string() + ": " + err);
        ok = false;
    }
    if (ok) eval(ctx, source, W->url.to_string(), W->module);
    run_jobs(rt);

    while (ok && !W->stop && !state.closing) {
        std::deque<std::string> messages;
        {
            std::lock_guard<std::mutex> lock(W->m);
            messages.swap(W->inbox);
        }
        for (const std::string& text : messages) {
            if (W->stop || state.closing) break;
            JSValue value = js_str(ctx, text);
            call(ctx, "__w_message", 1, &value);
            JS_FreeValue(ctx, value);
            run_jobs(rt);
        }
        call(ctx, "__w_run_timers", 0, nullptr);
        run_jobs(rt);
        if (W->stop || state.closing) break;
        int delay = -1;
        call(ctx, "__w_next_timer", 0, nullptr, &delay);
        std::unique_lock<std::mutex> lock(W->m);
        auto ready = [&] { return W->stop || !W->inbox.empty(); };
        if (delay < 0) W->wake.wait(lock, ready);
        else if (delay > 0) W->wake.wait_for(lock, std::chrono::milliseconds(delay), ready);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    W->finished = true;
}

}  // namespace

void WorkerThread::push_out(const std::string& kind, const std::string& data) {
    std::lock_guard<std::mutex> lock(m);
    if (outbox.size() >= 10000) outbox.pop_front();
    outbox.emplace_back(kind, data);
}

void start_worker(const std::shared_ptr<WorkerThread>& worker) {
    std::thread(worker_main, worker).detach();
}
