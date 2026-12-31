'use strict';
// Portable data folder: config.json (game folder) and servers.json plus one folder per server instance.
const fs = require('fs');
const path = require('path');
const util = require('./util');
const planMod = require('./plan');

function dataDir() {
  const arg = process.argv.find((a) => a.startsWith('--data='));
  if (arg) return path.resolve(arg.slice('--data='.length));
  if (process.env.BF_DEDICATED_DATA) return path.resolve(process.env.BF_DEDICATED_DATA);
  if (process.env.PORTABLE_EXECUTABLE_DIR) return path.join(process.env.PORTABLE_EXECUTABLE_DIR, 'data');
  if (process.defaultApp) return path.join(__dirname, '..', 'data');
  return path.join(path.dirname(process.execPath), 'data');
}

const DATA = dataDir();
const CONFIG_FILE = path.join(DATA, 'config.json');
const SERVERS_FILE = path.join(DATA, 'servers.json');
const SERVERS_ROOT = path.join(DATA, 'servers');

let config = null;
let state = null;

function readJson(file, fallback) {
  try {
    const text = fs.readFileSync(file, 'utf8');
    if (text.length > (2 << 20)) return fallback;
    const v = JSON.parse(text);
    return v && typeof v === 'object' ? v : fallback;
  } catch { return fallback; }
}

function writeJson(file, value) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  const tmp = file + '.tmp';
  fs.writeFileSync(tmp, JSON.stringify(value, null, 2) + '\n');
  try { fs.renameSync(tmp, file); } catch {
    fs.writeFileSync(file, JSON.stringify(value, null, 2) + '\n');
    try { fs.unlinkSync(tmp); } catch {}
  }
}

function cleanLabel(raw) {
  let out = '';
  for (const ch of String(raw == null ? '' : raw)) {
    const c = ch.charCodeAt(0);
    if (c < 32 || c > 126) continue;
    out += ch;
    if (out.length >= 40) break;
  }
  return out.trim();
}

function loadConfig() {
  if (config) return config;
  const raw = readJson(CONFIG_FILE, {});
  config = { gameFolder: typeof raw.gameFolder === 'string' ? raw.gameFolder.trim() : '' };
  return config;
}

function saveConfig() {
  try { writeJson(CONFIG_FILE, config || { gameFolder: '' }); } catch {}
}

function loadState() {
  if (state) return state;
  fs.mkdirSync(SERVERS_ROOT, { recursive: true });
  const raw = readJson(SERVERS_FILE, {});
  const list = [];
  const seen = new Set();
  for (const s of Array.isArray(raw.servers) ? raw.servers : []) {
    const id = String(s && s.id || '');
    if (!/^[A-Za-z0-9_-]{1,24}$/.test(id) || seen.has(id)) continue;
    seen.add(id);
    list.push({
      id,
      label: cleanLabel(s.label) || `Server ${list.length + 1}`,
      createdAt: Number(s.createdAt) || Date.now(),
    });
    if (list.length >= 32) break;
  }
  if (!list.length) list.push({ id: 's1', label: 'Server 1', createdAt: Date.now() });
  state = {
    version: 1,
    activeId: list.some((s) => s.id === raw.activeId) ? raw.activeId : list[0].id,
    legacyMigrated: !!raw.legacyMigrated,
    servers: list,
  };
  try { writeJson(SERVERS_FILE, state); } catch {}
  return state;
}

function saveState() {
  if (!state) return;
  try { writeJson(SERVERS_FILE, state); } catch {}
}

function init(legacyRoot) {
  loadConfig();
  const st = loadState();
  if (!st.legacyMigrated) {
    st.legacyMigrated = true;
    try { migrateLegacy(legacyRoot); } catch {}
    saveState();
  }
}

function migrateLegacy(legacyRoot) {
  if (!legacyRoot) return;
  const legacy = path.join(legacyRoot, 'Games', 'bfbc2', 'server');
  const first = state.servers[0];
  if (!first || !util.isDir(legacy)) return;
  const target = folder(first.id);
  fs.mkdirSync(target, { recursive: true });
  if (util.exists(path.join(target, 'plan.txt'))) return;
  for (const name of ['plan.txt', 'admins.txt', 'progression.txt', 'server.log']) {
    const from = path.join(legacy, name);
    if (util.isFile(from)) {
      try { fs.copyFileSync(from, path.join(target, name)); } catch {}
    }
  }
}

function list() {
  return loadState().servers.map((s) => ({ ...s }));
}

function get(id) {
  return loadState().servers.find((s) => s.id === id) || null;
}

function requireServer(id) {
  const s = get(id);
  if (!s) throw new Error('That server no longer exists.');
  return s;
}

function folder(id) {
  const s = get(id);
  if (!s) throw new Error('That server no longer exists.');
  return path.join(SERVERS_ROOT, s.id);
}

function files(id) {
  const dir = folder(id);
  return {
    dir,
    plan: path.join(dir, 'plan.txt'),
    status: path.join(dir, 'status.txt'),
    master: path.join(dir, 'master.txt'),
    orders: path.join(dir, 'orders.txt'),
    ordersNow: path.join(dir, 'orders.now'),
    admins: path.join(dir, 'admins.txt'),
    requests: path.join(dir, 'admin-requests.txt'),
    progression: path.join(dir, 'progression.txt'),
    log: path.join(dir, 'server.log'),
    oldLog: path.join(dir, 'server.old.log'),
    userdata: path.join(dir, 'userdata'),
  };
}

function idOfFolder(dir) {
  const norm = path.resolve(dir).toLowerCase();
  for (const s of loadState().servers) {
    if (path.resolve(folder(s.id)).toLowerCase() === norm) return s.id;
  }
  return '';
}

function activeId() {
  return loadState().activeId;
}

function setActive(id) {
  const st = loadState();
  if (get(id)) st.activeId = id;
  saveState();
  return st.activeId;
}

function nextLabel(base) {
  const labels = new Set(list().map((s) => s.label.toLowerCase()));
  let stem = cleanLabel(base) || 'Server';
  let n = 1;
  let label = stem;
  while (labels.has(label.toLowerCase())) {
    n++;
    label = `${stem} ${n}`.slice(0, 40);
  }
  return label;
}

function newId() {
  const ids = new Set(list().map((s) => s.id));
  for (let i = 1; i < 100000; i++) {
    const id = `s${i}`;
    if (!ids.has(id) && !util.exists(path.join(SERVERS_ROOT, id))) return id;
  }
  return `s${Date.now().toString(36)}`;
}

function create(planOverride) {
  const st = loadState();
  const id = newId();
  const label = nextLabel(`Server ${st.servers.length + 1}`);
  const dir = path.join(SERVERS_ROOT, id);
  fs.mkdirSync(dir, { recursive: true });
  const plan = planMod.limit({ ...planMod.defaults(), ...(planOverride || {}), name: label });
  planMod.saveFile(path.join(dir, 'plan.txt'), plan);
  const entry = { id, label, createdAt: Date.now() };
  st.servers.push(entry);
  st.activeId = id;
  saveState();
  return { ...entry };
}

function readPlan(id) {
  return planMod.loadFile(files(id).plan, { hostFile: false });
}

function duplicate(id) {
  const src = requireServer(id);
  const st = loadState();
  const plan = readPlan(id);
  const newFolderId = newId();
  const label = nextLabel(`${src.label} copy`);
  const used = new Set();
  for (const s of st.servers) {
    const p = readPlan(s.id);
    used.add(p.port);
    used.add(p.beacon);
  }
  let port = plan.port;
  while (used.has(port)) port++;
  if (port > 65535) port = 19567;
  let beacon = plan.beacon;
  while (used.has(beacon) || beacon === port) beacon++;
  if (beacon > 65535) beacon = 19432;
  if (beacon === port) beacon = port === 65535 ? port - 1 : port + 1;
  const dir = path.join(SERVERS_ROOT, newFolderId);
  fs.mkdirSync(dir, { recursive: true });
  const copy = planMod.limit({ ...plan, name: label, port, beacon });
  planMod.saveFile(path.join(dir, 'plan.txt'), copy);
  for (const name of ['admins.txt', 'progression.txt']) {
    const from = path.join(folder(id), name);
    if (util.isFile(from)) {
      try { fs.copyFileSync(from, path.join(dir, name)); } catch {}
    }
  }
  const entry = { id: newFolderId, label, createdAt: Date.now() };
  st.servers.push(entry);
  st.activeId = newFolderId;
  saveState();
  return { ...entry };
}

function rename(id, rawLabel, planName) {
  const entry = requireServer(id);
  const label = cleanLabel(rawLabel);
  if (!label) throw new Error('Give the server a name.');
  entry.label = label;
  saveState();
  if (planName !== undefined) {
    const plan = readPlan(id);
    planMod.saveFile(files(id).plan, { ...plan, name: planName });
  }
  return { ...entry };
}

function remove(id) {
  const st = loadState();
  if (!get(id)) throw new Error('That server no longer exists.');
  if (st.servers.length <= 1) throw new Error('Keep at least one server. Create another one before deleting this one.');
  util.removePath(folder(id));
  st.servers = st.servers.filter((s) => s.id !== id);
  if (st.activeId === id) st.activeId = st.servers[0].id;
  saveState();
  return { activeId: st.activeId, servers: list() };
}

function getConfig() {
  return { ...loadConfig() };
}

function setGameFolder(folderPath) {
  const cfg = loadConfig();
  cfg.gameFolder = folderPath ? path.resolve(folderPath) : '';
  saveConfig();
  return { ...cfg };
}

module.exports = {
  DATA, CONFIG_FILE, SERVERS_FILE, SERVERS_ROOT,
  init, list, get, requireServer, folder, files, idOfFolder, activeId, setActive,
  create, duplicate, rename, remove, readPlan, getConfig, setGameFolder,
};
