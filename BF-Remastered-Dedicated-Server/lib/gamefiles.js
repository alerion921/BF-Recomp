'use strict';
// Game folder setup: unpack a disc image into files/, add map packs to maps/, add DLC and title updates to dlc/ and title-update/.
const fs = require('fs');
const path = require('path');
const { spawn, spawnSync } = require('child_process');
const util = require('./util');
const maps = require('./maps');
const xiso = require('./xiso');
const identify = require('./identify');

const STFS_TOOL = path.join(__dirname, 'tools', 'stfs_extract.py');
const ARCHIVE_EXT = /\.(zip|7z|rar|tar|tgz|gz|xz|bz2|zst|cab)$/i;
const TITLE_ID = 0x454108A8;
const CONTENT_TYPE = 2;
const UPDATE_TYPE = 0x000B0000;
const UPDATE_ENTRY = 0x83201AC8;

let state = freshState();
let cancelled = false;
let activeChild = null;

function freshState() {
  return { running: false, kind: '', progress: null, text: '', error: '', done: false, result: null, startedAt: 0 };
}

function status() {
  return {
    running: state.running, kind: state.kind, progress: state.progress, text: state.text,
    error: state.error, done: state.done, result: state.result, startedAt: state.startedAt,
  };
}

function busy() { return state.running; }

function cancelledError() {
  const e = new Error('Cancelled.');
  e.cancelled = true;
  return e;
}

function checkCancel() {
  if (cancelled) throw cancelledError();
}

function setProgress(frac, text) {
  state.progress = frac == null ? null : Math.max(0, Math.min(1, frac));
  if (text != null) state.text = text;
}

function fmtBytes(n) {
  if (n >= 1024 ** 3) return `${(n / 1024 ** 3).toFixed(1)} GB`;
  if (n >= 1024 ** 2) return `${Math.max(1, Math.round(n / 1024 ** 2))} MB`;
  return `${Math.max(0, Math.round(n / 1024))} KB`;
}

function fwd(p) { return String(p || '').replace(/\\/g, '/').toLowerCase(); }

// ---- Copying with progress ----

function treeSize(dir) {
  let total = 0;
  try {
    const entries = fs.readdirSync(dir, { withFileTypes: true });
    for (const e of entries) {
      const f = path.join(dir, e.name);
      if (e.isSymbolicLink()) continue;
      if (e.isDirectory()) total += treeSize(f);
      else if (e.isFile()) {
        try { total += fs.statSync(f).size; } catch {}
      }
    }
  } catch {}
  return total;
}

async function copyTree(src, dest, label) {
  const total = treeSize(src);
  let done = 0;
  let last = 0;
  const report = (force) => {
    const now = Date.now();
    if (!force && now - last < 200) return;
    last = now;
    const base = label ? `${label}: ` : '';
    setProgress(total ? done / total : null, `${base}copying ${fmtBytes(done)}${total ? ` of ${fmtBytes(total)}` : ''}`);
  };
  setProgress(0, label ? `${label}: copying...` : 'Copying...');
  const walk = async (from, to) => {
    checkCancel();
    fs.mkdirSync(to, { recursive: true });
    const entries = fs.readdirSync(from, { withFileTypes: true });
    for (const e of entries) {
      checkCancel();
      const a = path.join(from, e.name);
      const b = path.join(to, e.name);
      if (e.isSymbolicLink()) continue;
      if (e.isDirectory()) { await walk(a, b); continue; }
      if (!e.isFile()) continue;
      await copyFileProgress(a, b, (n) => { done += n; report(false); });
      report(false);
    }
  };
  const copyFileProgress = async (from, to, onBytes) => {
    const src = await fs.promises.open(from, 'r');
    try {
      const dst = await fs.promises.open(to, 'w');
      try {
        const buf = Buffer.alloc(4 << 20);
        let pos = 0;
        for (;;) {
          checkCancel();
          const { bytesRead } = await src.read(buf, 0, buf.length, pos);
          if (!bytesRead) break;
          await dst.write(buf, 0, bytesRead);
          pos += bytesRead;
          onBytes(bytesRead);
          await new Promise((r) => setImmediate(r));
        }
      } finally { await dst.close(); }
    } finally { await src.close(); }
  };
  await walk(src, dest);
  report(true);
  setProgress(1, label ? `${label}: copied ${fmtBytes(done)}` : `Copied ${fmtBytes(done)}`);
}

// ---- Process helpers ----

function runProcess(exe, args, label) {
  return new Promise((resolve, reject) => {
    let child;
    try {
      child = spawn(exe, args, { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
    } catch (e) { reject(e); return; }
    activeChild = child;
    let out = '';
    let err = '';
    child.stdout.setEncoding('utf8');
    child.stderr.setEncoding('utf8');
    child.stdout.on('data', (c) => { out = (out + c).slice(-4000); });
    child.stderr.on('data', (c) => { err = (err + c).slice(-4000); });
    child.once('error', (e) => {
      if (activeChild === child) activeChild = null;
      reject(e);
    });
    child.once('exit', (code) => {
      if (activeChild === child) activeChild = null;
      if (cancelled) { reject(cancelledError()); return; }
      if (code !== 0) {
        reject(new Error(`${label || path.basename(exe)} failed (exit ${code})${err.trim() ? `: ${err.trim().split(/\r?\n/).slice(-2).join(' ')}` : ''}`));
        return;
      }
      resolve(out);
    });
  });
}

function isArchive(file) {
  let fd;
  try {
    fd = fs.openSync(file, 'r');
    const b = Buffer.alloc(8);
    fs.readSync(fd, b, 0, 8, 0);
    if (b.readUInt32BE(0) === 0x504B0304 || b.readUInt32BE(0) === 0x504B0506) return true;
    if (b.subarray(0, 6).equals(Buffer.from([0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C]))) return true;
    if (b.toString('latin1', 0, 4) === 'Rar!') return true;
    if (b.readUInt16BE(0) === 0x1F8B || b.subarray(0, 6).equals(Buffer.from([0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00]))) return true;
  } catch { return false; } finally { if (fd !== undefined) try { fs.closeSync(fd); } catch {} }
  return ARCHIVE_EXT.test(file) && !readStfsHeader(file);
}

function archiver() {
  const pf = [process.env.ProgramW6432, process.env.ProgramFiles, process.env['ProgramFiles(x86)']].filter(Boolean);
  for (const d of pf) {
    const z = path.join(d, '7-Zip', '7z.exe');
    if (fs.existsSync(z)) return { kind: '7z', exe: z };
  }
  const tar = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'tar.exe');
  if (fs.existsSync(tar)) return { kind: 'tar', exe: tar };
  throw new Error('Opening archives needs 7-Zip or Windows 10 (1803) or newer. Unpack the archive yourself and choose the folder instead.');
}

async function extractArchive(file, out) {
  const tool = archiver();
  const name = path.basename(file);
  setProgress(null, `Unpacking ${name} with ${tool.kind === '7z' ? '7-Zip' : 'Windows tar'}...`);
  fs.mkdirSync(out, { recursive: true });
  const args = tool.kind === '7z'
    ? ['x', '-y', '-p-', '-bd', '-bso0', `-o${out}`, file]
    : ['-xf', file, '-C', out];
  try {
    await runProcess(tool.exe, args, `Opening ${name}`);
  } catch (e) {
    if (e.cancelled) throw e;
    throw new Error(`Could not open ${name}. ${/password|encrypt/i.test(e.message || '') ? 'It is password protected. ' : ''}Unpack it yourself and choose the folder instead.`);
  }
}

// ---- STFS packages (raw .xexp / CON / LIVE / PIRS) ----

function readStfsHeader(file) {
  let fd;
  try {
    fd = fs.openSync(file, 'r');
    const h = Buffer.alloc(0x971A);
    const n = fs.readSync(fd, h, 0, h.length, 0);
    if (n < 0x500) return null;
    const magic = h.toString('latin1', 0, 4);
    if (!['CON ', 'LIVE', 'PIRS'].includes(magic)) return null;
    const nameBe = h.subarray(0x411, 0x411 + 0x80);
    const le = Buffer.from(nameBe);
    le.swap16();
    const name = le.toString('utf16le').replace(/\0.*$/s, '').trim();
    let licenseMask = 0;
    for (let i = 0; i < 16; i++) {
      const o = 0x22C + i * 0x10;
      if (h.readUInt32BE(o + 12)) licenseMask = (licenseMask | h.readUInt32BE(o + 8)) >>> 0;
    }
    return {
      contentType: h.readUInt32BE(0x344), size: Number(h.readBigUInt64BE(0x34C)),
      version: h.readUInt32BE(0x358), title: h.readUInt32BE(0x360), name, nameBe, licenseMask,
    };
  } catch { return null; } finally { if (fd !== undefined) try { fs.closeSync(fd); } catch {} }
}

function findPython() {
  for (const cand of [{ cmd: 'py', args: ['-3'] }, { cmd: 'python', args: [] }, { cmd: 'python3', args: [] }]) {
    const r = spawnSync(cand.cmd, [...cand.args, '--version'], { encoding: 'utf8', windowsHide: true, timeout: 5000 });
    if (!r.error && r.status === 0) return cand;
  }
  return null;
}

async function extractStfs(file, out) {
  const py = findPython();
  if (!py) {
    throw new Error('Opening a raw Xbox 360 package needs Python 3 on this PC. Unpack the package to a folder and choose that folder instead.');
  }
  setProgress(null, `Unpacking ${path.basename(file)}...`);
  await runProcess(py.cmd, [...py.args, '-I', STFS_TOOL, file, out], `Unpacking ${path.basename(file)}`);
}

// ---- Disc image / game files ----

function safeName(raw, fallback = 'content') {
  let s = String(raw || '').replace(/[<>:"/\\|?*\x00-\x1f]/g, '_').replace(/[. ]+$/g, '').trim();
  if (!s || s === '.' || s === '..') s = fallback;
  return s.slice(0, 80);
}

function checkDiscSource(source) {
  if (!source) return { ok: false, kind: '', error: 'Choose a disc image first.', warning: '' };
  try {
    const r = identify.checkSource('bfbc2', source);
    return { ok: !r.error, kind: r.kind || '', error: r.error || '', warning: r.warning || '' };
  } catch (e) {
    return { ok: false, kind: '', error: e.message || String(e), warning: '' };
  }
}

async function installIso(gameDir, source) {
  if (!util.exists(source)) throw new Error('The chosen disc image or folder no longer exists.');
  const ident = identify.checkSource('bfbc2', source);
  if (ident.error) throw new Error(ident.error);
  const p = maps.paths(gameDir);
  fs.mkdirSync(p.game, { recursive: true });
  fs.mkdirSync(p.files, { recursive: true });
  if (ident.kind === 'iso') {
    setProgress(0, 'Reading the disc image...');
    const job = {
      progress: (frac, text) => setProgress(frac, text ? `Unpacking ${text}` : 'Unpacking game files...'),
      check: checkCancel,
      log: (line) => { if (line) state.text = line; },
    };
    await xiso.extractIso(job, source, p.files);
    setProgress(1, 'Game files unpacked.');
    return { what: 'game files', detail: 'The disc image was unpacked into files/.' };
  }
  if (ident.kind === 'folder' || ident.kind === 'xex') {
    const srcDir = ident.kind === 'folder' ? source : path.dirname(source);
    if (path.resolve(srcDir).toLowerCase() === path.resolve(p.files).toLowerCase()) {
      throw new Error('That folder is already the game files folder.');
    }
    await copyTree(srcDir, p.files, 'Game files');
    return { what: 'game files', detail: 'The disc folder was copied into files/.' };
  }
  throw new Error('Choose the Bad Company 2 disc image (.iso) or an unpacked disc folder with default.xex.');
}

// ---- Map packs ----

function mapPackCandidates(dir) {
  const list = [dir];
  const base = path.basename(dir).toLowerCase();
  if (base === 'levels') list.push(path.dirname(dir));
  if (base === 'xenon' && path.basename(path.dirname(dir)).toLowerCase() === 'dist') {
    list.push(path.dirname(path.dirname(dir)));
  }
  list.push(path.join(dir, 'pack_loose'), path.join(dir, 'pack_dlc'));
  return list;
}

function mapPackAt(dir) {
  for (const candidate of mapPackCandidates(dir)) {
    if (!util.isDir(candidate)) continue;
    const pack = maps.lookPack(candidate);
    if (pack) return pack;
  }
  return null;
}

function findMapPack(source, depth = 0) {
  if (depth > 5) return null;
  checkCancel();
  const hit = mapPackAt(source);
  if (hit) return hit;
  let entries = [];
  try { entries = fs.readdirSync(source, { withFileTypes: true }); } catch { return null; }
  const skip = /^(\.|node_modules$|system volume information$|\$recycle\.bin$)/i;
  for (const e of entries.sort((a, b) => a.name.localeCompare(b.name))) {
    if (!e.isDirectory() || e.isSymbolicLink() || skip.test(e.name)) continue;
    const got = findMapPack(path.join(source, e.name), depth + 1);
    if (got) return got;
  }
  return null;
}

function packSummary(pack) {
  return { id: pack.id, name: pack.name, maps: pack.maps.map((m) => m.name) };
}

async function installMapPack(gameDir, source) {
  if (!util.exists(source)) throw new Error('The chosen map pack no longer exists.');
  const p = maps.paths(gameDir);
  fs.mkdirSync(p.store, { recursive: true });
  const stamp = `${Date.now()}-${process.pid}`;
  const tmpExtract = path.join(p.store, `.incoming-extract-${stamp}`);
  const incoming = path.join(p.store, '.incoming-pack');
  let base = source;
  try {
    if (util.isFile(source)) {
      if (!isArchive(source)) throw new Error('Choose a map pack folder or an archive (.zip, .7z, .rar...).');
      await extractArchive(source, tmpExtract);
      base = tmpExtract;
    } else if (!util.isDir(source)) {
      throw new Error('Choose a map pack folder or an archive.');
    }
    setProgress(null, 'Looking for the map pack...');
    const pack = findMapPack(base);
    if (!pack) throw new Error('No map pack was found there. Choose the folder that contains levels/ or dist/xenon/levels/.');
    const dest = path.join(p.store, pack.id);
    if (fwd(pack.folder) === fwd(dest)) throw new Error('That map pack is already installed in the game folder. Choose the original pack to reinstall it.');
    util.removePath(incoming);
    await copyTree(pack.folder, incoming, pack.name);
    util.removePath(path.join(incoming, 'off'));
    util.removePath(dest);
    setProgress(1, `Installing ${pack.name}...`);
    fs.renameSync(incoming, dest);
    setProgress(1, `Installed the map pack ${pack.name}.`);
    return { pack: packSummary(pack) };
  } finally {
    util.removePath(incoming);
    util.removePath(tmpExtract);
  }
}

function setMapPackEnabled(gameDir, folderName, enabled) {
  if (!/^[A-Za-z0-9_.-]{1,100}$/.test(String(folderName || '')) || folderName === '.' || folderName === '..') {
    throw new Error('That map pack is not installed.');
  }
  const store = maps.paths(gameDir).store;
  const folder = path.join(store, folderName);
  if (!util.isDir(folder) || !maps.lookPack(folder)) throw new Error('That map pack is not installed.');
  const off = path.join(folder, 'off');
  if (enabled) { try { fs.unlinkSync(off); } catch {} } else fs.writeFileSync(off, '');
  return true;
}

// ---- DLC and title updates ----

function isTitleUpdateDir(dir) {
  return maps.xexEntryPoint(path.join(dir, 'game_03.xex')) === UPDATE_ENTRY;
}

function isDlcDir(dir) {
  if (isTitleUpdateDir(dir)) return false;
  const mft = util.readText(path.join(dir, 'package.mft'), '');
  if (!mft) return false;
  if (util.exists(path.join(dir, 'default.xex'))) return false;
  if (/^\s*BundleTarget\s+package:/m.test(mft)) return true;
  return /^\s*Version\s+\d+/m.test(mft) && (util.exists(path.join(dir, 'game.xex')) || util.exists(path.join(dir, 'game.xex.orig')));
}

async function installTitleUpdateDir(dir, gameDir, preferredName) {
  const p = maps.paths(gameDir);
  fs.mkdirSync(p.updates, { recursive: true });
  const name = safeName(preferredName || path.basename(dir), 'title-update');
  const dest = path.join(p.updates, name);
  if (fwd(dir) === fwd(dest)) throw new Error('That title update is already installed.');
  const incoming = path.join(p.updates, `.incoming-${Date.now()}`);
  try {
    await copyTree(dir, incoming, 'Title update');
    util.removePath(dest);
    fs.renameSync(incoming, dest);
    if (maps.xexEntryPoint(path.join(dest, 'game_03.xex')) !== UPDATE_ENTRY) {
      util.removePath(dest);
      throw new Error('That folder has a game_03.xex, but it is not Title Update 6 for Bad Company 2.');
    }
    return { kind: 'title-update', name };
  } finally { util.removePath(incoming); }
}

async function installDlcDir(dir, gameDir, preferredName, meta) {
  const p = maps.paths(gameDir);
  fs.mkdirSync(p.dlc, { recursive: true });
  const name = safeName(preferredName || path.basename(dir), 'dlc');
  const dest = path.join(p.dlc, name);
  if (fwd(dir) === fwd(dest)) throw new Error('That DLC is already installed.');
  const incoming = path.join(p.dlc, `.incoming-${Date.now()}`);
  try {
    await copyTree(dir, incoming, meta && meta.label ? meta.label : 'DLC');
    // Some packs ship game.xex.orig beside a re-signed game.xex; the original is what the game reads.
    const orig = path.join(incoming, 'game.xex.orig');
    if (util.exists(orig) && util.exists(path.join(incoming, 'game.xex'))) {
      try {
        fs.renameSync(path.join(incoming, 'game.xex'), path.join(incoming, 'game.xex.modified'));
        fs.renameSync(orig, path.join(incoming, 'game.xex'));
      } catch {}
    }
    util.removePath(dest);
    fs.renameSync(incoming, dest);
    const jsonText = meta && meta.json ? JSON.stringify(meta.json, null, 2) + '\n' : '';
    if (jsonText) {
      try { fs.writeFileSync(path.join(p.dlc, `${name}.json`), jsonText); } catch {}
    } else {
      const sibling = path.join(path.dirname(dir), `${path.basename(dir)}.json`);
      if (util.isFile(sibling)) { try { fs.copyFileSync(sibling, path.join(p.dlc, `${name}.json`)); } catch {} }
    }
    return { kind: 'dlc', name };
  } finally { util.removePath(incoming); }
}

async function scanContentDir(dir, gameDir, found, depth, tempName) {
  if (depth > 8) return;
  checkCancel();
  if (isTitleUpdateDir(dir)) {
    setProgress(null, 'Installing title update...');
    const r = await installTitleUpdateDir(dir, gameDir, tempName || path.basename(dir));
    found.updates.push(r.name);
    return;
  }
  if (isDlcDir(dir)) {
    setProgress(null, 'Installing DLC...');
    const r = await installDlcDir(dir, gameDir, tempName || path.basename(dir), null);
    found.dlc.push(r.name);
    return;
  }
  let entries = [];
  try { entries = fs.readdirSync(dir, { withFileTypes: true }); } catch { return; }
  const skip = /^(\.|node_modules$|system volume information$|\$recycle\.bin$)/i;
  for (const e of entries.sort((a, b) => a.name.localeCompare(b.name))) {
    checkCancel();
    if (e.isSymbolicLink()) continue;
    const full = path.join(dir, e.name);
    if (e.isDirectory()) {
      if (skip.test(e.name)) continue;
      await scanContentDir(full, gameDir, found, depth + 1, null);
    } else if (e.isFile()) {
      const pkg = readStfsHeader(full);
      if (pkg) await installStfsFile(full, pkg, gameDir, found);
    }
  }
}

async function installStfsFile(file, pkg, gameDir, found) {
  if (pkg.title !== TITLE_ID) {
    found.dlc.push(`Skipped ${path.basename(file)}: a package for another game.`);
    return;
  }
  const base = path.basename(file).replace(/\.[^.]+$/, '');
  const pkgName = safeName(base, `package-${Date.now()}`);
  const p = maps.paths(gameDir);
  const tmp = path.join(p.game, `.incoming-stfs-${Date.now()}-${Math.floor(Math.random() * 1e6)}`);
  try {
    await extractStfs(file, tmp);
    if (isTitleUpdateDir(tmp)) {
      const name = `tu-${pkgName}`;
      await installTitleUpdateDir(tmp, gameDir, name);
      found.updates.push(name);
    } else if (isDlcDir(tmp)) {
      await installDlcDir(tmp, gameDir, pkgName, {
        label: pkg.name || pkgName,
        json: {
          name: pkg.name || pkgName,
          nameBe: pkg.nameBe.toString('hex'),
          licenseMask: pkg.licenseMask,
          packageVersion: pkg.version,
        },
      });
      found.dlc.push(pkgName);
    } else {
      await scanContentDir(tmp, gameDir, found, 0, pkgName);
    }
  } catch (e) {
    if (e.cancelled) throw e;
    found.dlc.push(`Skipped ${path.basename(file)}: ${e.message || e}`);
  } finally {
    util.removePath(tmp);
  }
}

async function installContent(gameDir, source) {
  if (!util.exists(source)) throw new Error('The chosen DLC or update no longer exists.');
  const p = maps.paths(gameDir);
  fs.mkdirSync(p.game, { recursive: true });
  fs.mkdirSync(p.dlc, { recursive: true });
  fs.mkdirSync(p.updates, { recursive: true });
  const tmpExtract = path.join(p.game, `.incoming-extract-${Date.now()}`);
  const found = { dlc: [], updates: [] };
  try {
    if (util.isFile(source)) {
      const pkg = readStfsHeader(source);
      if (pkg) {
        await installStfsFile(source, pkg, gameDir, found);
      } else if (isArchive(source)) {
        await extractArchive(source, tmpExtract);
        setProgress(null, 'Looking for DLC and title updates...');
        await scanContentDir(tmpExtract, gameDir, found, 0, null);
      } else {
        throw new Error('Choose a DLC/title-update folder, an archive (.zip, .7z, .rar...) or an Xbox 360 package.');
      }
    } else if (util.isDir(source)) {
      setProgress(null, 'Looking for DLC and title updates...');
      await scanContentDir(source, gameDir, found, 0, null);
    } else {
      throw new Error('Choose a DLC/title-update folder or archive.');
    }
    const installed = [...found.dlc, ...found.updates].filter((x) => !/^Skipped /.test(x));
    if (!installed.length) {
      throw new Error('No Bad Company 2 DLC or Title Update 6 folder was found there. Choose the unpacked package folder (it contains package.mft) or an archive of it.');
    }
    setProgress(1, `Installed ${installed.length} package${installed.length === 1 ? '' : 's'}.`);
    return { dlc: found.dlc.filter((x) => !/^Skipped /.test(x)), updates: found.updates, skipped: found.dlc.filter((x) => /^Skipped /.test(x)) };
  } finally {
    util.removePath(tmpExtract);
  }
}

// ---- Job wrapper ----

async function runJob(kind, fn) {
  state = { running: true, kind, progress: null, text: 'Starting...', error: '', done: false, result: null, startedAt: Date.now() };
  cancelled = false;
  try {
    const result = await fn();
    state.result = result;
    if (!state.text || state.text === 'Starting...') state.text = 'Finished.';
    state.done = true;
  } catch (e) {
    state.error = e && e.message ? e.message : String(e);
    state.text = '';
    state.done = true;
  } finally {
    state.running = false;
    activeChild = null;
    cancelled = false;
  }
}

function beginInstall(kind, gameDir, source) {
  if (state.running) throw new Error('Another game files task is still running. Wait for it to finish first.');
  if (!gameDir) throw new Error('Choose a game folder first.');
  if (!['iso', 'maps', 'content'].includes(kind)) throw new Error('Unknown game files task.');
  const src = path.resolve(String(source || ''));
  if (!util.exists(src)) throw new Error('The chosen file or folder was not found.');
  void runJob(kind, () => {
    if (kind === 'iso') return installIso(gameDir, src);
    if (kind === 'maps') return installMapPack(gameDir, src);
    return installContent(gameDir, src);
  });
  return { started: true };
}

function cancel() {
  if (!state.running) return false;
  cancelled = true;
  if (activeChild && activeChild.pid) {
    try { util.killTree(activeChild.pid); } catch {}
  }
  state.text = 'Cancelling...';
  return true;
}

module.exports = {
  status, busy, beginInstall, cancel, checkDiscSource, setMapPackEnabled,
  installIso, installMapPack, installContent,
};
