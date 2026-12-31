'use strict';
// Read-only view of the BFBC2 installation: DLC/Update mounting, installed maps and weapon sets.
const fs = require('fs');
const path = require('path');
const { atoi, exists, isFile, isDir, readText } = require('./util');

const ONSLAUGHT_LEVELS = [
  ['ONS_MP_002', 'Onslaught - Valparaiso'],
  ['ONS_MP_004', 'Onslaught - Isla Inocentes'],
  ['ONS_MP_005', 'Onslaught - Atacama Desert'],
  ['ONS_MP_008', 'Onslaught - Nelson Bay'],
];

const BASE_MAPS = [
  ['MP_001', 'Panama Canal'], ['MP_002', 'Valparaiso'], ['MP_003', 'Laguna Alta'],
  ['MP_004', 'Isla Inocentes'], ['MP_005', 'Atacama Desert'], ['MP_006', 'Arica Harbor'],
  ['MP_007', 'White Pass'], ['MP_008', 'Nelson Bay'], ['MP_009', 'Laguna Presa'],
  ['MP_012', 'Port Valdez'], ['MP_SP_002', 'Cold War'], ['MP_SP_005', 'Heavy Metal'],
  ['BC1_OASIS_', 'Oasis'], ['BC1_HARVEST_DAY_', 'Harvest Day'],
  ['NAM_MP_002', 'Vietnam / Vantage Point'], ['NAM_MP_003', 'Vietnam / Hill 137'],
  ['NAM_MP_005', 'Vietnam / Cao Son Temple'], ['NAM_MP_006', 'Vietnam / Phu Bai Valley'],
  ['NAM_MP_007', 'Vietnam / Operation Hastings'],
];

const SUFFIXES = ['', 'GR', 'R', 'CQ', 'SR', 'SQR', 'SDM'];
const TITLE_UPDATE_ENTRY = 0x83201AC8;

const KINDS = [
  { key: 'all', name: 'All maps', mode: '', map: '', ids: '', more: '' },
  { key: 'conquest', name: 'Conquest', mode: 'Conquest', map: '', ids: '', more: '' },
  { key: 'rush', name: 'Rush', mode: 'Rush', map: '', ids: '', more: '' },
  { key: 'sqr', name: 'Squad rush', mode: 'Squad Rush', map: '', ids: '', more: '' },
  { key: 'sqdm', name: 'Squad deathmatch', mode: 'Squad Deathmatch', map: '', ids: '', more: '' },
  { key: 'onslaught', name: 'Onslaught', mode: 'Onslaught', map: '', ids: '', more: '' },
  { key: 'vietnam', name: 'Vietnam', mode: '', map: 'Vietnam', ids: '', more: '' },
  { key: 'bf1943', name: 'Battlefield 1943', mode: '', map: '', ids: 'BF1943_', more: '' },
  { key: 'bc1', name: 'Bad Company 1', mode: '', map: '', ids: 'BFBC1_', more: 'BC1_' },
  { key: 'bf3', name: 'Battlefield 3', mode: '', map: '', ids: 'BF3_', more: '' },
  { key: 'bf2', name: 'Battlefield 2', mode: '', map: '', ids: 'BF2_', more: '' },
];

const DLC_SETS = [
  { id: 'bf1943', prefix: 'bf1943_', bit: 2 },
  { id: 'bc1', prefix: 'bfbc1_', bit: 1 },
  { id: 'bf3', prefix: 'bf3_', bit: 4 },
];

function gameDir(value) { return path.resolve(value); }
function paths(root) {
  const g = gameDir(root);
  return {
    root, game: g,
    app: path.join(g, 'app'),
    exe: path.join(g, 'app', 'bfbc2_recomp.exe'),
    files: path.join(g, 'files'),
    discLevels: path.join(g, 'files', 'dist', 'xenon', 'levels'),
    dlc: path.join(g, 'dlc'),
    updates: path.join(g, 'title-update'),
    store: path.join(g, 'maps'),
    server: path.join(g, 'server'),
    userdata: path.join(g, 'server', 'userdata'),
    hostFile: path.join(g, 'host.txt'),
    mastersFile: path.join(g, 'masters.txt'),
  };
}

function subdirs(dir) {
  try {
    return fs.readdirSync(dir, { withFileTypes: true })
      .filter((d) => d.isDirectory() && !d.name.startsWith('.'))
      .map((d) => d.name);
  } catch { return []; }
}

function packVersion(folder) {
  const text = readText(path.join(folder, 'package.mft'), '');
  if (!text) return 0;
  let at = text.indexOf('Version');
  while (at >= 0) {
    const prev = at === 0 ? '' : text[at - 1];
    if (!prev || prev === '\n' || prev === ' ' || prev === '\t') {
      return atoi(text.slice(at + 7));
    }
    at = text.indexOf('Version', at + 7);
  }
  return 0;
}

function dlcDirs(root) {
  const p = paths(root);
  return subdirs(p.dlc).map((name) => ({ name, folder: path.join(p.dlc, name), version: packVersion(path.join(p.dlc, name)) }));
}

function findPack(root, version) {
  const hit = dlcDirs(root).find((d) => d.version === version);
  return hit ? hit.folder : '';
}

function xexEntryPoint(file) {
  let fd;
  try {
    fd = fs.openSync(file, 'r');
    const buf = Buffer.alloc(0x1000);
    const size = fs.readSync(fd, buf, 0, buf.length, 0);
    if (size < 0x20 || buf.toString('latin1', 0, 4) !== 'XEX2') return 0;
    const count = buf.readUInt32BE(0x14);
    for (let i = 0; i < count; i++) {
      if (0x20 + i * 8 > size) break;
      const off = 0x18 + i * 8;
      if (off + 8 > size) break;
      if (buf.readUInt32BE(off) === 0x00010100) return buf.readUInt32BE(off + 4);
    }
    return 0;
  } catch { return 0; } finally { if (fd !== undefined) try { fs.closeSync(fd); } catch {} }
}

function findTitleUpdate(root) {
  const p = paths(root);
  for (const name of subdirs(p.updates)) {
    const folder = path.join(p.updates, name);
    if (xexEntryPoint(path.join(folder, 'game_03.xex')) === TITLE_UPDATE_ENTRY) return folder;
  }
  return '';
}

function updateComplete(root) {
  const update3 = findPack(root, 3);
  const tu = findTitleUpdate(root);
  return { update3: !!update3, titleUpdate: !!tu, complete: !!update3 && !!tu, update3Folder: update3, tuFolder: tu };
}

function newestVersionedDlc(root) {
  let best = null;
  for (const d of dlcDirs(root)) {
    if (d.version > 0 && (!best || d.version > best.version)) best = d;
  }
  return best;
}

function dlcVersion(root) {
  if (!updateComplete(root).complete) return 0;
  const d = newestVersionedDlc(root);
  return d ? d.version : 0;
}

function scanLevelDirs(levelsDir) {
  const out = new Set();
  if (!isDir(levelsDir)) return out;
  let entries = [];
  try { entries = fs.readdirSync(levelsDir, { withFileTypes: true }); } catch { return out; }
  for (const e of entries) {
    if (!e.isDirectory()) continue;
    if (isFile(path.join(levelsDir, e.name, 'level-00.fbrb'))) out.add(e.name.toLowerCase());
  }
  return out;
}

// Level folders the game can mount right now (disc + mounted Update packages).
function mountedLevelSet(root) {
  const p = paths(root);
  const set = scanLevelDirs(p.discLevels);
  if (updateComplete(root).complete) {
    const d = newestVersionedDlc(root);
    if (d) {
      for (const name of scanLevelDirs(path.join(d.folder, 'levels'))) set.add(name);
      for (const name of scanLevelDirs(path.join(d.folder, 'dist', 'xenon', 'levels'))) set.add(name);
    }
  }
  return set;
}

function modeName(id, packById) {
  if (packById && packById.has(id)) return packById.get(id).mode.replace(/ /, '%20');
  if (id.startsWith('ONS_')) return 'Onslaught';
  if (id.endsWith('SDM')) return 'Squad%20Deathmatch';
  if (id.endsWith('SQR') || id.endsWith('SR')) return 'Squad%20Rush';
  if (id.endsWith('CQ')) return 'Conquest';
  if (id.endsWith('GR') || id.endsWith('R')) return 'Rush';
  if (id === 'MP_001' || id === 'MP_003' || id === 'MP_005' || id === 'MP_007') return 'Conquest';
  return 'Rush';
}

// ---- Custom map packs ----

function clean(text, most) {
  let s = '';
  for (const ch of String(text == null ? '' : text)) {
    const c = ch.charCodeAt(0);
    if (c < 32 || c > 126 || ch === '"' || ch === '\\') continue;
    s += ch;
  }
  s = s.split(' - ').join(' ');
  if (s.length > most) s = s.slice(0, most);
  return s.trim();
}

function nameOf(id) {
  for (const game of ['BF1943_', 'BFBC1_', 'BF3_']) {
    if (id.startsWith(game)) id = id.slice(game.length);
  }
  if (id.endsWith('_S')) id = id.slice(0, -2);
  let first = true;
  let out = '';
  for (const ch of id) {
    let c;
    if (ch === '_') c = ' ';
    else c = first ? ch : ch.toLowerCase();
    out += c;
    first = c === ' ';
  }
  return out;
}

function modeOf(text) {
  const m = String(text || '').toLowerCase();
  if (m === 'rush' || m === 'goldrush' || m === 'gold rush') return 'Rush';
  if (m.startsWith('squad') && m.endsWith('rush')) return 'Squad Rush';
  if (m.startsWith('squad') || m === 'tdm' || m === 'sdm') return 'Squad Deathmatch';
  return 'Conquest';
}

function goodPackId(id) {
  return typeof id === 'string' && id.length > 0 && id.length <= 32 && /^[A-Z0-9_]+$/.test(id);
}

function ownLevel(id) {
  return ['MP_', 'MP1_', 'MP2_', 'SP_', 'NAM_', 'ONS_', 'BC1_'].some((p) => id.startsWith(p));
}

function jsonText(v) {
  if (typeof v === 'string') return v;
  if (v && typeof v === 'object' && typeof v.text === 'string') return v.text;
  return '';
}

function readPackJson(file) {
  try {
    const s = fs.statSync(file);
    if (!s.isFile() || s.size === 0 || s.size > (4 << 20)) return null;
    return JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch { return null; }
}

function lookPack(folder) {
  for (const prog of ['default.xex', 'Default.xex', 'game.xex', 'game.xex.orig']) {
    if (exists(path.join(folder, prog))) return null;
  }
  let levels = path.join(folder, 'levels');
  if (!isDir(levels)) levels = path.join(folder, 'dist', 'xenon', 'levels');
  if (!isDir(levels)) return null;
  let note = readPackJson(path.join(folder, 'pack.json'));
  if (!note || typeof note !== 'object' || Array.isArray(note)) note = readPackJson(path.join(folder, 'install.json'));
  if (!note || typeof note !== 'object' || Array.isArray(note)) note = {};
  const about = note.levels && typeof note.levels === 'object' ? note.levels : {};
  const maps = [];
  let entries = [];
  try { entries = fs.readdirSync(levels, { withFileTypes: true }); } catch { return null; }
  for (const e of entries) {
    if (!e.isDirectory()) continue;
    const id = e.name.toUpperCase();
    if (!goodPackId(id) || ownLevel(id)) continue;
    const dir = path.join(levels, e.name);
    if (!isFile(path.join(dir, 'level-00.fbrb')) || !isFile(path.join(dir, 'loader-00.fbrb'))) continue;
    let say = about[id];
    if (!say || typeof say !== 'object') say = about[e.name];
    if (!say || typeof say !== 'object') say = {};
    let name = clean(jsonText(say.display_name), 32);
    if (!name) name = nameOf(id);
    const mode = modeOf(jsonText(say.game_mode));
    const base = jsonText(say.base);
    maps.push({ id, name, mode, common: base !== 'none', folder: dir });
  }
  if (!maps.length) return null;
  maps.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : a.id < b.id ? -1 : 1));
  let packName = clean(jsonText(note.name), 48);
  let packId = jsonText(note.id).toLowerCase().replace(/[^a-z0-9_-]/g, '').slice(0, 40);
  if (!packName) packName = maps.length === 1 ? maps[0].name : 'Map pack';
  if (!packId) packId = maps.reduce((m, x) => (x.id < m ? x.id : m), maps[0].id).toLowerCase();
  return { folder, id: packId, name: packName, maps };
}

function installedPacks(root, all = false) {
  const store = paths(root).store;
  const packs = [];
  for (const name of subdirs(store)) {
    const folder = path.join(store, name);
    if (!all && exists(path.join(folder, 'off'))) continue;
    const pack = lookPack(folder);
    if (pack) packs.push(pack);
  }
  packs.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : a.id < b.id ? -1 : 1));
  return packs;
}

// Maps that are registered (only with Update 3 mounted), in map-pack order.
function registeredPackMaps(root) {
  if (dlcVersion(root) !== 3) return [];
  const out = [];
  for (const pack of installedPacks(root)) {
    for (const m of pack.maps) out.push({ ...m, pack });
  }
  return out;
}

function installedLevels(root) {
  const set = mountedLevelSet(root);
  const packs = registeredPackMaps(root);
  const packById = new Map();
  for (const m of packs) packById.set(m.id, m);
  const levels = [];
  const has = (id) => set.has(id.toLowerCase());
  for (const [id, label] of ONSLAUGHT_LEVELS) if (has(id)) levels.push({ id, label });
  for (const [code, name] of BASE_MAPS) {
    for (const suffix of SUFFIXES) {
      const id = code + suffix;
      if (!has(id)) continue;
      let mode = modeName(id, packById);
      if (mode.startsWith('Squad%20')) mode = 'Squad ' + mode.slice(8);
      levels.push({ id, label: `${mode} - ${name}` });
    }
  }
  for (const m of packs) levels.push({ id: m.id, label: `${m.mode} - ${m.name}` });
  return levels.map((l) => ({ ...l, ...rotationEntry(l) }));
}

function parts(label) {
  const s = String(label || '');
  const at = s.indexOf(' - ');
  if (at < 0) return ['', s];
  return [s.slice(0, at), s.slice(at + 3)];
}

function rotationEntry(level) {
  const [mode, rawName] = parts(level.label);
  const id = level.id;
  let game = 'PACK';
  if (id.startsWith('BFBC1_')) game = 'BC1';
  else if (id.startsWith('BF1943_')) game = '1943';
  else if (id.startsWith('BF2_')) game = 'BF2';
  else if (id.startsWith('BF3_')) game = 'BF3';
  else if (id.startsWith('NAM_')) game = 'NAM';
  else if (id.startsWith('MP_') || id.startsWith('ONS_') || id.startsWith('BC1_')) game = 'BC2';
  let name = rawName;
  if (id.startsWith('NAM_') && name.startsWith('Vietnam / ')) name = name.slice('Vietnam / '.length);
  return { game, mode, name };
}

function rotationName(id, levels) {
  const level = (levels || []).find((l) => l.id === id);
  if (!level) return id;
  const { game, name, mode } = rotationEntry(level);
  let short = mode;
  if (short === 'Conquest') short = 'CQ';
  else if (short === 'Squad Rush') short = 'SQR';
  else if (short === 'Squad Deathmatch') short = 'SQDM';
  return `${game} / ${name}${short ? ` (${short})` : ''}`;
}

function shows(kind, id, mode, mapName) {
  if (kind.mode && mode !== kind.mode) return false;
  if (kind.ids && !(id.startsWith(kind.ids) || (kind.more && id.startsWith(kind.more)))) return false;
  if (kind.map && !String(mapName || '').startsWith(kind.map)) return false;
  return true;
}

// ---- Armory / weapon sets ----

function findArmoryFile(root, id) {
  if (id === 'maps') return '';
  const file = `${id}-00.fbrb`;
  let best = '', bestTime = -1;
  for (const pack of installedPacks(root)) {
    for (const base of [path.join(pack.folder, 'dist', 'xenon', 'armory'), path.join(pack.folder, 'armory')]) {
      const full = path.join(base, file);
      try {
        const st = fs.statSync(full);
        if (st.isFile() && st.mtimeMs > bestTime) { best = full; bestTime = st.mtimeMs; }
      } catch {}
    }
  }
  return best;
}

function installedDlcsBits(root) {
  const packs = installedPacks(root);
  let bits = 0;
  for (const d of DLC_SETS) {
    if (!findArmoryFile(root, d.id)) continue;
    if (packs.some((p) => p.maps.some((m) => m.id.toLowerCase().startsWith(d.prefix)))) bits |= d.bit;
  }
  return bits;
}

function namCommonFile(root) {
  const p = paths(root);
  const candidates = [];
  if (updateComplete(root).complete) {
    const d = newestVersionedDlc(root);
    if (d) {
      candidates.push(path.join(d.folder, 'levels', 'nam_common', 'level-00.fbrb'));
      candidates.push(path.join(d.folder, 'dist', 'xenon', 'levels', 'nam_common', 'level-00.fbrb'));
      candidates.push(path.join(d.folder, 'levels', 'NAM_COMMON', 'level-00.fbrb'));
    }
  }
  for (const d of dlcDirs(root)) {
    candidates.push(path.join(d.folder, 'levels', 'nam_common', 'level-00.fbrb'));
    candidates.push(path.join(d.folder, 'dist', 'xenon', 'levels', 'nam_common', 'level-00.fbrb'));
    candidates.push(path.join(d.folder, 'levels', 'NAM_COMMON', 'level-00.fbrb'));
  }
  candidates.push(path.join(p.files, 'dist', 'xenon', 'levels', 'nam_common', 'level-00.fbrb'));
  candidates.push(path.join(p.files, 'levels', 'nam_common', 'level-00.fbrb'));
  return candidates.find((c) => isFile(c)) || '';
}

function weaponAvailability(root) {
  const bits = installedDlcsBits(root);
  const bc2 = !!findArmoryFile(root, 'bc2');
  const all = !!findArmoryFile(root, 'all');
  const nam = !!namCommonFile(root);
  const out = {};
  out.maps = { available: true, why: '' };
  out.bc2 = { available: true, why: '' };
  out.bc1 = { available: !!(bits & 1), why: bits & 1 ? '' : 'Needs a map pack with Bad Company 1 maps and its armory.' };
  out.bf1943 = { available: !!(bits & 2), why: bits & 2 ? '' : 'Needs a map pack with Battlefield 1943 maps and its armory.' };
  out.bf3 = { available: !!(bits & 4), why: bits & 4 ? '' : 'Needs a map pack with Battlefield 3 maps and its armory.' };
  out.all = { available: bits !== 0, why: bits !== 0 ? '' : 'Needs an installed map pack with its own armory.' };
  out.vietnam = {
    available: (bc2 || all) && nam,
    why: (bc2 || all) && nam ? '' : 'Needs the Bad Company 2 armory and the Vietnam common levels (Update 3).',
  };
  return out;
}

function diagnostics(root) {
  const p = paths(root);
  const u = updateComplete(root);
  const versions = dlcDirs(root).map((d) => ({ name: d.name, version: d.version }));
  const packsAll = installedPacks(root, true);
  const packsOn = installedPacks(root);
  const levels = installedLevels(root);
  return {
    root, game: p.game, exe: p.exe, exeExists: isFile(p.exe),
    gameFilesExists: isDir(p.files),
    discLevelsExists: isDir(p.discLevels),
    update3: u.update3, titleUpdate: u.titleUpdate, complete: u.complete,
    update3Folder: u.update3Folder, tuFolder: u.tuFolder,
    dlcVersion: dlcVersion(root), dlc: versions,
    packs: packsAll.map((pack) => ({
      id: pack.id, name: pack.name, folder: pack.folder, folderName: path.basename(pack.folder),
      enabled: !exists(path.join(pack.folder, 'off')),
      maps: pack.maps.map((m) => ({ id: m.id, name: m.name, mode: m.mode })),
    })),
    packsEnabled: packsOn.length,
    levelsCount: levels.length,
    weapons: weaponAvailability(root),
  };
}

module.exports = {
  KINDS, ONSLAUGHT_LEVELS, BASE_MAPS, paths, gameDir,
  packVersion, dlcDirs, findPack, xexEntryPoint, findTitleUpdate, updateComplete,
  dlcVersion, mountedLevelSet, modeName, lookPack, installedPacks, installedLevels,
  parts, rotationEntry, rotationName, shows, clean, nameOf, modeOf,
  findArmoryFile, installedDlcsBits, namCommonFile, weaponAvailability, diagnostics,
};
