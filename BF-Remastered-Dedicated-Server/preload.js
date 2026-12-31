'use strict';
const { contextBridge, ipcRenderer } = require('electron');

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

let activeId = '';

const api = {
  info: async (id) => {
    const v = await call('info', id);
    if (v && v.id) activeId = v.id;
    return v;
  },
  status: () => call('status', activeId),
  refreshMaps: () => call('refreshMaps'),
  savePlan: (p) => call('savePlan', activeId, p),
  start: (p) => call('start', activeId, p),
  stop: () => call('stop', activeId),
  startById: (id, p) => call('start', id, p),
  stopById: (id) => call('stop', id),
  order: (line) => call('order', activeId, line),
  masterSave: (opts) => call('masterSave', activeId, opts),
  masterDelete: (gone) => call('masterDelete', activeId, gone),
  masterUse: (value) => call('masterUse', activeId, value),
  masterTest: (address) => call('masterTest', address),
  adminList: () => call('adminList', activeId),
  adminLookup: (name) => call('adminLookup', activeId, name),
  adminChange: (g) => call('adminChange', activeId, g),
  progressionList: () => call('progressionList', activeId),
  progressionEdit: (player, edit) => call('progressionEdit', activeId, player, edit),
  progressionReset: () => call('progressionReset', activeId),
  open: (which) => call('open', activeId, which),
  createServer: () => call('createServer'),
  duplicateServer: (id) => call('duplicateServer', id || activeId),
  renameServer: (id, label) => call('renameServer', id || activeId, label),
  deleteServer: (id) => call('deleteServer', id || activeId),
  setActive: (id) => { activeId = id; return call('setActive', id); },
  pick: (opts) => call('pick', opts),
  setGameFolder: (folder) => call('setGameFolder', folder),
  gameCheckSource: (source) => call('gameCheckSource', source),
  gameInstall: (kind, source) => call('gameInstall', kind, source),
  gameInstallStatus: () => call('gameInstallStatus'),
  gameInstallCancel: () => call('gameInstallCancel'),
  setMapPackEnabled: (folderName, enabled) => call('setMapPackEnabled', folderName, enabled),
  external: (url) => call('external', url),
  win: (a) => call('win', a),
  onLog: on('log'),
  onServer: on('server'),
  onWindow: on('window'),
};

contextBridge.exposeInMainWorld('ds', api);
