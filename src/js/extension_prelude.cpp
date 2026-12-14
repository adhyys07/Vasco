#include "js/prelude.h"

const char* const kExtensionPrelude = R"JS(
(() => {
'use strict';
const g = globalThis;
const X = g.__vasco_ext;
const setup = JSON.parse(g.__vasco_ext_info);
delete g.__vasco_ext;
delete g.__vasco_ext_info;

const role = setup.role;
const info = setup.info;
const manifest = info.manifest || {};
const messages = info.messages || {};
const baseUrl = info.scheme + '://' + info.host + '/';
const hasOwn = (o, k) => Object.prototype.hasOwnProperty.call(o, k);
const clone = (v) => (v === undefined ? undefined : JSON.parse(JSON.stringify(v)));
const errorText = (e) => String(e && e.message !== undefined ? e.message : e);
const listOf = (v) => (v === undefined || v === null ? [] : [].concat(v));

let lastError = null;
const withLastError = (message, fn) => {
  lastError = { message };
  try { fn(); } finally { lastError = null; }
};

// Chrome style (trailing callback, runtime.lastError) and Firefox style (returns a Promise) in one.
const api = (fn) => function (...args) {
  const callback = args.length && typeof args[args.length - 1] === 'function' ? args.pop() : null;
  let promise;
  try {
    promise = Promise.resolve(fn.apply(this, args));
  } catch (e) {
    promise = Promise.reject(e);
  }
  if (!callback) return promise;
  promise.then((value) => callback(value), (e) => withLastError(errorText(e), () => callback()))
    .catch((e) => console.error(e));
  return undefined;
};

class ExtEvent {
  constructor() { this._listeners = []; }
  addListener(fn) { if (typeof fn === 'function' && !this._listeners.includes(fn)) this._listeners.push(fn); }
  removeListener(fn) { this._listeners = this._listeners.filter((f) => f !== fn); }
  hasListener(fn) { return this._listeners.includes(fn); }
  hasListeners() { return this._listeners.length > 0; }
  _fire(...args) {
    const results = [];
    for (const fn of this._listeners.slice()) {
      try { results.push(fn(...args)); } catch (e) { console.error(e); }
    }
    return results;
  }
}
const ev = () => new ExtEvent();
const events = (...names) => Object.fromEntries(names.map((n) => [n, ev()]));

let nextId = 1;
const pending = new Map();
const request = (target, kind, payload) => new Promise((resolve, reject) => {
  const id = nextId++;
  pending.set(id, { resolve, reject });
  X.ext_send(target, kind, id, JSON.stringify(payload));
});
const runtimeTarget = role === 'background' ? 'page' : 'background';
const currentTab = () => JSON.parse(X.ext_tab());
const originOf = (url) => { const m = /^[a-z][a-z0-9+.-]*:\/\/[^/?#]*/i.exec(url || ''); return m ? m[0] : ''; };
const senderFor = (source, url) => {
  const sender = { id: info.id, url, origin: originOf(url) };
  if (source === 'content') {
    sender.tab = Object.assign(currentTab(), { url });
    sender.frameId = 0;
    sender.documentId = '1';
  }
  return sender;
};

const opened = new Map();
const accepted = new Map();
const makePort = (name, target, wireId, sender, forget) => {
  const port = {
    name,
    sender,
    onMessage: ev(),
    onDisconnect: ev(),
    _closed: false,
    postMessage(message) {
      if (port._closed) throw new Error('Attempting to use a disconnected port object');
      X.ext_send(target, 'port', wireId, JSON.stringify({ m: message }));
    },
    disconnect() {
      if (port._closed) return;
      port._closed = true;
      forget();
      X.ext_send(target, 'disconnect', wireId, '');
    },
  };
  return port;
};
const connectTo = (target, connectInfo) => {
  const id = nextId++;
  const name = connectInfo && connectInfo.name !== undefined ? String(connectInfo.name) : '';
  const port = makePort(name, target, id, undefined, () => opened.delete(id));
  opened.set(id, port);
  X.ext_send(target, 'connect', id, JSON.stringify({ name }));
  return port;
};

const dispatchMessage = (event, message, sender, source, id) => {
  let done = false;
  let waiting = false;
  const respond = (value) => {
    if (done) return;
    done = true;
    X.ext_send(source, 'reply', id, JSON.stringify({ r: value }));
  };
  const fail = (e) => {
    if (done) return;
    done = true;
    X.ext_send(source, 'reply-error', id, errorText(e));
  };
  for (const result of event._fire(message, sender, respond)) {
    if (result === true) {
      waiting = true;
    } else if (result && typeof result.then === 'function') {
      waiting = true;
      result.then(respond, fail);
    }
  }
  if (!waiting && !done) {
    done = true;
    X.ext_send(source, 'reply', id, '');
  }
};

const runtime = {
  id: info.id,
  get lastError() { return lastError || undefined; },
  getManifest: () => clone(manifest),
  getURL: (path) => baseUrl + String(path === undefined ? '' : path).replace(/^\/+/, ''),
  sendMessage: api((...args) => {
    if (args.length >= 2 && (args[0] === null || args[0] === undefined || args[0] === info.id)) args.shift();
    return request(runtimeTarget, 'message', { m: args[0] });
  }),
  connect: (...args) => {
    const connectInfo = args[0] !== null && typeof args[0] === 'object' ? args[0] : args[1];
    return connectTo(runtimeTarget, connectInfo);
  },
  ...events('onMessage', 'onConnect', 'onInstalled', 'onStartup', 'onSuspend', 'onSuspendCanceled',
            'onUpdateAvailable', 'onMessageExternal', 'onConnectExternal', 'onRestartRequired', 'onUserScriptMessage'),
  getPlatformInfo: api(() => ({ os: 'win', arch: 'x86-64', nacl_arch: 'x86-64' })),
  getBrowserInfo: api(() => ({ name: 'Vasco', vendor: 'Vasco', version: '0.1', buildID: '1' })),
  openOptionsPage: api(() => { if (info.options) navigateTab(baseUrl + info.options); }),
  setUninstallURL: api(() => {}),
  requestUpdateCheck: api(() => ({ status: 'no_update' })),
  getContexts: api(() => []),
  getBackgroundPage: api(() => { throw new Error('getBackgroundPage() is not supported by Vasco'); }),
  reload() {},
  OnInstalledReason: { INSTALL: 'install', UPDATE: 'update', CHROME_UPDATE: 'chrome_update', SHARED_MODULE_UPDATE: 'shared_module_update' },
  PlatformOs: { WIN: 'win', MAC: 'mac', LINUX: 'linux', ANDROID: 'android', CROS: 'cros' },
};

const storageArea = (name) => {
  const read = () => {
    try { return JSON.parse(X.ext_storage(name)) || {}; } catch (e) { return {}; }
  };
  const write = (data, changes) => {
    if (Object.keys(changes).length) X.ext_storage(name, JSON.stringify(data), JSON.stringify(changes));
  };
  return {
    get: api((keys) => {
      const data = read();
      if (keys === null || keys === undefined) return data;
      const out = {};
      if (typeof keys === 'string' || Array.isArray(keys)) {
        for (const k of listOf(keys)) if (hasOwn(data, k)) out[k] = data[k];
        return out;
      }
      for (const k of Object.keys(keys)) out[k] = hasOwn(data, k) ? data[k] : keys[k];
      return out;
    }),
    set: api((items) => {
      const data = read();
      const changes = {};
      for (const k of Object.keys(items || {})) {
        const value = clone(items[k]);
        if (value === undefined) continue;
        changes[k] = hasOwn(data, k) ? { oldValue: data[k], newValue: value } : { newValue: value };
        data[k] = value;
      }
      write(data, changes);
    }),
    remove: api((keys) => {
      const data = read();
      const changes = {};
      for (const k of listOf(keys)) {
        if (!hasOwn(data, k)) continue;
        changes[k] = { oldValue: data[k] };
        delete data[k];
      }
      write(data, changes);
    }),
    clear: api(() => {
      const data = read();
      const changes = {};
      for (const k of Object.keys(data)) changes[k] = { oldValue: data[k] };
      write({}, changes);
    }),
    getKeys: api(() => Object.keys(read())),
    getBytesInUse: api(() => X.ext_storage(name).length),
    setAccessLevel: api(() => {}),
    onChanged: ev(),
    QUOTA_BYTES: name === 'sync' ? 102400 : 10485760,
  };
};
const storage = {
  local: storageArea('local'),
  sync: storageArea('sync'),
  session: storageArea('session'),
  managed: storageArea('managed'),
  onChanged: ev(),
};

const i18n = {
  getMessage(name, substitutions) {
    const key = String(name);
    const special = {
      '@@extension_id': info.host, '@@ui_locale': 'en_US', '@@bidi_dir': 'ltr',
      '@@bidi_reversed_dir': 'rtl', '@@bidi_start_edge': 'left', '@@bidi_end_edge': 'right',
    };
    if (hasOwn(special, key)) return special[key];
    const entry = messages[key.toLowerCase()];
    if (!entry || typeof entry.message !== 'string') return '';
    const subs = listOf(substitutions).map(String);
    const holders = {};
    for (const [k, v] of Object.entries(entry.placeholders || {})) {
      holders[k.toLowerCase()] = v && v.content !== undefined ? String(v.content) : '';
    }
    const named = entry.message.replace(/\$([A-Za-z0-9_@]+)\$/g,
      (m, k) => (hasOwn(holders, k.toLowerCase()) ? holders[k.toLowerCase()] : m));
    return named.replace(/\$(\$|\d)/g, (m, c) => (c === '$' ? '$' : (subs[Number(c) - 1] ?? '')));
  },
  getUILanguage: () => 'en-US',
  getAcceptLanguages: api(() => ['en-US', 'en']),
  detectLanguage: api(() => ({ isReliable: false, languages: [] })),
};

const navigateTab = (url) => X.ext_send('browser', 'navigate', 0, new URL(String(url), baseUrl).href);
const fileText = (file) => X.ext_file(String(file).replace(/^\/+/, '')) || '';
const detailsOf = (args) => (args[0] !== null && typeof args[0] === 'object' ? args[0] : args[1]) || {};
const cssOf = (d) => (d.css !== undefined ? String(d.css) : d.code !== undefined ? String(d.code)
  : listOf(d.files || d.file).map(fileText).join('\n'));
const codeOf = (d) => {
  if (typeof d.func === 'function') return `(${d.func})(...${JSON.stringify(d.args || [])})`;
  if (d.code !== undefined) return String(d.code);
  return listOf(d.files || d.file).map(fileText).join('\n;\n');
};
const execInTab = (d) => request('content', 'exec', { code: codeOf(d) });

const tabs = {
  TAB_ID_NONE: -1,
  query: api(() => [currentTab()]),
  get: api(() => currentTab()),
  getCurrent: api(() => (role === 'page' ? currentTab() : undefined)),
  create: api((props = {}) => { if (props.url) navigateTab(props.url); return currentTab(); }),
  update: api((...args) => { const props = detailsOf(args); if (props.url) navigateTab(props.url); return currentTab(); }),
  reload: api(() => { navigateTab(currentTab().url); }),
  remove: api(() => {}),
  duplicate: api(() => currentTab()),
  highlight: api(() => ({})),
  move: api(() => currentTab()),
  sendMessage: api((tabId, message) => request('content', 'message', { m: message })),
  connect: (tabId, connectInfo) => connectTo('content', connectInfo),
  insertCSS: api((...args) => { X.ext_send('browser', 'css', 0, cssOf(detailsOf(args))); }),
  removeCSS: api((...args) => { X.ext_send('browser', 'css-remove', 0, cssOf(detailsOf(args))); }),
  executeScript: api((...args) => execInTab(detailsOf(args)).then((result) => [result])),
  captureVisibleTab: api(() => { throw new Error('captureVisibleTab() is not supported by Vasco'); }),
  getZoom: api(() => 1),
  setZoom: api(() => {}),
  ...events('onUpdated', 'onActivated', 'onCreated', 'onRemoved', 'onReplaced', 'onHighlighted',
            'onMoved', 'onAttached', 'onDetached', 'onZoomChange'),
};

const scripting = {
  executeScript: api((d = {}) => execInTab(d).then((result) => [{ frameId: 0, documentId: '1', result }])),
  insertCSS: api((d = {}) => { X.ext_send('browser', 'css', 0, cssOf(d)); }),
  removeCSS: api((d = {}) => { X.ext_send('browser', 'css-remove', 0, cssOf(d)); }),
  registerContentScripts: api(() => {}),
  getRegisteredContentScripts: api(() => []),
  unregisterContentScripts: api(() => {}),
  updateContentScripts: api(() => {}),
  ExecutionWorld: { ISOLATED: 'ISOLATED', MAIN: 'MAIN' },
};

const windowInfo = () => ({
  id: 1, focused: true, top: 0, left: 0, width: g.innerWidth, height: g.innerHeight,
  incognito: false, type: 'normal', state: 'normal', alwaysOnTop: false, tabs: [currentTab()],
});
const windows = {
  WINDOW_ID_NONE: -1,
  WINDOW_ID_CURRENT: -2,
  get: api(windowInfo),
  getCurrent: api(windowInfo),
  getLastFocused: api(windowInfo),
  getAll: api(() => [windowInfo()]),
  create: api((d = {}) => { if (d.url) navigateTab(listOf(d.url)[0]); return windowInfo(); }),
  update: api(windowInfo),
  remove: api(() => {}),
  ...events('onCreated', 'onRemoved', 'onFocusChanged', 'onBoundsChanged'),
};

const alarmTimers = new Map();
const publicAlarm = (a) => ({ name: a.name, scheduledTime: a.scheduledTime, periodInMinutes: a.periodInMinutes });
const alarms = {
  create: api((...args) => {
    const name = typeof args[0] === 'string' ? args.shift() : '';
    const o = args[0] || {};
    const old = alarmTimers.get(name);
    if (old) clearTimeout(old.timer);
    const period = o.periodInMinutes ? o.periodInMinutes * 60000 : 0;
    const delay = o.when !== undefined ? Math.max(0, o.when - Date.now())
      : o.delayInMinutes !== undefined ? o.delayInMinutes * 60000 : period;
    const alarm = { name, scheduledTime: Date.now() + delay, periodInMinutes: o.periodInMinutes };
    const ring = () => {
      if (period) {
        alarm.scheduledTime = Date.now() + period;
        alarm.timer = setTimeout(ring, period);
      } else {
        alarmTimers.delete(name);
      }
      alarms.onAlarm._fire(publicAlarm(alarm));
    };
    alarm.timer = setTimeout(ring, delay);
    alarmTimers.set(name, alarm);
  }),
  get: api((name = '') => { const a = alarmTimers.get(name); return a ? publicAlarm(a) : undefined; }),
  getAll: api(() => [...alarmTimers.values()].map(publicAlarm)),
  clear: api((name = '') => {
    const a = alarmTimers.get(name);
    if (a) { clearTimeout(a.timer); alarmTimers.delete(name); }
    return !!a;
  }),
  clearAll: api(() => {
    for (const a of alarmTimers.values()) clearTimeout(a.timer);
    const had = alarmTimers.size > 0;
    alarmTimers.clear();
    return had;
  }),
  onAlarm: ev(),
};

const action = (() => {
  const state = { badgeText: '', title: info.name || '', popup: '', color: [0, 0, 0, 0] };
  return {
    setBadgeText: api((d = {}) => { state.badgeText = String(d.text ?? ''); }),
    getBadgeText: api(() => state.badgeText),
    setBadgeBackgroundColor: api((d = {}) => { state.color = d.color; }),
    getBadgeBackgroundColor: api(() => state.color),
    setBadgeTextColor: api(() => {}),
    setTitle: api((d = {}) => { state.title = String(d.title ?? ''); }),
    getTitle: api(() => state.title),
    setIcon: api(() => {}),
    setPopup: api((d = {}) => { state.popup = String(d.popup ?? ''); }),
    getPopup: api(() => state.popup),
    enable: api(() => {}), disable: api(() => {}), show: api(() => {}), hide: api(() => {}),
    isEnabled: api(() => true),
    openPopup: api(() => {}),
    getUserSettings: api(() => ({ isOnToolbar: true })),
    ...events('onClicked', 'onUserSettingsChanged'),
  };
})();

let menuId = 1;
const contextMenus = {
  create(props = {}, callback) {
    const id = props.id ?? menuId++;
    if (typeof callback === 'function') setTimeout(callback, 0);
    return id;
  },
  update: api(() => {}), remove: api(() => {}), removeAll: api(() => {}), refresh: api(() => {}),
  ...events('onClicked', 'onShown', 'onHidden'),
  ContextType: { ALL: 'all', PAGE: 'page', SELECTION: 'selection', LINK: 'link', EDITABLE: 'editable', IMAGE: 'image', ACTION: 'action' },
};

let notificationId = 1;
const notifications = {
  create: api((...args) => {
    const id = (typeof args[0] === 'string' ? args.shift() : '') || 'vasco-' + notificationId++;
    const o = args[0] || {};
    console.info(`[notification] ${o.title || ''}: ${o.message || ''}`);
    return id;
  }),
  update: api(() => true), clear: api(() => true), getAll: api(() => ({})), getPermissionLevel: api(() => 'granted'),
  ...events('onClicked', 'onClosed', 'onButtonClicked', 'onShowSettings', 'onPermissionLevelChanged'),
};

const isOrigin = (p) => String(p).includes('://') || p === '<all_urls>';
const permissions = {
  contains: api(() => true),
  request: api(() => true),
  remove: api(() => true),
  getAll: api(() => ({
    permissions: listOf(manifest.permissions).filter((p) => !isOrigin(p)),
    origins: listOf(manifest.host_permissions).concat(listOf(manifest.permissions).filter(isOrigin)),
  })),
  ...events('onAdded', 'onRemoved'),
};

const frame = () => ({ frameId: 0, parentFrameId: -1, documentId: '1', url: currentTab().url, errorOccurred: false });
const webNavigation = {
  getFrame: api(frame),
  getAllFrames: api(() => [frame()]),
  ...events('onBeforeNavigate', 'onCommitted', 'onDOMContentLoaded', 'onCompleted', 'onErrorOccurred',
            'onHistoryStateUpdated', 'onReferenceFragmentUpdated', 'onCreatedNavigationTarget', 'onTabReplaced'),
};
const webRequest = {
  handlerBehaviorChanged: api(() => {}),
  ...events('onBeforeRequest', 'onBeforeSendHeaders', 'onSendHeaders', 'onHeadersReceived', 'onAuthRequired',
            'onResponseStarted', 'onBeforeRedirect', 'onCompleted', 'onErrorOccurred'),
};
const declarativeNetRequest = {
  updateDynamicRules: api(() => {}), getDynamicRules: api(() => []),
  updateSessionRules: api(() => {}), getSessionRules: api(() => []),
  updateEnabledRulesets: api(() => {}), getEnabledRulesets: api(() => []),
  updateStaticRules: api(() => {}), getDisabledRuleIds: api(() => []),
  getAvailableStaticRuleCount: api(() => 30000), isRegexSupported: api(() => ({ isSupported: true })),
  setExtensionActionOptions: api(() => {}), getMatchedRules: api(() => ({ rulesMatchedInfo: [] })),
  testMatchOutcome: api(() => ({ matchedRules: [] })),
  MAX_NUMBER_OF_DYNAMIC_RULES: 30000, MAX_NUMBER_OF_SESSION_RULES: 5000, MAX_NUMBER_OF_REGEX_RULES: 1000,
  MAX_NUMBER_OF_ENABLED_STATIC_RULESETS: 50, GUARANTEED_MINIMUM_STATIC_RULES: 30000, DYNAMIC_RULESET_ID: '_dynamic',
  onRuleMatchedDebug: ev(),
};
const selfInfo = () => ({
  id: info.id, name: info.name, version: info.version, enabled: true, type: 'extension',
  installType: 'development', mayDisable: true, permissions: listOf(manifest.permissions).filter((p) => !isOrigin(p)),
});
const extensionNamespace = {
  getURL: runtime.getURL,
  inIncognitoContext: false,
  getBackgroundPage: () => null,
  getViews: () => [],
  isAllowedIncognitoAccess: api(() => false),
  isAllowedFileSchemeAccess: api(() => false),
  sendMessage: runtime.sendMessage,
  onMessage: runtime.onMessage,
  get lastError() { return lastError || undefined; },
};

let chrome;
if (role === 'content') {
  chrome = {
    runtime: {
      id: runtime.id,
      get lastError() { return lastError || undefined; },
      getManifest: runtime.getManifest,
      getURL: runtime.getURL,
      sendMessage: runtime.sendMessage,
      connect: runtime.connect,
      onMessage: runtime.onMessage,
      onConnect: runtime.onConnect,
    },
    storage,
    i18n,
    extension: { getURL: runtime.getURL, inIncognitoContext: false },
  };
} else {
  chrome = {
    runtime, storage, i18n, tabs, windows, alarms, scripting, permissions, notifications,
    action, browserAction: action, pageAction: action, contextMenus, menus: contextMenus,
    webNavigation, webRequest, declarativeNetRequest, extension: extensionNamespace,
    cookies: { get: api(() => null), getAll: api(() => []), set: api(() => null), remove: api(() => null),
               getAllCookieStores: api(() => [{ id: '0', tabIds: [1] }]), onChanged: ev() },
    commands: {
      getAll: api(() => Object.entries(manifest.commands || {}).map(([name, c]) => ({ name, description: (c && c.description) || '', shortcut: '' }))),
      onCommand: ev(),
    },
    management: { getSelf: api(selfInfo), getAll: api(() => [selfInfo()]), ...events('onEnabled', 'onDisabled', 'onInstalled', 'onUninstalled') },
    idle: { queryState: api(() => 'active'), setDetectionInterval() {}, onStateChanged: ev() },
    offscreen: { createDocument: api(() => {}), closeDocument: api(() => {}), hasDocument: api(() => false),
                 Reason: { DOM_PARSER: 'DOM_PARSER', CLIPBOARD: 'CLIPBOARD', AUDIO_PLAYBACK: 'AUDIO_PLAYBACK' } },
    sidePanel: { setOptions: api(() => {}), getOptions: api(() => ({})), setPanelBehavior: api(() => {}),
                 getPanelBehavior: api(() => ({})), open: api(() => {}) },
    sidebarAction: { setPanel: api(() => {}), getPanel: api(() => ''), setTitle: api(() => {}), open: api(() => {}),
                     close: api(() => {}), isOpen: api(() => false), toggle: api(() => {}) },
    downloads: { download: api(() => { throw new Error('downloads are not supported by Vasco'); }),
                 search: api(() => []), ...events('onCreated', 'onChanged', 'onErased') },
    bookmarks: { getTree: api(() => [{ id: '0', title: '', children: [] }]), search: api(() => []), get: api(() => []),
                 ...events('onCreated', 'onRemoved', 'onChanged', 'onMoved') },
    history: { search: api(() => []), getVisits: api(() => []), addUrl: api(() => {}), deleteUrl: api(() => {}),
               ...events('onVisited', 'onVisitRemoved') },
    topSites: { get: api(() => []) },
  };
}
const defineGlobal = (name, value) => Object.defineProperty(g, name, { value, writable: true, configurable: true });
defineGlobal('chrome', chrome);
defineGlobal('browser', chrome);

g.__vasco_ext_deliver = (kind, id, json, source, extra) => {
  switch (kind) {
    case 'reply':
    case 'reply-error': {
      const p = pending.get(id);
      if (!p) return;
      pending.delete(id);
      if (kind === 'reply-error') p.reject(new Error(json));
      else p.resolve(json ? JSON.parse(json).r : undefined);
      return;
    }
    case 'message':
      dispatchMessage(runtime.onMessage, JSON.parse(json).m, senderFor(source, extra), source, id);
      return;
    case 'connect': {
      const key = source + '#' + id;
      const port = makePort(JSON.parse(json).name, source, -id, senderFor(source, extra), () => accepted.delete(key));
      accepted.set(key, port);
      runtime.onConnect._fire(port);
      return;
    }
    case 'port':
    case 'disconnect': {
      const key = source + '#' + id;
      const port = id < 0 ? opened.get(-id) : accepted.get(key);
      if (!port) return;
      if (kind === 'port') {
        port.onMessage._fire(JSON.parse(json).m, port);
        return;
      }
      port._closed = true;
      if (id < 0) opened.delete(-id); else accepted.delete(key);
      if (json) withLastError(json, () => port.onDisconnect._fire(port));
      else port.onDisconnect._fire(port);
      return;
    }
    case 'storage': {
      const changes = JSON.parse(json);
      storage.onChanged._fire(changes, extra);
      if (storage[extra]) storage[extra].onChanged._fire(changes);
      return;
    }
    case 'event': {
      const { name, args } = JSON.parse(json);
      let target = chrome;
      for (const part of String(name).split('.')) target = target ? target[part] : undefined;
      if (target instanceof ExtEvent) target._fire(...(args || []));
      return;
    }
    case 'exec': {
      const reply = (value) => X.ext_send(source, 'reply', id, JSON.stringify({ r: value === undefined ? null : value }));
      const fail = (e) => X.ext_send(source, 'reply-error', id, errorText(e));
      try {
        Promise.resolve((0, eval)(JSON.parse(json).code)).then(reply, fail);
      } catch (e) {
        fail(e);
      }
      return;
    }
    default:
  }
};

if (role === 'background') {
  const fileOf = (u) => {
    const href = new URL(String(u), g.location.href).href;
    return href.startsWith(baseUrl) ? href.slice(baseUrl.length).split('?')[0] : null;
  };
  g.importScripts = (...urls) => {
    for (const u of urls) {
      const file = fileOf(u);
      const code = file === null ? null : X.ext_file(file);
      if (code === null) throw new Error(`importScripts: cannot load ${u}`);
      (0, eval)(code);
    }
  };
  class ExtendableEvent extends Event {
    constructor(type, init) { super(type, init); this._promises = []; }
    waitUntil(promise) { this._promises.push(promise); }
  }
  g.ExtendableEvent = ExtendableEvent;
  g.clients = {
    matchAll: () => Promise.resolve([]), claim: () => Promise.resolve(), get: () => Promise.resolve(undefined),
    openWindow: (url) => { navigateTab(url); return Promise.resolve(null); },
  };
  g.registration = {
    scope: baseUrl, active: { state: 'activated' },
    showNotification: (title, o = {}) => notifications.create({ title, message: o.body || '' }),
    getNotifications: () => Promise.resolve([]),
    unregister: () => Promise.resolve(false),
    update: () => Promise.resolve(),
  };
  g.skipWaiting = () => Promise.resolve();
  if (manifest.background && manifest.background.service_worker && !manifest.background.scripts) {
    g.addEventListener('load', () => {
      g.dispatchEvent(new ExtendableEvent('install'));
      g.dispatchEvent(new ExtendableEvent('activate'));
    });
  }
}
})();
)JS";
