'use strict';
// BF Remastered Dedicated Server: standalone Electron front end for BFBC2 Remastered dedicated servers.
const { app, BrowserWindow, ipcMain, shell, dialog } = require('electron');
const fs = require('fs');
const os = require('os');
const path = require('path');
const util = require('./lib/util');
const planMod = require('./lib/plan');
const mastersMod = require('./lib/masters');
const maps = require('./lib/maps');
const adminMod = require('./lib/admin');
const progressMod = require('./lib/progression');
const server = require('./lib/server');
const resources = require('./lib/resources');
const instances = require('./lib/instances');
const gamefiles = require('./lib/gamefiles');

function resolveDefaultRoot() {
  const exeDir = process.env.PORTABLE_EXECUTABLE_DIR || path.dirname(process.execPath);
  const candidates = [];
  if (process.env.BF_RECOMP_ROOT) candidates.push(process.env.BF_RECOMP_ROOT);
  const arg = process.argv.find((a) => a.startsWith('--root='));
  if (arg) candidates.push(arg.slice('--root='.length));
  if (app.isPackaged) {
    let dir = exeDir;
    candidates.push(dir);
    for (let i = 0; i < 4; i++) { dir = path.dirname(dir); candidates.push(dir); }
    candidates.push(path.resolve(__dirname, '..'));
  } else candidates.push(path.resolve(__dirname, '..'));
  for (const c of candidates) {
    try { if (c && util.exists(path.join(c, 'Games', 'bfbc2'))) return path.resolve(c); } catch {}
  }
  return app.isPackaged ? exeDir : path.resolve(__dirname, '..');
}

const DEFAULT_ROOT = resolveDefaultRoot();
const DEFAULT_GAME_FOLDER = path.join(DEFAULT_ROOT, 'Games', 'bfbc2');
instances.init(DEFAULT_ROOT);
let win = null;

const send = (ch, v) => { if (win && !win.isDestroyed()) win.webContents.send(ch, v); };
server.setEmitter((ch, v) => {
  if (!v || !v.folder) return;
  const id = instances.idOfFolder(v.folder);
  if (!id) return;
  if (ch === 'log') send('log', { id, lines: v.lines });
  else if (ch === 'server') send('server', { id, server: v.snapshot });
});

function activeId() { return instances.activeId(); }
function resolveId(id) {
  if (id && instances.get(id)) return id;
  return activeId();
}
function requireId(id) {
  instances.requireServer(id);
  return id;
}

function gameFolder() {
  const cfg = instances.getConfig();
  if (cfg.gameFolder) return cfg.gameFolder;
  return DEFAULT_GAME_FOLDER;
}

function gameFolderIsCustom() {
  return !!instances.getConfig().gameFolder;
}

function srvFolder(id) { return instances.folder(id); }
function srvFiles(id) { return instances.files(id); }

function anyRunning() {
  for (const s of instances.list()) {
    if (server.isRunning(instances.folder(s.id))) return s;
  }
  return null;
}

function readPlanForUi(id) {
  const folder = srvFolder(id);
  const game = gameFolder();
  const plan = planMod.loadFile(srvFiles(id).plan, { hostFile: false });
  plan.dedicated = true;
  const masters = mastersMod.readMasters(game);
  if (!plan.master) plan.master = masters.length ? masters[0] : mastersMod.NO_MASTER;
  if (plan.master !== mastersMod.NO_MASTER && !masters.some((m) => mastersMod.sameMaster(m, plan.master))) {
    masters.push(plan.master);
    mastersMod.saveMasters(game, masters);
  }
  return plan;
}

function savePlanFor(id, p) {
  p = { ...p, dedicated: true };
  const game = gameFolder();
  if (!p.master) {
    const masters = mastersMod.readMasters(game);
    p.master = masters.length ? masters[0] : mastersMod.NO_MASTER;
  }
  p = planMod.limit(p);
  p.start = Math.min(p.start, Math.max(1, planMod.playersOf(p)));
  if (!planMod.saveFile(srvFiles(id).plan, p)) throw new Error(`The server's folder could not be written: ${srvFiles(id).dir}`);
  return p;
}

function weaponSetsInfo(game) {
  const avail = maps.weaponAvailability(game);
  return planMod.WEAPON_SETS.map((w) => ({
    id: w.id,
    name: w.name,
    available: !!(avail[w.id] && avail[w.id].available),
    why: avail[w.id] ? avail[w.id].why : '',
  }));
}

function mapsInfo(game) {
  const levels = maps.installedLevels(game);
  return {
    levels,
    kinds: maps.KINDS.map((k) => ({
      ...k,
      count: levels.filter((l) => maps.shows(k, l.id, l.mode, l.name)).length,
    })),
    diagnostics: maps.diagnostics(game),
    weaponSets: weaponSetsInfo(game),
  };
}

function serverSummary(s) {
  const folder = instances.folder(s.id);
  const plan = instances.readPlan(s.id);
  const snap = server.status(folder);
  return {
    id: s.id, label: s.label, name: plan.name, port: plan.port, beacon: plan.beacon,
    maxPlayers: plan.players, maps: plan.maps.length,
    running: snap.running, external: snap.external, state: snap.state, map: snap.map,
    players: snap.players, bots: snap.bots, rosterPeople: snap.roster_people, rosterBots: snap.roster_bots,
    engineSlots: snap.engine_slots, seconds: snap.seconds,
    memoryMb: plan.memory_mb || 0, cores: plan.cpu_cores || [],
  };
}

function serversSummary() {
  return instances.list().map(serverSummary);
}

function systemInfo() {
  let totalMemMb = 0;
  try { totalMemMb = Math.round(os.totalmem() / (1024 * 1024)); } catch {}
  return {
    cores: resources.coreCount(),
    totalMemMb,
    hostname: (() => { try { return os.hostname(); } catch { return ''; } })(),
    platform: process.platform,
  };
}

function info(rawId) {
  const id = resolveId(rawId);
  instances.setActive(id);
  const folder = srvFolder(id);
  const game = gameFolder();
  const plan = readPlanForUi(id);
  const entry = instances.requireServer(id);
  return {
    id,
    label: entry.label,
    root: DEFAULT_ROOT,
    dataFolder: instances.DATA,
    version: app.getVersion(),
    gameFolder: game,
    defaultGameFolder: DEFAULT_GAME_FOLDER,
    gameFolderCustom: gameFolderIsCustom(),
    serverFolder: folder,
    paths: maps.paths(game),
    plan,
    masters: mastersMod.readMasters(game),
    usualMaster: mastersMod.USUAL_MASTER,
    noMaster: mastersMod.NO_MASTER,
    admin: adminMod.list(folder),
    server: server.status(folder),
    logs: server.tailLog(folder, 400),
    addresses: util.lanAddresses(),
    servers: serversSummary(),
    system: systemInfo(),
    install: gamefiles.status(),
    constants: {
      skies: planMod.SKIES, rules: planMod.RULES, difficulties: planMod.DIFFICULTIES, skills: planMod.SKILLS,
      standardSlots: planMod.STANDARD_SLOTS, maxSlots: planMod.MAX_SLOTS, maxFill: planMod.MAX_FILL,
      playerSteps: planMod.PLAYER_STEPS, squadPlayerSteps: planMod.SQUAD_PLAYER_STEPS, onslaughtPlayerSteps: planMod.ONSLAUGHT_PLAYER_STEPS,
      botSteps: planMod.BOT_STEPS, ticketSteps: planMod.TICKET_STEPS, rateSteps: planMod.RATE_STEPS,
      xpSteps: planMod.XP_STEPS, kickSteps: planMod.KICK_STEPS, healthSteps: planMod.HEALTH_STEPS,
    },
    ...mapsInfo(game),
  };
}

function status(rawId) {
  const id = requireId(rawId);
  const folder = srvFolder(id);
  return {
    server: server.status(folder),
    admin: adminMod.list(folder),
    running: server.isRunning(folder),
    servers: serversSummary(),
  };
}

function cleanMasterText(text) {
  let out = '';
  for (const ch of String(text == null ? '' : text)) {
    const c = ch.charCodeAt(0);
    if (c > 32 && c < 127 && ch !== '"' && ch !== '|') out += ch;
    if (out.length >= 120) break;
  }
  return out;
}

function masterSave(id, { text: rawText, old: rawOld } = {}) {
  const folder = srvFolder(id);
  const game = gameFolder();
  const text = cleanMasterText(rawText);
  const old = rawOld == null ? '' : String(rawOld);
  if (!text || !mastersMod.masterAddress(text)) {
    throw new Error('Type an address like 1.2.3.4:27787 or list.example.com.');
  }
  const list = mastersMod.readMasters(game);
  const taken = list.find((m) => mastersMod.sameMaster(m, text));
  if (taken && !mastersMod.sameMaster(taken, old)) throw new Error(`${text} is on the list already.`);
  const plan = readPlanForUi(id);
  const busy = server.isRunning(folder);
  const oldAt = old ? list.findIndex((m) => mastersMod.sameMaster(m, old)) : -1;
  if (oldAt >= 0) {
    const used = mastersMod.sameMaster(list[oldAt], plan.master);
    if (used && busy) throw new Error('Stop the server before changing its settings.');
    list[oldAt] = text;
    if (used) savePlanFor(id, { ...plan, master: text });
  } else {
    if (list.length >= 30) throw new Error('The list already holds 30 master servers.');
    list.push(text);
    if (plan.master === mastersMod.NO_MASTER && !busy) {
      savePlanFor(id, { ...plan, master: text });
      plan.master = text;
    }
  }
  const saved = mastersMod.saveMasters(game, list);
  if (!saved) throw new Error('Could not save the master server list.');
  return { masters: saved, plan: readPlanForUi(id) };
}

function masterDelete(id, gone) {
  const folder = srvFolder(id);
  const game = gameFolder();
  gone = String(gone == null ? '' : gone);
  const list = mastersMod.readMasters(game);
  const at = list.indexOf(gone);
  if (at < 0) throw new Error('That master server is not on the list.');
  const plan = readPlanForUi(id);
  const used = mastersMod.sameMaster(gone, plan.master);
  if (used && server.isRunning(folder)) throw new Error('Stop the server before changing its settings.');
  list.splice(at, 1);
  const saved = mastersMod.saveMasters(game, list);
  if (!saved) throw new Error('Could not save the master server list.');
  if (used) savePlanFor(id, { ...plan, master: list.length ? list[0] : mastersMod.NO_MASTER });
  return { masters: saved, plan: readPlanForUi(id) };
}

function masterUse(id, value) {
  const folder = srvFolder(id);
  const game = gameFolder();
  value = String(value == null ? '' : value);
  if (value !== mastersMod.NO_MASTER) {
    const list = mastersMod.readMasters(game);
    const hit = list.find((m) => m === value) || list.find((m) => mastersMod.sameMaster(m, value));
    if (!hit) throw new Error('That master server is not on the list.');
    value = hit;
  }
  if (server.isRunning(folder)) throw new Error('Stop the server before changing its settings.');
  const plan = readPlanForUi(id);
  const saved = savePlanFor(id, { ...plan, master: value });
  return { plan: saved, masters: mastersMod.readMasters(game) };
}

async function masterTest(address) {
  const text = String(address == null ? '' : address);
  try {
    const r = await mastersMod.testMaster(text);
    return { link: 'good', text: `Online, ${r.count} server${r.count === 1 ? '' : 's'} listed`, count: r.count };
  } catch (e) {
    const msg = String(e && e.message || e);
    if (msg.startsWith('The master server answered HTTP')) return { link: 'other', text: 'Does not list this game' };
    return { link: 'silent', text: 'No answer', detail: msg };
  }
}

function changeAdmin(id, grant) {
  const folder = srvFolder(id);
  const ok = adminMod.change(folder, grant);
  if (!ok) throw new Error("Request changed or could not be saved. Check the player's ID again.");
  return adminMod.list(folder);
}

function progressionList(id) {
  const folder = srvFolder(id);
  const h = progressMod.history(folder);
  return { ...h, busy: server.isRunning(folder) };
}

function progressionEdit(id, player, edit) {
  const folder = srvFolder(id);
  if (!['max', 'reset', 'delete'].includes(edit)) throw new Error('Unknown player record change.');
  const busy = server.isRunning(folder);
  const res = progressMod.editPlayer(folder, player, edit, busy);
  return { ...res, busy };
}

function progressionReset(id) {
  const folder = srvFolder(id);
  const busy = server.isRunning(folder);
  const res = progressMod.resetAll(folder, busy);
  if (res.ok) {
    const plan = readPlanForUi(id);
    const saved = savePlanFor(id, { ...plan, unlocks: 2 });
    res.plan = saved;
  }
  return { ...res, busy };
}

function openDir(id, which) {
  const f = srvFiles(id);
  let target = f.dir;
  if (which === 'log') target = f.log;
  else if (which === 'game') target = gameFolder();
  else if (which === 'data') target = instances.DATA;
  try { fs.mkdirSync(path.dirname(target), { recursive: true }); } catch {}
  if (which === 'log' && !util.exists(target)) { try { fs.writeFileSync(target, ''); } catch {} }
  if (which === 'game' && !util.exists(target)) { try { fs.mkdirSync(target, { recursive: true }); } catch {} }
  shell.openPath(target).then(() => {}, () => {});
  return true;
}

function setGameFolder(folderPath) {
  if (gamefiles.busy()) throw new Error('Wait for the current game files task to finish first.');
  const busy = anyRunning();
  if (busy) throw new Error(`Stop ${busy.label} before changing the game folder.`);
  const raw = String(folderPath == null ? '' : folderPath).trim();
  if (!raw) {
    instances.setGameFolder('');
    return { gameFolder: gameFolder(), custom: false };
  }
  const resolved = path.resolve(raw);
  if (!util.isDir(resolved)) throw new Error('That folder does not exist. Choose the folder that holds app, files, dlc and maps.');
  instances.setGameFolder(resolved);
  return { gameFolder: resolved, custom: true };
}

async function pickPath(opts) {
  if (!win || win.isDestroyed()) return '';
  const o = opts || {};
  const kind = o.kind === 'folder' ? 'openDirectory' : 'openFile';
  const properties = kind === 'openDirectory'
    ? ['openDirectory']
    : (o.multi ? ['openFile', 'multiSelections'] : ['openFile']);
  const options = { properties, title: typeof o.title === 'string' ? o.title : undefined };
  if (Array.isArray(o.filters) && o.filters.length) options.filters = o.filters;
  if (o.defaultPath && util.isDir(o.defaultPath)) options.defaultPath = o.defaultPath;
  const r = await dialog.showOpenDialog(win, options);
  if (r.canceled || !r.filePaths || !r.filePaths.length) return '';
  return o.multi ? r.filePaths : r.filePaths[0];
}

function createWindow() {
  win = new BrowserWindow({
    width: 1410, height: 900, minWidth: 1140, minHeight: 740, backgroundColor: '#0b0d10', show: false,
    title: 'BF Remastered Dedicated Server', icon: path.join(__dirname, 'icon.ico'), autoHideMenuBar: true, frame: false,
    webPreferences: { preload: path.join(__dirname, 'preload.js'), contextIsolation: true, nodeIntegration: false, sandbox: true },
  });
  win.removeMenu();
  win.loadFile(path.join(__dirname, 'ui', 'index.html'));
  win.once('ready-to-show', () => win.show());
  win.webContents.setWindowOpenHandler(({ url }) => { if (/^https?:/.test(url)) shell.openExternal(url); return { action: 'deny' }; });
  win.on('maximize', () => send('window', { maximized: true }));
  win.on('unmaximize', () => send('window', { maximized: false }));
}

const handle = (ch, fn) => ipcMain.handle(ch, async (_e, ...a) => {
  try { return { ok: true, value: await fn(...a) }; } catch (e) { return { ok: false, error: e && e.message ? e.message : String(e) }; }
});

handle('info', (id) => info(id));
handle('status', (id) => status(id));
handle('refreshMaps', () => mapsInfo(gameFolder()));
handle('savePlan', (id, p) => {
  const folder = srvFolder(requireId(id));
  if (server.isRunning(folder)) throw new Error('Stop the server before changing its settings.');
  return savePlanFor(id, p || {});
});
handle('start', async (id, p) => {
  requireId(id);
  const folder = srvFolder(id);
  if (server.isRunning(folder)) throw new Error('This server is still running. Stop it first.');
  const base = { ...(p || readPlanForUi(id)), dedicated: true };
  base.players = planMod.playersOf(base);
  base.start = Math.min(base.start, Math.max(1, base.players));
  const toPlan = savePlanFor(id, base);
  if (toPlan.port === toPlan.beacon) throw new Error('The UDP port and the beacon port have to be different.');
  for (const s of instances.list()) {
    if (s.id === id) continue;
    if (!server.isRunning(instances.folder(s.id))) continue;
    const other = instances.readPlan(s.id);
    if (other.port === toPlan.port) {
      throw new Error(`${s.label} is already using UDP port ${toPlan.port}. Change this server's port in Quick setup first.`);
    }
    if (other.beacon === toPlan.beacon) {
      throw new Error(`${s.label} is already using beacon port ${toPlan.beacon}. Change this server's beacon port in Quick setup first.`);
    }
  }
  const game = gameFolder();
  const avail = maps.weaponAvailability(game)[toPlan.weapons];
  if (avail && !avail.available) {
    throw new Error('These weapons come with a map pack that is not installed, or was made before it had them. Install it again on the Game & files page, or choose other weapons.');
  }
  if (toPlan.where === 2 && toPlan.master === mastersMod.NO_MASTER) {
    throw new Error('Choose a master server in Rules & server before listing.');
  }
  const r = await server.start(folder, game, toPlan);
  if (!r.ok) throw new Error(r.error);
  return { server: r.value, plan: toPlan };
});
handle('stop', (id) => {
  const folder = srvFolder(requireId(id));
  const r = server.stop(folder);
  if (!r.ok) throw new Error(r.error);
  return r.value;
});
handle('order', (id, line) => {
  const folder = srvFolder(requireId(id));
  const r = server.order(folder, line);
  if (!r.ok) throw new Error(r.error);
  return true;
});
handle('masterSave', (id, opts) => masterSave(requireId(id), opts || {}));
handle('masterDelete', (id, gone) => masterDelete(requireId(id), gone));
handle('masterUse', (id, value) => masterUse(requireId(id), value));
handle('masterTest', (address) => masterTest(address));
handle('adminList', (id) => adminMod.list(srvFolder(requireId(id))));
handle('adminLookup', (id, name) => adminMod.lookup(srvFolder(requireId(id)), name));
handle('adminChange', (id, g) => changeAdmin(requireId(id), g));
handle('progressionList', (id) => progressionList(requireId(id)));
handle('progressionEdit', (id, player, edit) => progressionEdit(requireId(id), player, edit));
handle('progressionReset', (id) => progressionReset(requireId(id)));
handle('open', (id, which) => openDir(requireId(id), which));
handle('createServer', () => {
  const s = instances.create();
  return { id: s.id, label: s.label };
});
handle('duplicateServer', (id) => {
  requireId(id);
  const folder = srvFolder(id);
  if (server.isRunning(folder)) throw new Error('Stop this server before making a copy of it.');
  const s = instances.duplicate(id);
  return { id: s.id, label: s.label };
});
handle('renameServer', (id, label) => {
  requireId(id);
  const old = instances.requireServer(id);
  const raw = String(label == null ? '' : label).trim();
  if (!raw) throw new Error('Give the server a name.');
  const folder = srvFolder(id);
  let planName;
  if (!server.isRunning(folder)) {
    const plan = instances.readPlan(id);
    if (plan.name === old.label || plan.name === planMod.DEFAULT_NAME) planName = raw.slice(0, 40);
  }
  const entry = instances.rename(id, raw, planName);
  return { id: entry.id, label: entry.label, plan: planName !== undefined ? readPlanForUi(id) : undefined };
});
handle('deleteServer', (id) => {
  requireId(id);
  const folder = srvFolder(id);
  if (server.isRunning(folder)) throw new Error('Stop this server before deleting it.');
  return instances.remove(id);
});
handle('setActive', (id) => {
  const active = instances.setActive(requireId(id));
  return { activeId: active };
});
handle('pick', (opts) => pickPath(opts));
handle('setGameFolder', (folderPath) => setGameFolder(folderPath));
handle('gameCheckSource', (source) => gamefiles.checkDiscSource(String(source || '')));
handle('gameInstall', (kind, source) => {
  if (gamefiles.busy()) throw new Error('Another game files task is still running.');
  const busy = anyRunning();
  if (busy) throw new Error(`Stop ${busy.label} before changing the game files.`);
  return gamefiles.beginInstall(kind, gameFolder(), source);
});
handle('gameInstallStatus', () => gamefiles.status());
handle('gameInstallCancel', () => gamefiles.cancel());
handle('setMapPackEnabled', (folderName, enabled) => {
  const busy = anyRunning();
  if (busy) throw new Error(`Stop ${busy.label} before changing map packs.`);
  gamefiles.setMapPackEnabled(gameFolder(), folderName, !!enabled);
  return mapsInfo(gameFolder());
});
handle('external', (url) => {
  if (/^https?:\/\//i.test(String(url))) shell.openExternal(String(url));
  return true;
});
handle('win', (a) => {
  if (!win || win.isDestroyed()) return false;
  if (a === 'min') win.minimize();
  else if (a === 'max') { if (win.isMaximized()) win.unmaximize(); else win.maximize(); }
  else if (a === 'close') win.close();
  return true;
});

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', () => { if (win) { if (win.isMinimized()) win.restore(); win.focus(); } });
  app.whenReady().then(createWindow);
  app.on('window-all-closed', () => { server.shutdown(); resources.shutdown(); gamefiles.cancel(); app.quit(); });
  app.on('before-quit', () => { server.shutdown(); resources.shutdown(); gamefiles.cancel(); });
}
