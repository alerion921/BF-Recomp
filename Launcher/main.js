// BF Recomp Launcher: one place to install, build and play the Battlefield recomps.
'use strict';
const { app, BrowserWindow, ipcMain, dialog, shell } = require('electron');
const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const { Job, readJson, writeJson } = require('./lib/util');
const toolchain = require('./lib/toolchain');
const games = require('./lib/games');
const { checkSource } = require('./lib/identify');
const servers = require('./lib/servers');
const dlc = require('./lib/dlc');

// The BF Recomp folder (Launcher\, Tools\, SDK\, Games\ and the recomp trees).
const ROOT = app.isPackaged
  ? (process.env.PORTABLE_EXECUTABLE_DIR || path.dirname(process.execPath))
  : path.resolve(__dirname, '..');
const PREFS = path.join(ROOT, 'Games', 'launcher.json');
// The BF1943/Bad Company runtime reads its options here (pc_settings.cpp).
const BF_SETTINGS = path.join(process.env.APPDATA || app.getPath('appData'), 'BF1943Launcher', 'settings.json');

const BF_DEFAULTS = {
  resolution: '1', upscaling: 'off', frameRate: '0', window: '1920x1080', display: 'windowed', upscaleQuality: 'off',
  frameGen: 'off', shadowDistance: 'original', shadowDetail: 'low', fov: '0', aspect: '2', wideHud: '1', motionBlur: '1',
  preset: 'stock', blood: false, hdr: false,
};

let win = null;
let job = null;          // the running install/build
let jobGame = null;
const running = new Map(); // game id -> child process

const prefs = () => ({ name: process.env.USERNAME || 'Player', jobs: 'auto', selected: 'bf1943', master: servers.DEFAULT_MASTER, ...readJson(PREFS, {}) });
const setPrefs = (p) => { const v = { ...prefs(), ...p }; writeJson(PREFS, v); return v; };
const send = (ch, v) => { if (win && !win.isDestroyed()) win.webContents.send(ch, v); };

function bfSettings() {
  const s = readJson(BF_SETTINGS, {});
  return { ...BF_DEFAULTS, ...s };
}
function setBfSettings(values) {
  // Other keys (fx_* and anything the game itself writes) are kept.
  const s = { ...readJson(BF_SETTINGS, {}), ...values };
  writeJson(BF_SETTINGS, s);
  return { ...BF_DEFAULTS, ...s };
}

function state() {
  return {
    root: ROOT,
    prefs: prefs(),
    tools: toolchain.status(ROOT),
    busy: job ? jobGame : null,
    games: games.list.map((g) => ({
      id: g.id, title: g.title, short: g.short, year: g.year, blurb: g.blurb, steps: g.steps, source: g.source,
      tree: g.tree, tools: g.tools, status: g.status(ROOT), running: running.has(g.id), dlc: !!dlc.TITLES[g.id],
    })),
  };
}

function createWindow() {
  win = new BrowserWindow({
    width: 1280, height: 800, minWidth: 1040, minHeight: 680, backgroundColor: '#0b0d10', show: false,
    title: 'BF Recomp', icon: path.join(__dirname, 'icon.ico'), autoHideMenuBar: true, frame: false,
    webPreferences: { preload: path.join(__dirname, 'preload.js'), contextIsolation: true, nodeIntegration: false, sandbox: true },
  });
  win.removeMenu();
  win.loadFile(path.join(__dirname, 'ui', 'index.html'));
  win.once('ready-to-show', () => win.show());
  if (process.env.BFR_SHOTS) win.webContents.once('did-finish-load', () => shots(process.env.BFR_SHOTS));
  win.webContents.setWindowOpenHandler(({ url }) => { if (/^https?:/.test(url)) shell.openExternal(url); return { action: 'deny' }; });
  win.on('maximize', () => send('window', { maximized: true }));
  win.on('unmaximize', () => send('window', { maximized: false }));
}

// Development aid: BFR_SHOTS=<dir> saves a screenshot of every page and quits.
async function shots(dir) {
  const wait = (ms) => new Promise((r) => setTimeout(r, ms));
  const views = [];
  for (const g of games.list) for (const t of ['setup', 'settings', 'folders', 'servers']) views.push([`${g.id}-${t}`, `tab='${t}'; settingsShown=null; go('game','${g.id}')`]);
  views.push(['tools', "go('tools')"], ['prefs', "go('prefs')"]);
  if (games.byId.bfbc2) views.push(['bfbc2-dlc', "tab='dlc'; go('game','bfbc2')"]);
  fs.mkdirSync(dir, { recursive: true });
  await wait(1500);
  for (const [name, js] of views) {
    await win.webContents.executeJavaScript(js);
    await wait(name.endsWith('servers') ? 2500 : 700);
    fs.writeFileSync(path.join(dir, `${name}.png`), (await win.webContents.capturePage()).toPNG());
  }
  app.quit();
}

// ---- Install / build ----

async function startInstall(id, opts) {
  if (job) throw new Error('Something is already being installed. Wait for it, or cancel it.');
  const g = games.byId[id];
  if (!g) throw new Error(`Unknown game ${id}.`);
  const L = games.layout(ROOT, id);
  fs.mkdirSync(L.logs, { recursive: true });
  const logFile = path.join(L.logs, 'build.log');
  let curStep = null;
  job = new Job((m) => send('job', { game: id, step: curStep, ...m }), logFile);
  jobGame = id;
  const j = job;
  const started = Date.now();
  j.log(`BF Recomp Launcher ${app.getVersion()}: ${g.title}, ${new Date().toLocaleString()}`);
  j.log(`Folder: ${ROOT}`);
  const step = async (name, fn) => {
    curStep = name;
    j.send({ state: 'run' });
    try {
      const r = await fn();
      j.send({ state: r === 'skip' ? 'skip' : 'done', progress: 1 });
      return r;
    } catch (e) {
      j.send({ state: e.cancelled ? 'cancel' : 'fail' });
      throw e;
    }
  };
  const p = prefs();
  (async () => {
    try {
      await g.install(ROOT, j, step, { source: opts.source || null, jobs: p.jobs });
      curStep = null;
      const mins = Math.round((Date.now() - started) / 60000);
      j.log(`${g.title} is ready to play (${mins} min).`);
      j.send({ done: true, ok: true });
    } catch (e) {
      curStep = null;
      if (e.cancelled) { j.log('Cancelled.'); j.send({ done: true, cancelled: true }); }
      else {
        if (e.output) j.log(e.output);
        j.log(`ERROR: ${e.message}`);
        j.send({ done: true, error: e.message, logFile });
      }
    } finally {
      j.close();
      job = null;
      jobGame = null;
      send('state', state());
    }
  })();
  return true;
}

// ---- Downloadable content ----

function startDlcInstall(id, sources) {
  sources = [].concat(sources || []).filter((s) => typeof s === 'string' && s);
  if (!sources.length) throw new Error('Nothing to install.');
  if (job) throw new Error('Something is already being installed. Wait for it, or cancel it.');
  if (!dlc.TITLES[id]) throw new Error('This game has no downloadable content.');
  const key = `dlc:${id}`;
  const L = games.layout(ROOT, id);
  fs.mkdirSync(L.logs, { recursive: true });
  const logFile = path.join(L.logs, 'dlc.log');
  job = new Job((m) => send('job', { game: key, step: 'dlc', ...m }), logFile);
  jobGame = key;
  const j = job;
  j.log(`Installing downloadable content from ${sources.join(', ')}`);
  (async () => {
    try {
      j.send({ state: 'run' });
      const r = await dlc.install(j, ROOT, id, sources);
      j.send({ state: 'done', done: true, ok: true, count: r.done.length, skipped: r.skipped });
    } catch (e) {
      if (e.output) j.log(e.output);
      if (!e.cancelled) j.log(`ERROR: ${e.message}`);
      j.send({ state: e.cancelled ? 'cancel' : 'fail', done: true, cancelled: !!e.cancelled, error: e.cancelled ? null : e.message, logFile });
    } finally {
      j.close();
      job = null;
      jobGame = null;
      send('state', state());
    }
  })();
  return true;
}

// ---- Play ----

// The master server for --master ('' = this network only).
function master() {
  try { return servers.masterUrl(prefs().master); } catch { return ''; }
}

async function play(id, extra = []) {
  const g = games.byId[id];
  if (running.has(id)) throw new Error(`${g.title} is already running.`);
  const s = { ...bfSettings(), name: prefs().name };
  const ctx = { job: new Job(() => {}) };
  const r = await g.play(ROOT, s, ctx);
  if (servers.GAMES[id] && !servers.GAMES[id].listen) r.args.push('--master', master(), ...extra);
  else r.args.push(...extra);
  const L = games.layout(ROOT, id);
  fs.mkdirSync(L.logs, { recursive: true });
  const out = fs.openSync(path.join(L.logs, 'game.log'), 'w');
  const child = spawn(r.exe, r.args, { cwd: r.cwd, env: r.env, detached: true, stdio: ['ignore', out, out], windowsHide: false });
  fs.closeSync(out);
  running.set(id, child);
  child.once('error', (e) => { running.delete(id); send('toast', { kind: 'error', text: `${g.title} did not start: ${e.message}` }); send('state', state()); });
  child.once('exit', (code) => {
    running.delete(id);
    if (code && code !== 0) send('toast', { kind: 'error', text: `${g.title} closed with code ${code}. See its game.log.` });
    send('state', state());
  });
  child.unref();
  return true;
}

// ---- Servers ----

// The levels folders of the unpacked game and its DLC packages.
function levelDirs(id) {
  const L = games.layout(ROOT, id);
  const dirs = [path.join(L.files, 'dist', 'xenon', 'levels')];
  try {
    for (const d of fs.readdirSync(path.join(L.dir, 'dlc'))) dirs.push(path.join(L.dir, 'dlc', d, 'levels'));
  } catch { /* no DLC */ }
  return dirs;
}

// This PC's IPv4 addresses, for friends joining by address.
function lanAddresses() {
  const out = [];
  for (const list of Object.values(require('os').networkInterfaces())) {
    for (const a of list || []) if (a.family === 'IPv4' && !a.internal) out.push(a.address);
  }
  return out;
}

// A dedicated server: the game Play starts, with its own user folder (and log) in Games\<id>\server.
async function host(id, form) {
  const g = games.byId[id];
  if (!servers.GAMES[id]) throw new Error(`${g.title} cannot host a server yet.`);
  const f = servers.cleanForm(id, form);
  setPrefs({ host: { ...(prefs().host || {}), [id]: f } });
  const r = await g.play(ROOT, { ...bfSettings(), name: prefs().name }, { job: new Job(() => {}) });
  if (servers.GAMES[id].listen) {
    // A listen server: the game itself, hosting from its own window (the host plays on it).
    if (running.has(id)) throw new Error(`Close ${g.title} first: the server is the game.`);
    const url = f.publish ? master() : '';
    const args = [...r.args, ...servers.hostArgs(id, f), ...(url ? [`--online_master=${url}`] : [])];
    return servers.start(id, { exe: r.exe, args, cwd: r.cwd, env: r.env, windowsHide: false, poll: false }, (v) => send('host', v));
  }
  const dir = path.join(games.layout(ROOT, id).dir, 'server');
  const data = r.args[r.args.indexOf('--game') + 1];
  const args = ['--game', data, '--user', dir, ...servers.hostArgs(id, f), '--master', master()];
  return servers.start(id, { exe: r.exe, args, cwd: dir, env: r.env }, (v) => send('host', v));
}

// ---- IPC ----

const handle = (ch, fn) => ipcMain.handle(ch, async (_e, ...a) => {
  try { return { ok: true, value: await fn(...a) }; } catch (e) { return { ok: false, error: e.message }; }
});

handle('state', () => state());
handle('bc2Save', async (reset) => {
  const game = games.byId.bfbc2;
  const name = prefs().name;
  const check = () => {
    if (job || running.has('bfbc2')) throw new Error('Close BC2 and finish the build first.');
    if (prefs().name !== name) throw new Error('The player name changed. Select the save again.');
  };
  check();
  if (reset) return game.chooseSave(ROOT, name, null);
  const picked = await dialog.showOpenDialog(win, {
    title: 'Select the old Games / bfbc2 / userdata folder or one profile inside it',
    properties: ['openDirectory'],
  });
  if (picked.canceled) return null;
  const saves = game.listSaves(picked.filePaths[0]);
  if (!saves.length) throw new Error('No BC2 PROF_SAVE found. Choose the userdata folder or a profile inside it.');
  const choice = await dialog.showMessageBox(win, {
    type: 'question', title: 'Bad Company 2 saves',
    message: 'Choose the save profile for ' + (name || 'Player'),
    detail: 'BC2 will use this profile ID for local play and multiplayer. External saves are copied into this installation. Existing saves are never replaced.',
    buttons: ['Cancel', ...saves.map(s => s.date.toLocaleString() + '  (' + s.xuid + ')')],
    defaultId: 0, cancelId: 0, noLink: true,
  });
  const save = saves[choice.response - 1];
  if (!save) return null;
  check();
  return game.chooseSave(ROOT, name, save.dir);
});

handle('pick', async (id, kind) => {
  const g = games.byId[id];
  const r = await dialog.showOpenDialog(win, kind === 'folder'
    ? { title: `${g.title}: the folder with default.xex`, properties: ['openDirectory'] }
    : { title: `${g.title}: ${g.source.label}`, properties: ['openFile'], filters: g.source.filters });
  if (r.canceled || !r.filePaths.length) return null;
  const file = r.filePaths[0];
  return { file, ...checkSource(id, file) };
});
handle('identify', (id, file) => ({ file, ...checkSource(id, file) }));
handle('install', (id, opts) => startInstall(id, opts || {}));
handle('cancel', () => { if (job) job.cancel(); return true; });
handle('play', (id) => play(id));
// A single launch with fixed overrides. Leave the regular Play profile alone.
handle('bc2Uncapped', () => play('bfbc2', [
  '--bfbc2.bfbc2_dx_dlss=false', '--bfbc2.bfbc2_dx_dlssg=false',
  '--gpu.driver=d3d12', '--bfbc2.bfbc2_realtime_frames=true', '--bfbc2.bfbc2_menu_fps=30',
  '--gpu.vsync=false', '--gpu.frame_limit=0', '--gpu.resolution_scale_x=1', '--gpu.resolution_scale_y=1',
  '--gpu.xenos.swap_post_effect=none', '--bfbc2.show_fps_counter=true',
]));
handle('servers', (id) => servers.browse(id, master()));
handle('join', (id, server) => play(id, servers.joinArgs(id, server || {})));
handle('hostInfo', (id) => ({ ...servers.hostState(id), form: servers.cleanForm(id, (prefs().host || {})[id] || servers.defaults(id)),
  maps: servers.installedMaps(id, levelDirs(id)), port: servers.GAMES[id].port, beacon: servers.GAMES[id].beacon,
  addresses: lanAddresses() }));
handle('hostStart', (id, form) => host(id, form));
handle('hostStop', (id) => servers.stop(id));
handle('hostSend', (id, line) => servers.command(id, line));
handle('testMaster', (url) => servers.testMaster(url));
handle('dlc', (id) => dlc.overview(ROOT, id));
handle('dlcPick', async (id, kind) => {
  const g = games.byId[id];
  const r = await dialog.showOpenDialog(win, kind === 'folder'
    ? { title: `${g.title}: a folder with downloadable content`, properties: ['openDirectory', 'multiSelections'] }
    : { title: `${g.title}: downloadable content packages or archives`, properties: ['openFile', 'multiSelections'],
      filters: [{ name: 'All files', extensions: ['*'] }, { name: 'Archives', extensions: ['zip', '7z', 'rar'] }] });
  return r.canceled || !r.filePaths.length ? null : r.filePaths;
});
handle('dlcInstall', (id, sources) => startDlcInstall(id, sources));
handle('dlcEnable', (id, pkg, on) => { if (running.has(id)) throw new Error('Close the game first.'); return dlc.setEnabled(ROOT, id, pkg, !!on); });
handle('dlcRemove', (id, pkg) => { if (running.has(id)) throw new Error('Close the game first.'); return dlc.remove(ROOT, id, pkg); });
handle('stop', (id) => {
  const c = running.get(id);
  if (c) require('./lib/util').killTree(c.pid);
  return true;
});
handle('open', (id, which) => {
  let dir;
  if (which === 'root') dir = ROOT;
  else if (which === 'tools') dir = path.join(ROOT, 'Tools');
  else if (which === 'buildlog') dir = path.join(games.layout(ROOT, id).logs, 'build.log');
  else if (which === 'dlc') dir = path.join(games.layout(ROOT, id).dir, 'dlc');
  else if (which === 'dlclog') dir = path.join(games.layout(ROOT, id).logs, 'dlc.log');
  else dir = games.byId[id].folders(ROOT)[which];
  if (!dir || !fs.existsSync(dir)) throw new Error('That folder does not exist yet.');
  if (fs.statSync(dir).isFile()) shell.openPath(dir); else shell.openPath(dir);
  return true;
});
handle('settings', (id) => {
  const g = games.byId[id];
  if (g.manifest) {
    const m = g.manifest(ROOT) || {};
    return { kind: 'manifest', schema: m.settings || [], actions: m.actions || [], values: g.readSettings(ROOT),
      fresh: (m.config && m.config[0] && m.config[0].new) || {}, installed: g.status(ROOT).installed };
  }
  return { kind: 'bf', values: bfSettings() };
});
handle('setSettings', (id, values) => {
  const g = games.byId[id];
  if (g.manifest) { g.writeSettings(ROOT, values); return g.readSettings(ROOT); }
  return setBfSettings(values);
});
handle('action', (id, action) => {
  const g = games.byId[id];
  if (action === 'cache' && g.clearCache) { g.clearCache(ROOT); return 'The shader cache was cleared.'; }
  throw new Error(`Unknown action ${action}.`);
});
handle('prefs', (p) => setPrefs(p || {}));
handle('tools', async (ids) => {
  if (job) throw new Error('Something is already being installed.');
  const L = path.join(ROOT, 'Tools');
  fs.mkdirSync(L, { recursive: true });
  job = new Job((m) => send('job', { game: 'tools', step: 'tools', ...m }), path.join(L, 'install.log'));
  jobGame = 'tools';
  const j = job;
  (async () => {
    try {
      j.send({ state: 'run' });
      await toolchain.ensure(j, ROOT, ids && ids.length ? ids : toolchain.components(ROOT).map((c) => c.id));
      j.send({ state: 'done', done: true, ok: true });
    } catch (e) {
      if (e.output) j.log(e.output);
      if (!e.cancelled) j.log(`ERROR: ${e.message}`);
      j.send({ state: e.cancelled ? 'cancel' : 'fail', done: true, cancelled: !!e.cancelled, error: e.cancelled ? null : e.message });
    } finally {
      j.close();
      job = null;
      jobGame = null;
      send('state', state());
    }
  })();
  return true;
});
handle('win', (what) => {
  if (what === 'min') win.minimize();
  else if (what === 'max') { if (win.isMaximized()) win.unmaximize(); else win.maximize(); }
  else if (what === 'close') win.close();
  return true;
});
handle('external', (url) => { if (/^https:\/\//.test(url)) shell.openExternal(url); return true; });

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', () => { if (win) { if (win.isMinimized()) win.restore(); win.focus(); } });
  app.whenReady().then(createWindow);
  app.on('window-all-closed', () => { if (job) job.cancel(); servers.stopAll(); app.quit(); });
  app.on('before-quit', () => servers.stopAll());
}
