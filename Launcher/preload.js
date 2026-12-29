'use strict';
const { contextBridge, ipcRenderer, webUtils } = require('electron');

const call = async (ch, ...a) => {
  const r = await ipcRenderer.invoke(ch, ...a);
  if (!r.ok) throw new Error(r.error);
  return r.value;
};
const on = (ch) => (fn) => {
  const h = (_e, v) => fn(v);
  ipcRenderer.on(ch, h);
  return () => ipcRenderer.removeListener(ch, h);
};

contextBridge.exposeInMainWorld('bfr', {
  state: () => call('state'),
  pick: (id, kind) => call('pick', id, kind),
  identify: (id, file) => call('identify', id, file),
  pathOf: (file) => webUtils.getPathForFile(file),
  install: (id, opts) => call('install', id, opts),
  cancel: () => call('cancel'),
  play: (id) => call('play', id),
  bc2Save: (reset) => call('bc2Save', !!reset),
  bc2Uncapped: () => call('bc2Uncapped'),
  stop: (id) => call('stop', id),
  open: (id, which) => call('open', id, which),
  settings: (id) => call('settings', id),
  setSettings: (id, v) => call('setSettings', id, v),
  action: (id, a) => call('action', id, a),
  prefs: (p) => call('prefs', p),
  tools: (ids) => call('tools', ids),
  win: (w) => call('win', w),
  external: (u) => call('external', u),
  servers: (id) => call('servers', id),
  join: (id, server) => call('join', id, server),
  hostInfo: (id) => call('hostInfo', id),
  hostStart: (id, form) => call('hostStart', id, form),
  hostStop: (id) => call('hostStop', id),
  hostSend: (id, line) => call('hostSend', id, line),
  testMaster: (url) => call('testMaster', url),
  dlc: (id) => call('dlc', id),
  dlcPick: (id, kind) => call('dlcPick', id, kind),
  dlcInstall: (id, source) => call('dlcInstall', id, source),
  dlcEnable: (id, pkg, on) => call('dlcEnable', id, pkg, on),
  dlcRemove: (id, pkg) => call('dlcRemove', id, pkg),
  onHost: on('host'),
  onJob: on('job'),
  onState: on('state'),
  onToast: on('toast'),
  onWindow: on('window'),
});
