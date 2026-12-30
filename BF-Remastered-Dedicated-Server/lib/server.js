'use strict';
// Runs and watches multiple BFBC2 dedicated server processes, each in its own server folder.
const fs = require('fs');
const path = require('path');
const { spawn, execFileSync } = require('child_process');
const util = require('./util');
const planMod = require('./plan');
const adminMod = require('./admin');
const content = require('./content');
const maps = require('./maps');
const resources = require('./resources');

const LOG_CAP = 2000;
const STATUS_FRESH_MS = 5000;

const children = new Map();   // folder -> { child, startedAt, pid, exited, limits }
const recent = new Map();     // folder -> [line]
const nameLists = new Map();  // folder -> [{ name, at }]
const logBuffers = new Map(); // folder -> [line]
const externalSince = new Map();
const lastErrors = new Map();
let emitter = null;
let flushTimer = null;

function setEmitter(fn) { emitter = typeof fn === 'function' ? fn : null; }
function emit(ch, v) {
  if (!emitter) return;
  try { emitter(ch, v); } catch {}
}

function files(dir) {
  const d = path.resolve(dir);
  return {
    dir: d,
    plan: path.join(d, 'plan.txt'),
    status: path.join(d, 'status.txt'),
    master: path.join(d, 'master.txt'),
    orders: path.join(d, 'orders.txt'),
    ordersNow: path.join(d, 'orders.now'),
    admins: path.join(d, 'admins.txt'),
    requests: path.join(d, 'admin-requests.txt'),
    progression: path.join(d, 'progression.txt'),
    log: path.join(d, 'server.log'),
    oldLog: path.join(d, 'server.old.log'),
    userdata: path.join(d, 'userdata'),
  };
}

function recOf(folder) {
  const rec = children.get(path.resolve(folder));
  return rec && rec.child && rec.child.exitCode === null && !rec.exited ? rec : null;
}

function ownAlive(folder) {
  return !!recOf(folder);
}

function freshStatus(folder) {
  const st = util.statSafe(files(folder).status);
  if (!st || !st.isFile()) return false;
  const age = Date.now() - st.mtimeMs;
  return age >= 0 && age <= STATUS_FRESH_MS;
}

function isRunning(folder) {
  return ownAlive(folder) || freshStatus(folder);
}

function readPlan(folder) {
  return planMod.loadFile(files(folder).plan, { hostFile: false });
}

function removeStaleFiles(folder) {
  const f = files(folder);
  for (const p of [f.status, f.master, f.orders, f.ordersNow]) {
    try { fs.unlinkSync(p); } catch {}
  }
}

// ---- Logging and live player names ----

function recentOf(folder) {
  const key = path.resolve(folder);
  if (!recent.has(key)) recent.set(key, []);
  return recent.get(key);
}

function namesOf(folder) {
  const key = path.resolve(folder);
  if (!nameLists.has(key)) nameLists.set(key, []);
  return nameLists.get(key);
}

function pushLogLine(folder, raw) {
  const key = path.resolve(folder);
  let line = String(raw == null ? '' : raw);
  if (line.endsWith('\r')) line = line.slice(0, -1);
  if (!line.length) return;
  line = line.replace(/^\[[A-Za-z]\s*\d+\]\s?/, '');
  const list = recentOf(key);
  list.push(line);
  if (list.length > LOG_CAP) list.splice(0, list.length - LOG_CAP);
  if (!logBuffers.has(key)) logBuffers.set(key, []);
  logBuffers.get(key).push(line);
  parseLogForNames(folder, line);
  if (!flushTimer) flushTimer = setTimeout(flushLogs, 100);
}

function appendLog(folder, linesOut) {
  const file = files(folder).log;
  try {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const st = util.statSafe(file);
    if (st && st.size > (8 << 20)) {
      try { fs.renameSync(file, files(folder).oldLog); } catch {}
    }
    fs.appendFileSync(file, linesOut.join('\n') + '\n');
  } catch {}
}

function flushLogs() {
  flushTimer = null;
  if (!logBuffers.size) return;
  const buffers = [...logBuffers.entries()];
  logBuffers.clear();
  for (const [folder, linesOut] of buffers) {
    if (!linesOut.length) continue;
    appendLog(folder, linesOut);
    emit('log', { folder, lines: linesOut });
  }
}

function tailLog(folder, maxLines = 400) {
  const list = recentOf(folder);
  if (list.length) return list.slice(-maxLines);
  const file = files(folder).log;
  let text = '';
  try {
    const st = fs.statSync(file);
    if (!st.isFile()) return [];
    const size = Math.min(st.size, 256 * 1024);
    const fd = fs.openSync(file, 'r');
    const buf = Buffer.alloc(size);
    fs.readSync(fd, buf, 0, size, st.size - size);
    fs.closeSync(fd);
    text = buf.toString('utf8');
    if (size < st.size) text = text.slice(text.indexOf('\n') + 1);
  } catch { return []; }
  return util.lines(text).slice(-maxLines);
}

function addName(folder, name) {
  name = String(name || '').trim();
  if (!name || name.length > 40) return;
  const list = namesOf(folder);
  const at = list.findIndex((x) => x.name === name);
  if (at >= 0) list.splice(at, 1);
  list.unshift({ name, at: Date.now() });
  if (list.length > 48) list.length = 48;
}

function dropName(folder, name) {
  const list = namesOf(folder);
  const at = list.findIndex((x) => x.name === name);
  if (at >= 0) list.splice(at, 1);
}

function parseLogForNames(folder, line) {
  let m = /the player in the match is '([^']+)'/.exec(line);
  if (m) { addName(folder, m[1]); return; }
  m = /the player's name is set to '([^']+)' after joining/.exec(line);
  if (m) { addName(folder, m[1]); return; }
  m = /the joining player's name '([^']+)' is used/.exec(line);
  if (m) { addName(folder, m[1]); return; }
  if (line.startsWith('[Progression]')) {
    const rest = line.slice('[Progression]'.length).trim();
    const end = rest.indexOf(':');
    if (end > 0) {
      let who = rest.slice(0, end).trim();
      if (who.endsWith(' (bot)')) return;
      if (who) addName(folder, who);
    }
    return;
  }
  m = /^\[Server\]\s+(.+?) is sent away again:/.exec(line);
  if (m) dropName(folder, m[1]);
}

// ---- Process control ----

async function start(folder, gameDir, inputPlan) {
  const dir = path.resolve(folder);
  if (isRunning(dir)) return { ok: false, error: 'This server is still running. Stop it first.' };
  const p = planMod.limit({ ...inputPlan, dedicated: true });
  if (!p.maps.length) return { ok: false, error: 'Choose a map first.' };
  if (p.port === p.beacon) return { ok: false, error: 'The UDP port and the beacon port have to be different.' };
  const f = files(dir);
  const game = maps.paths(gameDir);
  if (!util.isFile(game.exe)) return { ok: false, error: `The game's program was not found: ${game.exe}` };
  try { fs.mkdirSync(f.userdata, { recursive: true }); } catch {}
  removeStaleFiles(dir);
  const prep = content.prepareServerData(gameDir, f.userdata);
  if (!planMod.saveFile(f.plan, p) || !prep.ok) {
    return { ok: false, error: prep.error || `The server's folder could not be written: ${f.dir}` };
  }
  const args = [
    '--bfbc2.server=true',
    '--bfbc2.normal_frontend_settings=true',
    '--bfbc2.skip_splash=true',
    '--bfbc2.psrestored=false',
    '--bfbc2.user_profile_name=Server',
    '--ui.driver=none',
    '--gpu.driver=null',
    '--apu.mute=true',
    '--hid.mnk_mode=false',
    `--bfbc2.server_for=${process.pid}`,
    `--bfbc2.server_folder=${dir}`,
    `--app.user_root=${path.resolve(f.userdata)}`,
    `--title.game_root=${path.resolve(game.files)}`,
  ];
  let child;
  try {
    child = spawn(game.exe, args, { cwd: path.dirname(game.exe), windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  } catch (e) {
    return { ok: false, error: `Windows could not start the server (${e.message}).` };
  }
  lastErrors.set(dir, '');
  recent.set(dir, []);
  nameLists.set(dir, []);
  externalSince.delete(dir);
  const rec = { child, startedAt: Date.now(), pid: child.pid, exited: false, limits: '' };
  children.set(dir, rec);
  for (const stream of [child.stdout, child.stderr]) {
    if (!stream) continue;
    let buf = '';
    stream.setEncoding('utf8');
    stream.on('data', (chunk) => {
      buf += chunk;
      let at;
      while ((at = buf.indexOf('\n')) >= 0) {
        let line = buf.slice(0, at);
        buf = buf.slice(at + 1);
        if (line.endsWith('\r')) line = line.slice(0, -1);
        pushLogLine(dir, line);
      }
      if (buf.length > 65536) { pushLogLine(dir, buf); buf = ''; }
    });
    stream.on('end', () => {
      if (buf) { pushLogLine(dir, buf); buf = ''; }
    });
  }
  pushLogLine(dir, `[Host] a dedicated server starts on ${p.maps[0]} (port ${p.port}), its files are in '${f.dir}'`);
  child.once('error', (e) => {
    lastErrors.set(dir, `Windows could not start the server (${e.code || e.message}).`);
    pushLogLine(dir, `[Host] ${lastErrors.get(dir)}`);
    rec.exited = true;
    if (children.get(dir) === rec) {
      children.delete(dir);
      removeStaleFiles(dir);
    }
    emit('server', { folder: dir, snapshot: snapshot(dir) });
  });
  child.once('exit', (code, signal) => {
    rec.exited = true;
    const wasCurrent = children.get(dir) === rec;
    if (wasCurrent) {
      children.delete(dir);
      removeStaleFiles(dir);
      pushLogLine(dir, `[Host] the dedicated server stopped${signal ? ` (${signal})` : code !== null && code !== 0 ? ` (exit ${code})` : ''}.`);
      nameLists.set(dir, []);
    }
    emit('server', { folder: dir, snapshot: snapshot(dir) });
  });
  if (p.memory_mb > 0 || p.cpu_cores.length) {
    const limit = await resources.apply(child.pid, p);
    if (!limit.ok) {
      if (rec.exited) {
        return { ok: false, error: lastErrors.get(dir) || 'The server stopped before its resource limits could be applied.' };
      }
      rec.exited = true;
      if (children.get(dir) === rec) children.delete(dir);
      util.killTree(child.pid);
      removeStaleFiles(dir);
      pushLogLine(dir, `[Host] could not apply resource limits: ${limit.error}`);
      emit('server', { folder: dir, snapshot: snapshot(dir) });
      return { ok: false, error: `Could not apply RAM/CPU limits: ${limit.error}` };
    }
    if (limit.limited && limit.text) {
      rec.limits = limit.text;
      pushLogLine(dir, `[Host] resource limits applied: ${limit.text}`);
    }
  }
  if (rec.exited) {
    return { ok: false, error: lastErrors.get(dir) || 'The server stopped right after starting. Check the log.' };
  }
  return { ok: true, value: snapshot(dir) };
}

function stop(folder) {
  const dir = path.resolve(folder);
  const rec = recOf(dir);
  if (rec) {
    const pid = rec.pid;
    util.killTree(pid);
    rec.exited = true;
    children.delete(dir);
    removeStaleFiles(dir);
    nameLists.set(dir, []);
    pushLogLine(dir, '[Host] the dedicated server was stopped.');
    emit('server', { folder: dir, snapshot: snapshot(dir) });
    return { ok: true, value: { stopped: true, killed: 1 } };
  }
  if (freshStatus(dir)) {
    const pids = findServerPids(dir);
    let killed = 0;
    for (const pid of pids) if (util.killTree(pid)) killed++;
    if (!killed) {
      return { ok: false, error: 'Could not stop the server process. Close it or wait a few seconds.' };
    }
    removeStaleFiles(dir);
    nameLists.set(dir, []);
    emit('server', { folder: dir, snapshot: snapshot(dir) });
    return { ok: true, value: { stopped: true, killed, external: true } };
  }
  removeStaleFiles(dir);
  return { ok: true, value: { stopped: false, killed: 0 } };
}

function findServerPids(dir) {
  const script = "Get-CimInstance Win32_Process -Filter \"Name = 'bfbc2_recomp.exe'\" | Select-Object ProcessId,CommandLine | ConvertTo-Json -Compress";
  let out = '';
  try {
    out = execFileSync('powershell.exe', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-Command', script], {
      encoding: 'utf8', timeout: 8000, windowsHide: true,
    });
  } catch { return []; }
  let rows = [];
  try {
    const parsed = JSON.parse(out.trim() || '[]');
    rows = Array.isArray(parsed) ? parsed : [parsed];
  } catch { return []; }
  const folderNorm = path.resolve(dir).replace(/\\/g, '/').toLowerCase();
  const pids = [];
  for (const row of rows) {
    const cmd = String(row && row.CommandLine || '');
    const norm = cmd.replace(/\\/g, '/').toLowerCase();
    if (!norm.includes('--bfbc2.server=true')) continue;
    if (!norm.includes(folderNorm)) continue;
    const pid = Number(row.ProcessId);
    if (pid > 0) pids.push(pid);
  }
  return pids;
}

function order(folder, action) {
  const dir = path.resolve(folder);
  action = typeof action === 'string' ? action : '';
  if (!adminMod.permitted(action)) return { ok: false, error: 'That admin action is not allowed.' };
  if (!isRunning(dir)) return { ok: false, error: 'The server is not running.' };
  const f = files(dir);
  try {
    fs.mkdirSync(f.dir, { recursive: true });
    fs.appendFileSync(f.orders, action + '\n');
  } catch (e) {
    return { ok: false, error: `Could not write the order (${e.message}).` };
  }
  pushLogLine(dir, `[Launcher] order sent: ${action}`);
  return { ok: true, value: true };
}

function snapshot(folder) {
  const dir = path.resolve(folder);
  const f = files(dir);
  const plan = readPlan(dir);
  const rec = recOf(dir);
  const own = !!rec;
  const fresh = freshStatus(dir);
  const running = own || fresh;
  const out = {
    root: dir, running, own, external: !own && fresh,
    state: '', map: '', round: 0, players: 0,
    bots: -1, bot_skill: 1, tickets: 100, locked: false,
    roster_people: 0, roster_bots: 0, engine_slots: 0,
    listing: '', seconds: 0, plan, names: [], lastError: '', limits: rec ? rec.limits : '',
  };
  if (!running) {
    externalSince.delete(dir);
    return out;
  }
  if (own && rec) {
    out.seconds = (Date.now() - rec.startedAt) / 1000;
  } else {
    if (!externalSince.has(dir)) externalSince.set(dir, Date.now());
    out.seconds = (Date.now() - externalSince.get(dir)) / 1000;
  }
  const stLines = util.lines(util.readText(f.status, ''));
  if (stLines.length >= 4) {
    out.state = stLines[0];
    out.map = stLines[1];
    out.players = util.atoi(stLines[2]);
    out.round = util.atoi(stLines[3]);
    const m = /^\s*(-?\d+)\s+(-?\d+)\s+(-?\d+)\s+(-?\d+)/.exec(stLines[4] || '');
    if (m) {
      out.bots = parseInt(m[1], 10);
      out.bot_skill = parseInt(m[2], 10);
      out.tickets = parseInt(m[3], 10);
      out.locked = parseInt(m[4], 10) !== 0;
    } else {
      out.bots = -1;
    }
    const r = /^\s*(-?\d+)\s+(-?\d+)\s+(-?\d+)/.exec(stLines[5] || '');
    if (r) {
      out.roster_people = parseInt(r[1], 10);
      out.roster_bots = parseInt(r[2], 10);
      out.engine_slots = parseInt(r[3], 10);
    }
  } else {
    out.state = 'starting';
  }
  const masterLines = util.lines(util.readText(f.master, ''));
  out.listing = masterLines.length ? masterLines[0] : '';
  out.names = namesOf(dir).map((x) => x.name);
  out.lastError = lastErrors.get(dir) || '';
  return out;
}

function status(folder) {
  return snapshot(folder);
}

function shutdown() {
  for (const rec of children.values()) {
    if (rec && rec.pid) {
      rec.exited = true;
      try { util.killTree(rec.pid); } catch {}
    }
  }
  children.clear();
  if (flushTimer) { clearTimeout(flushTimer); flushTimer = null; }
  if (logBuffers.size) {
    const buffers = [...logBuffers.entries()];
    logBuffers.clear();
    for (const [folder, linesOut] of buffers) {
      if (linesOut.length) appendLog(folder, linesOut);
    }
  }
}

module.exports = {
  STATUS_FRESH_MS, setEmitter, files, isRunning, readPlan, start, stop, order, status, snapshot,
  tailLog, shutdown, parseLogForNames, findServerPids,
};
