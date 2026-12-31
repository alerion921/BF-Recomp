'use strict';
// Downloadable content (Xbox 360 marketplace packages) for Bad Company 2.
//
// Each package is unpacked once into Games\<id>\dlc\<package name>\. Switching it
// on links that folder into the game's user data the way ReXGlue's content
// manager expects downloaded content:
//   userdata\0000000000000000\<title>\00000002\<package name>\          (the files)
//   userdata\0000000000000000\<title>\Headers\00000002\<package name>.header
// Switching it off removes the link and the header; the files stay unpacked.
//
// Title Update 6 is unpacked into Games\<id>\title-update\<package name>\ and linked as
//   userdata\0000000000000000\<title>\000B0000\<package name>\
// where the game looks for it. It brings game_03.xex, a newer program that runs in place of
// Update 3's game.xex (PS Restored's servers need it), so with it installed,
// "Build DLC support" translates that program for the pack.

const fs = require('fs');
const path = require('path');
const { run, rmrf, readJson, writeJson } = require('./util');
const toolchain = require('./toolchain');

const CONTENT_TYPE = 2; // marketplace content
const UPDATE_TYPE = 0x000B0000; // title update
// Title Update 6's multiplayer program: game_03.xex, entry point 0x83201AC8. It replaces the
// game.xex of the pack whose package.mft says Version 3 (Update 3).
const UPDATE_PROGRAM = { bfbc2: { file: 'game_03.xex', entry: 0x83201AC8, replaces: 3 } };
const UPDATE_PREFIX = 'tu:';
// PS Restored's plugin for online play on their servers (their download, not ours). It lives where
// Xenia keeps plugins, userdata\plugins\454108A8, beside the console.key and plugin.log it writes;
// switched off it is renamed .off. "Build DLC support" translates it with Title Update 6's program.
const PLUGIN = { bfbc2: { file: 'psrestored-bfbc2.xex', folder: ['plugins', '454108A8'], marker: 'PS Restored plugin bfbc2' } };
const PLUGIN_ID = 'psr:plugin';
const HDD_DEVICE = 1;
const TITLES = { bfbc2: 0x454108A8 };
// Map packs: maps that the game never had, made with the Battlefield Map Conversion Tool. They are not marketplace
// content: each has a folder Games\<id>\maps\<pack> with pack.json and levels\<MAP>, which the game reads itself
// (BFBC2-recomp/src/bfbc2_map_packs.cpp, which has the same rules). A file "off" in it switches it off.
const MAPS_PREFIX = 'maps:';

const hex8 = (n) => n.toString(16).toUpperCase().padStart(8, '0');
const exists = (p) => { try { fs.lstatSync(p); return true; } catch { return false; } };

function dirs(root, id) {
  const game = path.join(root, 'Games', id);
  const title = hex8(TITLES[id]);
  const common = path.join(game, 'userdata', '0000000000000000', title);
  return {
    store: path.join(game, 'dlc'),
    content: path.join(common, hex8(CONTENT_TYPE)),
    headers: path.join(common, 'Headers', hex8(CONTENT_TYPE)),
    updateStore: path.join(game, 'title-update'),
    updates: path.join(common, hex8(UPDATE_TYPE)),
  };
}

// PS Restored's plugin file in the user data, switched on or off.
function pluginPaths(root, id) {
  const u = PLUGIN[id];
  if (!u) return null;
  const dir = path.join(root, 'Games', id, 'userdata', ...u.folder);
  return { dir, on: path.join(dir, u.file), off: path.join(dir, `${u.file}.off`) };
}
// The switched-on plugin, or null.
function pluginXex(root, id) {
  const p = pluginPaths(root, id);
  return p && fs.existsSync(p.on) ? p.on : null;
}
// Whether a file is PS Restored's plugin for this game.
function isPlugin(id, file) {
  const u = PLUGIN[id];
  if (!u) return false;
  try {
    const st = fs.statSync(file);
    if (st.size > 4 * 1024 * 1024) return false;
    const b = fs.readFileSync(file);
    return b.toString('latin1', 0, 4) === 'XEX2' && b.includes(Buffer.from(u.marker, 'latin1'));
  } catch { return false; }
}

// Reads an STFS package header: null when the file is not one.
function readPackage(file) {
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
      magic: magic.trim(), contentType: h.readUInt32BE(0x344), size: Number(h.readBigUInt64BE(0x34C)),
      version: h.readUInt32BE(0x358), title: h.readUInt32BE(0x360), name, nameBe, licenseMask,
    };
  } catch {
    return null;
  } finally {
    if (fd !== undefined) fs.closeSync(fd);
  }
}

const KINDS = { 0x00000001: 'a saved game', 0x00010000: 'a profile', 0x00020000: 'a gamer picture', 0x00030000: 'a dashboard theme',
  0x00080000: 'a demo', 0x00090000: 'a video', 0x000D0000: 'an Arcade game', 0x00007000: 'a Games on Demand copy' };

// Why a package can't be installed for this game, or null when it can.
function rejectReason(id, p) {
  if (p.title !== TITLES[id]) return `a package for another game (title ID ${hex8(p.title)})`;
  if (p.contentType === UPDATE_TYPE) return UPDATE_PROGRAM[id] ? null : 'a title update, which this game doesn\'t take';
  if (p.contentType !== CONTENT_TYPE) return KINDS[p.contentType] ? `${KINDS[p.contentType]}, not downloadable content` : `not downloadable content (type ${hex8(p.contentType)})`;
  return null;
}

// The packages for this game in a file or (recursively) a folder. Archives are not opened here.
function findPackages(id, source) {
  const found = [];
  const skipped = [];
  const look = (file) => {
    const p = readPackage(file);
    if (!p) return;
    const why = rejectReason(id, p);
    if (why) skipped.push(`${path.basename(file)}: ${why}`);
    else found.push({ file, pkg: path.basename(file), ...p });
  };
  const walk = (dir, depth) => {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const f = path.join(dir, e.name);
      if (e.isDirectory()) { if (depth < 6) walk(f, depth + 1); } else if (e.isFile()) look(f);
    }
  };
  const st = fs.statSync(source);
  if (st.isDirectory()) walk(source, 0); else look(source);
  return { found, skipped };
}

// ---- Archives (.zip, .7z, .rar, .tar…) ----

const ARCHIVE_EXT = /\.(zip|7z|rar|tar|tgz|gz|xz|bz2|zst|cab)$/i;
function isArchive(file) {
  let fd;
  try {
    fd = fs.openSync(file, 'r');
    const b = Buffer.alloc(8);
    fs.readSync(fd, b, 0, 8, 0);
    if (b.readUInt32BE(0) === 0x504B0304 || b.readUInt32BE(0) === 0x504B0506) return true;          // zip
    if (b.subarray(0, 6).equals(Buffer.from([0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C]))) return true;      // 7z
    if (b.toString('latin1', 0, 4) === 'Rar!') return true;                                          // rar
    if (b.readUInt16BE(0) === 0x1F8B || b.subarray(0, 6).equals(Buffer.from([0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00]))) return true; // gz, xz
  } catch { return false; } finally { if (fd !== undefined) fs.closeSync(fd); }
  return ARCHIVE_EXT.test(file) && !readPackage(file);
}

// 7-Zip when it's installed (fastest, every format), else the tar.exe Windows ships (libarchive).
function archiver() {
  const pf = [process.env.ProgramW6432, process.env.ProgramFiles, process.env['ProgramFiles(x86)']].filter(Boolean);
  for (const d of pf) {
    const z = path.join(d, '7-Zip', '7z.exe');
    if (fs.existsSync(z)) return { kind: '7z', exe: z };
  }
  const tar = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'tar.exe');
  if (fs.existsSync(tar)) return { kind: 'tar', exe: tar };
  throw new Error('Opening archives needs 7-Zip or Windows 10 (1803) or newer. Unpack the archive yourself and add the folder instead.');
}

async function archiveSize(job, tool, file) {
  let total = 0;
  const args = tool.kind === '7z' ? ['l', '-slt', '-ba', '-p-', file] : ['-tvf', file];
  try {
    await run(job, tool.exe, args, {}, (line) => {
      const m = tool.kind === '7z' ? /^Size = (\d+)$/.exec(line.trim()) : /^-\S*\s+\d+\s+\S+\s+\S+\s+(\d+)\s/.exec(line);
      if (m) total += Number(m[1]);
    });
  } catch (e) {
    if (e.cancelled) throw e;
    return null;
  }
  return total || null;
}

async function extract(job, file, out) {
  const tool = archiver();
  const name = path.basename(file);
  job.log(`Opening ${name} with ${tool.kind === '7z' ? '7-Zip' : 'Windows tar'}`);
  const total = await archiveSize(job, tool, file);
  const free = freeSpace(out);
  if (total && free != null && free < total * 2 + 512 * 1024 * 1024) {
    throw new Error(`Not enough disk space to install from ${name}: it needs about ${fmtBytes(total * 2)} free while installing, and the drive has ${fmtBytes(free)}.`);
  }
  fs.mkdirSync(out, { recursive: true });
  const timer = setInterval(() => {
    const got = dirSize(out);
    job.progress(total ? Math.min(0.99, got / total) : null, `Unpacking ${name}: ${fmtBytes(got)}${total ? ` of ${fmtBytes(total)}` : ''}`);
  }, 700);
  try {
    const args = tool.kind === '7z' ? ['x', '-y', '-p-', '-bd', '-bso0', `-o${out}`, file] : ['-xf', file, '-C', out];
    await run(job, tool.exe, args, {}, (line) => job.quiet(line));
  } catch (e) {
    if (e.cancelled) throw e;
    throw new Error(`Couldn't open ${name}${/password|encrypt/i.test(e.output || '') ? ': it is password protected' : ''}. Unpack it yourself and add the folder instead.`);
  } finally {
    clearInterval(timer);
  }
}

function freeSpace(dir) {
  try {
    let d = dir;
    while (!fs.existsSync(d)) d = path.dirname(d);
    const s = fs.statfsSync(d);
    return s.bavail * s.bsize;
  } catch { return null; }
}

const fmtBytes = (n) => (n >= 1024 ** 3 ? `${(n / 1024 ** 3).toFixed(1)} GB` : `${Math.max(1, Math.round(n / 1024 ** 2))} MB`);

// An already unpacked pack: its package.mft has package: bundles and it runs its own game.xex.
// (The disc has a package.mft too, but with game: bundles only.)
function isLooseDlc(dir) {
  try {
    if (!fs.existsSync(path.join(dir, 'game.xex')) && !fs.existsSync(path.join(dir, 'game.xex.orig'))) return false;
    const mft = fs.readFileSync(path.join(dir, 'package.mft'), 'latin1');
    return /^\s*Version\s+\d+/m.test(mft) && /^\s*BundleTarget\s+package:/m.test(mft);
  } catch { return false; }
}

// ---- Map packs

const isDir = (p) => { try { return fs.statSync(p).isDirectory(); } catch { return false; } };
const isFile = (p) => { try { return fs.statSync(p).isFile(); } catch { return false; } };
const plain = (s, most) => String(s || '').replace(/[^\x20-\x7e]|["\\]/g, '').replace(/ - /g, ' ').trim().slice(0, most).trim();
function modeOf(text) {
  const m = String(text || '').toLowerCase();
  if (m === 'rush' || m === 'goldrush' || m === 'gold rush') return 'Rush';
  if (m.startsWith('squad') && m.endsWith('rush')) return 'Squad Rush';
  return m.startsWith('squad') || m === 'tdm' || m === 'sdm' ? 'Squad Deathmatch' : 'Conquest';
}
function mapName(id) {
  return id.replace(/^(BF1943|BFBC1)_/, '').replace(/_S$/, '').toLowerCase().replace(/_/g, ' ').replace(/(^| )[a-z]/g, (c) => c.toUpperCase());
}
const SOUNDS = 'streaming_sounds-00.fbrb';
// The pack in a folder, as the tool writes it (dist/xenon/levels or levels) or as it is installed; null: there is none.
function lookMaps(dir) {
  // The disc and the store's own packs have levels too.
  if (['default.xex', 'Default.xex', 'game.xex', 'game.xex.orig'].some((x) => fs.existsSync(path.join(dir, x)))) return null;
  const levels = [path.join(dir, 'levels'), path.join(dir, 'dist', 'xenon', 'levels')].find(isDir);
  if (!levels) return null;
  let note = readJson(path.join(dir, 'pack.json'), null);
  if (!note || typeof note !== 'object') note = readJson(path.join(dir, 'install.json'), null) || {};
  const maps = [];
  for (const name of fs.readdirSync(levels)) {
    const id = name.toUpperCase(), folder = path.join(levels, name);
    if (!/^[A-Z0-9_]{1,32}$/.test(id) || /^(MP|MP1|MP2|SP|NAM|ONS|BC1)_/.test(id)) continue;
    if (!isFile(path.join(folder, 'level-00.fbrb')) || !isFile(path.join(folder, 'loader-00.fbrb'))) continue;
    const say = (note.levels || {})[id] || (note.levels || {})[name] || {};
    maps.push({ id, folder, name: plain(say.display_name, 32) || mapName(id), mode: modeOf(say.game_mode), base: say.base === 'none' ? 'none' : 'common' });
  }
  if (!maps.length) return null;
  maps.sort((a, b) => (a.name < b.name ? -1 : 1));
  // The maps' ambience and music, read while they play.
  const sounds = [path.join(dir, SOUNDS), path.join(dir, 'dist', 'xenon', SOUNDS)].find(isFile) || null;
  // What the game loads with a weapon that only the maps have, when somebody carries it.
  const arms = [path.join(dir, 'async', 'weapon'), path.join(dir, 'dist', 'xenon', 'async', 'weapon')].find(isDir);
  const weapons = arms ? fs.readdirSync(arms).filter((n) => /^(bf1943|bfbc1|bf3)_[a-z0-9_]+-00\.fbrb$/i.test(n)).map((n) => path.join(arms, n)) : [];
  // The weapon and class sets that can be put over any hosted map.
  const armoryDir = [path.join(dir, 'armory'), path.join(dir, 'dist', 'xenon', 'armory')].find(isDir);
  const armory = armoryDir ? fs.readdirSync(armoryDir).filter((n) => /^[a-z0-9_]+-00\.fbrb$/i.test(n)).map((n) => path.join(armoryDir, n)) : [];
  // Match the in-game installer. Per-level voices travel with the level,
  // but the language streams and common voice banks live outside it.
  const base = path.dirname(levels);
  const voices = [];
  for (const sub of ['', 'levels/mp2_common/vo']) {
    const folder = path.join(base, sub);
    if (!isDir(folder)) continue;
    const pattern = sub ? /^[a-z]{2,8}-00\.fbrb$/i : /^(vo|streaming_vo_[a-z]{2,8})-00\.fbrb$/i;
    for (const file of fs.readdirSync(folder)) {
      if (pattern.test(file) && isFile(path.join(folder, file))) voices.push(path.join(sub, file));
    }
  }
  return { dir, maps, sounds, weapons, armory, base, voices, name: plain(note.name, 48) || (maps.length === 1 ? maps[0].name : 'Map pack'),
    id: String(note.id || '').toLowerCase().replace(/[^a-z0-9_-]/g, '').slice(0, 40) || maps.map((m) => m.id).sort()[0].toLowerCase() };
}
const mapsStore = (root, id) => path.join(root, 'Games', id, 'maps');
// Resolve only known map layouts. Never treat an unrecognized folder
// selected in the map picker as a recursive DLC or plugin import.
function mapFolder(dir) {
  if (path.basename(dir).toLowerCase() === 'levels') dir = path.dirname(dir);
  if (path.basename(dir).toLowerCase() === 'xenon' && path.basename(path.dirname(dir)).toLowerCase() === 'dist') {
    dir = path.dirname(path.dirname(dir));
  }
  for (const candidate of [dir, path.join(dir, 'pack_loose'), path.join(dir, 'pack_dlc')]) {
    const pack = lookMaps(candidate);
    if (pack) return pack;
  }
  throw new Error(`No map pack found in ${path.basename(dir)}. Choose pack_loose, pack_dlc or the folder containing levels.`);
}
function mapPacks(root, id) {
  const store = mapsStore(root, id);
  let names = [];
  try { names = fs.readdirSync(store).filter((n) => !n.startsWith('.') && isDir(path.join(store, n))); } catch { /* none */ }
  return names.map((n) => ({ ...lookMaps(path.join(store, n)), folder: n, on: !fs.existsSync(path.join(store, n, 'off')) })).filter((p) => p.maps);
}
const mapsFolder = (root, id, pkg) => {
  const name = pkg.slice(MAPS_PREFIX.length);
  if (!mapPacks(root, id).some((p) => p.folder === name)) throw new Error('That map pack is not installed.');
  return path.join(mapsStore(root, id), name);
};

// The SDK's XCONTENT_AGGREGATE_DATA (0x148 bytes) plus the license mask.
function headerBytes(id, pkg, nameBe, licenseMask) {
  const b = Buffer.alloc(0x148);
  b.writeUInt32BE(HDD_DEVICE, 0x000);
  b.writeUInt32BE(CONTENT_TYPE, 0x004);
  nameBe.copy(b, 0x008, 0, Math.min(nameBe.length, 0x100));
  b.write(pkg.slice(0, 42), 0x108, 'latin1');
  b.writeBigUInt64BE(0n, 0x138); // xuid: shared by every profile
  b.writeUInt32BE(TITLES[id], 0x140);
  if (!licenseMask) return b;
  const m = Buffer.alloc(4);
  m.writeUInt32LE(licenseMask >>> 0, 0);
  return Buffer.concat([b, m]);
}

// "Version N" from the package's package.mft (Bad Company 2's DLC numbering).
function mftVersion(dir) {
  try {
    const m = /^\s*Version\s+(\d+)/m.exec(fs.readFileSync(path.join(dir, 'package.mft'), 'latin1'));
    return m ? Number(m[1]) : null;
  } catch { return null; }
}

function dirSize(dir) {
  let n = 0;
  try {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const f = path.join(dir, e.name);
      n += e.isDirectory() ? dirSize(f) : fs.statSync(f).size;
    }
  } catch { /* gone */ }
  return n;
}

const isEnabled = (D, pkg) => exists(path.join(D.content, pkg)) && exists(path.join(D.headers, `${pkg}.header`));

// Level folder names -> map names. The packs are cumulative: each later update carries
// everything in the earlier ones plus its own maps.
const MAPS = { mp_001: 'Panama Canal', mp_002: 'Valparaiso', mp_003: 'Laguna Alta', mp_004: 'Isla Inocentes', mp_005: 'Atacama Desert',
  mp_006: 'Arica Harbor', mp_007: 'White Pass', mp_008: 'Nelson Bay', mp_009: 'Laguna Presa', mp_012: 'Port Valdez',
  mp_sp_002: 'Cold War', mp_sp_005: 'Heavy Metal', bc1_harvest_day: 'Harvest Day', bc1_oasis: 'Oasis',
  nam_mp_002: 'Vantage Point', nam_mp_003: 'Hill 137', nam_mp_005: 'Cao Son Temple', nam_mp_006: 'Phu Bai Valley', nam_mp_007: 'Operation Hastings' };

// What a pack adds, from its levels folder: { name, about, maps } or null (no levels).
function describe(dir) {
  let levels;
  try { levels = fs.readdirSync(path.join(dir, 'levels')).map((n) => n.toLowerCase()); } catch { return null; }
  const base = (n) => n.replace(/_?(cq|gr|sr|sdm|r)$/, '');
  const named = (pre) => [...new Set(levels.filter((n) => n.startsWith(pre) && !n.endsWith('_common')).map(base))]
    .map((c) => MAPS[c] || c.toUpperCase());
  const nam = named('nam_'), bc1 = named('bc1_'), sp = named('mp_sp_');
  const ons = named('ons_mp_').length ? [...new Set(levels.filter((n) => n.startsWith('ons_mp_')).map((n) => n.slice(4)))].map((c) => MAPS[c] || c.toUpperCase()) : [];
  const launch = named('mp_0');
  if (!nam.length && !bc1.length && !sp.length && !ons.length && !launch.length) return null;
  const extra = [...bc1, ...sp];
  if (nam.length) {
    return { name: 'Vietnam & VIP Maps',
      about: `Adds the five Vietnam expansion maps (${nam.join(', ')}) and four more maps (${extra.join(', ')}). Includes Updates 1 and 2.`,
      maps: [...nam, ...extra] };
  }
  if (bc1.length) return { name: 'Bad Company 1 Maps', about: `Adds ${extra.join(' and ')}.`, maps: extra };
  if (ons.length) {
    const names = ons.length > 1 ? `${ons.slice(0, -1).join(', ')} and ${ons[ons.length - 1]}` : ons[0];
    return { name: 'Onslaught',
      about: `Adds the four-player co-op Onslaught mode on ${names}. Includes Update 1.`,
      maps: ons.map((m) => `${m} (Onslaught)`) };
  }
  return { name: 'Extra Map Modes',
    about: 'Adds Squad Rush, Squad Deathmatch and extra Conquest and Rush layouts for the 10 launch maps.', maps: launch };
}

// The unpacked packages, oldest update first.
function list(root, id) {
  if (!TITLES[id]) return [];
  const D = dirs(root, id);
  let names = [];
  try { names = fs.readdirSync(D.store, { withFileTypes: true }).filter((e) => e.isDirectory() && !e.name.startsWith('.')).map((e) => e.name); } catch { /* none */ }
  return names.map((pkg) => {
    const info = readJson(path.join(D.store, `${pkg}.json`), {});
    const d = info.update != null ? describe(path.join(D.store, pkg)) : null;
    const vip = !d && /^vip\b/i.test(info.name || '');
    return {
      id: pkg, name: d ? d.name : info.name || pkg,
      about: d ? d.about : vip ? 'The VIP code package: unlocks the VIP license. It adds no maps of its own.' : null,
      package: info.name || pkg,
      update: info.update ?? null, size: info.size ?? null,
      installed: info.installed || null, enabled: isEnabled(D, pkg), maps: d ? d.maps : info.maps || [],
    };
  }).sort((a, b) => (a.update ?? 99) - (b.update ?? 99) || a.name.localeCompare(b.name));
}

const shaCache = new Map();
function xexSha(file) {
  let st;
  try { st = fs.statSync(file); } catch { return null; }
  const key = `${file}|${st.size}|${st.mtimeMs}`;
  if (!shaCache.has(key)) shaCache.set(key, require('crypto').createHash('sha256').update(fs.readFileSync(file)).digest('hex'));
  return shaCache.get(key);
}
const packXex = (root, id, pkg) => path.join(dirs(root, id).store, pkg, 'game.xex');

// The entry point in an XEX2 file's headers, or null.
function xexEntry(file) {
  try {
    const b = Buffer.alloc(0x400);
    const fd = fs.openSync(file, 'r');
    try { fs.readSync(fd, b, 0, b.length, 0); } finally { fs.closeSync(fd); }
    if (b.toString('latin1', 0, 4) !== 'XEX2') return null;
    const n = b.readUInt32BE(0x14);
    for (let i = 0; i < n && 0x20 + i * 8 <= b.length; i++) {
      if (b.readUInt32BE(0x18 + i * 8) === 0x00010100) return b.readUInt32BE(0x1C + i * 8);
    }
  } catch { /* not readable */ }
  return null;
}

// The installed title updates (unpacked, in Games\<id>\title-update), with whether each is linked in.
function updates(root, id) {
  const D = dirs(root, id);
  let names = [];
  try { names = fs.readdirSync(D.updateStore, { withFileTypes: true }).filter((e) => e.isDirectory() && !e.name.startsWith('.')).map((e) => e.name); } catch { /* none */ }
  const u = UPDATE_PROGRAM[id];
  return names.map((pkg) => {
    const info = readJson(path.join(D.updateStore, `${pkg}.json`), {});
    const program = u ? path.join(D.updateStore, pkg, u.file) : null;
    return { id: pkg, name: info.name || pkg, size: info.size ?? null, installed: info.installed || null,
      enabled: exists(path.join(D.updates, pkg)), program: program && xexEntry(program) === u.entry ? program : null };
  });
}
// The switched-on title update's program, or null.
function updateXex(root, id) {
  const on = updates(root, id).find((t) => t.enabled && t.program);
  return on ? on.program : null;
}
// The program the game runs with this pack the newest one switched on: Title Update 6's when it
// replaces the pack's own.
function programFor(root, id, pack) {
  const u = UPDATE_PROGRAM[id];
  const t = u && pack.update === u.replaces ? updateXex(root, id) : null;
  return t || packXex(root, id, pack.id);
}

// The newest installed pack with its own game.xex: what "Build DLC support" translates.
function newestXex(root, id) {
  const best = list(root, id).filter((p) => p.update != null && fs.existsSync(packXex(root, id, p.id))).pop();
  if (!best) return null;
  const xex = programFor(root, id, best);
  return { pack: best, xex, titleUpdate: xex !== packXex(root, id, best.id) };
}

// Default.xex runs the game.xex of the newest switched-on pack, so that program must be
// the one the installed build translated (state.json dlcXex = its SHA-256).
const builtSha = (root, id) => readJson(path.join(root, 'Games', id, 'state.json'), {}).dlcXex || null;
function runs(root, id, packs) {
  const top = packs.filter((p) => p.enabled && p.update != null).pop();
  if (!top) return { ok: true, pack: null };
  const ok = !!builtSha(root, id) && xexSha(programFor(root, id, top)) === builtSha(root, id);
  return { ok, pack: top };
}
const notBuilt = (p) => `With ${p.name} on, the game runs the program that comes with it (Update ${p.update}), and this build doesn't include it. `
  + 'Use Build DLC support first, otherwise the game would crash.';

// Whether the packs can be switched on, and what the build supports.
function support(root, id) {
  const packs = list(root, id);
  const n = newestXex(root, id);
  const sha = builtSha(root, id);
  const built = sha ? packs.find((p) => p.update != null && xexSha(programFor(root, id, p)) === sha) : null;
  const after = (p) => (p.enabled || p.update == null ? { ok: true }
    : runs(root, id, packs.map((q) => (q.id === p.id ? { ...q, enabled: true } : q))));
  return {
    built: built ? built.id : null,
    needsBuild: !!n && (!built || built.id !== n.pack.id),
    newest: n ? `${n.pack.name}${n.titleUpdate ? ' with Title Update 6' : ''}` : null,
    packs: packs.map((p) => { const r = after(p); return { ...p, canEnable: r.ok, why: r.ok ? '' : notBuilt(r.pack) }; }),
  };
}

// The update packs carry the DLC data but grant no licenses: on a console those came from
// separate small purchase packages whose package.mft is only "ProvideLicense <name>" lines
// (the VIP code's pack is one: "ProvideLicense ciab"). Default.xex collects those lines from
// every non-authoritative package and hands them to the game, which locks any level whose
// LevelDescription "Licenses" isn't among them. So the launcher writes such a package itself,
// granting the licenses of the levels the switched-on packs contain.
const LICENSE_PKG = { bfbc2: '454108A8FFFFFFFF' };
const LEVEL_LICENSES = [
  ['nam', /^nam_/],
  ['ons', /^ons_/],
  ['sqr', /^mp_(001|002|005|012)sr$/],
  ['ciab', /^(bc1_|mp_sp_)|^mp_(001sdm|003|003sr|005gr|006cq|007gr|008|008cq|008sdm|009gr|009sr|012cq)$/],
];
// SPECACT kits, shipped in the same packs.
const KIT_LICENSES = ['ka', 'ke', 'km', 'kr'];

function licensesFor(root, id) {
  const D = dirs(root, id);
  const got = new Set();
  for (const p of list(root, id)) {
    if (!p.enabled || p.update == null) continue;
    let levels = [];
    try { levels = fs.readdirSync(path.join(D.store, p.id, 'levels')).map((n) => n.toLowerCase()); } catch { /* none */ }
    for (const [lic, re] of LEVEL_LICENSES) if (levels.some((n) => re.test(n))) got.add(lic);
    if (levels.length) KIT_LICENSES.forEach((k) => got.add(k));
  }
  return [...got];
}

// Writes (or removes, when nothing is switched on) the launcher's license package.
function syncLicenses(root, id) {
  if (!LICENSE_PKG[id]) return [];
  const D = dirs(root, id);
  const pkg = LICENSE_PKG[id];
  const dir = path.join(D.content, pkg);
  const header = path.join(D.headers, `${pkg}.header`);
  const lic = licensesFor(root, id);
  if (!lic.length) {
    rmrf(dir);
    rmrf(header);
    return lic;
  }
  // Same layout as a console license pack: CRLF lines, well under Default.xex's 512-byte read.
  const mft = [`Signature ${'0'.repeat(40)}`, ...lic.map((l) => `ProvideLicense ${l}`)].join('\r\n') + '\r\n';
  if (exists(dir) && fs.lstatSync(dir).isSymbolicLink()) fs.unlinkSync(dir);
  fs.mkdirSync(dir, { recursive: true });
  fs.mkdirSync(D.headers, { recursive: true });
  fs.writeFileSync(path.join(dir, 'package.mft'), mft, 'latin1');
  fs.writeFileSync(header, headerBytes(id, pkg, Buffer.from('BF Recomp DLC licenses', 'utf16le').swap16(), 0));
  return lic;
}

// Throws unless the game can start with the packs as they are switched now.
function checkPlayable(root, id) {
  if (!TITLES[id]) return;
  const r = runs(root, id, list(root, id));
  if (!r.ok) throw new Error(`${r.pack.name} is switched on, but the game was built without its program. Use Build DLC support on the Downloadable content tab, or switch the pack off.`);
}

function enable(root, id, pkg) {
  const packs = list(root, id);
  const me = packs.find((p) => p.id === pkg);
  if (me && me.update != null && !runs(root, id, packs.map((q) => (q.id === pkg ? { ...q, enabled: true } : q))).ok) {
    throw new Error(notBuilt(me));
  }
  const D = dirs(root, id);
  const store = path.join(D.store, pkg);
  const info = readJson(path.join(D.store, `${pkg}.json`), null);
  if (!info || !fs.existsSync(store)) throw new Error('That downloadable content is not installed.');
  fs.mkdirSync(D.content, { recursive: true });
  fs.mkdirSync(D.headers, { recursive: true });
  const link = path.join(D.content, pkg);
  if (exists(link)) rmrf(link);
  fs.symlinkSync(store, link, 'junction');
  fs.writeFileSync(path.join(D.headers, `${pkg}.header`), headerBytes(id, pkg, Buffer.from(info.nameBe, 'hex'), info.licenseMask));
}

function disable(root, id, pkg) {
  // path.join(D.content, '') is the whole content folder: never remove that.
  if (!pkg) throw new Error('No downloadable content package given.');
  const D = dirs(root, id);
  const link = path.join(D.content, pkg);
  // A junction: remove the link only, never the files it points at.
  if (exists(link)) {
    if (fs.lstatSync(link).isSymbolicLink()) fs.unlinkSync(link);
    else rmrf(link);
  }
  rmrf(path.join(D.headers, `${pkg}.header`));
}

// Switching a pack off can leave an older pack the newest one on; if the build can't run
// that one's program either, it goes off too.
function disableUnrunnable(root, id) {
  for (;;) {
    const r = runs(root, id, list(root, id));
    if (r.ok) break;
    disable(root, id, r.pack.id);
  }
}

// Links a title update in (the only one: an earlier one goes off) or out.
function setUpdate(root, id, pkg, on) {
  const D = dirs(root, id);
  const unlink = (name) => {
    const link = path.join(D.updates, name);
    if (exists(link)) { if (fs.lstatSync(link).isSymbolicLink()) fs.unlinkSync(link); else rmrf(link); }
  };
  if (!on) { unlink(pkg); disableUnrunnable(root, id); return; }
  const store = path.join(D.updateStore, pkg);
  if (!fs.existsSync(store)) throw new Error('That title update is not installed.');
  for (const t of updates(root, id)) if (t.id !== pkg) unlink(t.id);
  fs.mkdirSync(D.updates, { recursive: true });
  unlink(pkg);
  fs.symlinkSync(store, path.join(D.updates, pkg), 'junction');
  // The pack it replaces the program of may need a new build now.
  disableUnrunnable(root, id);
}

function setPlugin(root, id, on) {
  const p = pluginPaths(root, id);
  if (!p) throw new Error('This game has no PS Restored plugin.');
  const [from, to] = on ? [p.off, p.on] : [p.on, p.off];
  if (fs.existsSync(from)) { rmrf(to); fs.renameSync(from, to); }
}

function setEnabled(root, id, pkg, on) {
  if (pkg === PLUGIN_ID) { setPlugin(root, id, on); return list(root, id); }
  if (pkg && pkg.startsWith(MAPS_PREFIX)) {
    const off = path.join(mapsFolder(root, id, pkg), 'off');
    if (on) rmrf(off); else fs.writeFileSync(off, '');
    return list(root, id);
  }
  if (pkg && pkg.startsWith(UPDATE_PREFIX)) { setUpdate(root, id, pkg.slice(UPDATE_PREFIX.length), on); return list(root, id); }
  if (on) { enable(root, id, pkg); return list(root, id); }
  disable(root, id, pkg);
  disableUnrunnable(root, id);
  return list(root, id);
}

// Switches on the newest pack after a build that supports it (and nothing it can't run).
function enableBuilt(root, id) {
  const n = newestXex(root, id);
  const sha = builtSha(root, id);
  if (n && sha && xexSha(n.xex) === sha) enable(root, id, n.pack.id);
  // Older launchers deleted every content link after a build but kept the headers:
  // switch those packs back on (newest first, so the build's program stays the top one).
  const D = dirs(root, id);
  for (const p of list(root, id).reverse()) {
    if (p.enabled || !exists(path.join(D.headers, `${p.id}.header`))) continue;
    try { enable(root, id, p.id); } catch { /* the build can't run it: stays off */ }
  }
  disableUnrunnable(root, id);
  syncLicenses(root, id);
}

function remove(root, id, pkg) {
  const D = dirs(root, id);
  if (pkg === PLUGIN_ID) {
    // Only the program: console.key is the plugin's identity on PS Restored and stays.
    const p = pluginPaths(root, id);
    if (p) { rmrf(p.on); rmrf(p.off); }
    return list(root, id);
  }
  if (pkg && pkg.startsWith(MAPS_PREFIX)) {
    rmrf(mapsFolder(root, id, pkg));
    return list(root, id);
  }
  if (pkg && pkg.startsWith(UPDATE_PREFIX)) {
    const name = pkg.slice(UPDATE_PREFIX.length);
    if (!name) throw new Error('No title update given.');
    setUpdate(root, id, name, false);
    rmrf(path.join(D.updateStore, name));
    rmrf(path.join(D.updateStore, `${name}.json`));
    return list(root, id);
  }
  disable(root, id, pkg);
  rmrf(path.join(D.store, pkg));
  rmrf(path.join(D.store, `${pkg}.json`));
  return list(root, id);
}

// Records an unpacked pack in the store (Games\<id>\dlc\<pkg>.json).
function register(root, id, pkg, info, on) {
  const D = dirs(root, id);
  const dest = path.join(D.store, pkg);
  // Some packs carry a re-signed game.xex (only its allowed-media flags changed) with the
  // retail one beside it as game.xex.orig. The retail one is what the port reads.
  const orig = path.join(dest, 'game.xex.orig');
  if (fs.existsSync(orig)) {
    if (fs.existsSync(path.join(dest, 'game.xex'))) fs.renameSync(path.join(dest, 'game.xex'), path.join(dest, 'game.xex.modified'));
    fs.renameSync(orig, path.join(dest, 'game.xex'));
  }
  const update = mftVersion(dest);
  const d = describe(dest);
  if (d && update != null) info = { ...info, name: d.name };
  writeJson(path.join(D.store, `${pkg}.json`), {
    ...info, update, size: dirSize(dest), installed: new Date().toISOString(), maps: d ? d.maps : [],
  });
  if (on) { try { enable(root, id, pkg); } catch { /* needs Build DLC support first */ } }
  return update;
}

// Installs everything for the game found in sources: LIVE packages, folders of them (any
// depth), already unpacked packs, and archives (.zip, .7z, .rar…) holding any of those.
async function install(job, root, id, sources, { enable: on = false, mapsOnly = false } = {}) {
  if (!TITLES[id]) throw new Error('This game has no downloadable content.');
  sources = [].concat(sources).filter(Boolean);
  const D = dirs(root, id);
  fs.mkdirSync(D.store, { recursive: true });
  const tmp = path.join(D.store, '.incoming');
  rmrf(tmp);
  const py = toolchain.paths(root).python;
  const tool = path.join(root, 'BFBC2-recomp', 'tools', 'stfs_extract.py');
  const res = { done: [], skipped: [] };
  const inTmp = (f) => path.resolve(f).toLowerCase().startsWith(path.resolve(tmp).toLowerCase() + path.sep);
  let n = 0;

  const unpackUpdate = async (file, p) => {
    const pkg = path.basename(file);
    const label = p.name || pkg;
    const u = UPDATE_PROGRAM[id];
    job.log(`Unpacking ${label} (${pkg})`);
    fs.mkdirSync(D.updateStore, { recursive: true });
    setUpdate(root, id, pkg, false);
    const dest = path.join(D.updateStore, pkg);
    rmrf(dest);
    rmrf(path.join(D.updateStore, `${pkg}.json`));
    await run(job, py, ['-I', tool, file, dest], { env: toolchain.buildEnv(root) }, (line) => job.quiet(line));
    if (xexEntry(path.join(dest, u.file)) !== u.entry) {
      rmrf(dest);
      res.skipped.push(`${pkg}: ${label} is not Title Update 6 (it has no ${u.file} with entry point ${hex8(u.entry)})`);
      return;
    }
    writeJson(path.join(D.updateStore, `${pkg}.json`), { name: 'Title Update 6', package: label, source: file,
      packageVersion: p.version, size: dirSize(dest), installed: new Date().toISOString() });
    setUpdate(root, id, pkg, true);
    job.log(`Installed Title Update 6 (${label}). Build DLC support to use its multiplayer program.`);
    res.done.push(pkg);
    if (inTmp(file)) rmrf(file);
  };

  const unpackPackage = async (file, p) => {
    if (p.contentType === UPDATE_TYPE) return unpackUpdate(file, p);
    const pkg = path.basename(file);
    const label = p.name || pkg;
    job.log(`Unpacking ${label} (${pkg})`);
    const dest = path.join(D.store, pkg);
    disable(root, id, pkg);
    rmrf(dest);
    rmrf(path.join(D.store, `${pkg}.json`));
    const free = freeSpace(D.store);
    if (free != null && p.size && free < p.size + 256 * 1024 * 1024) {
      throw new Error(`Not enough disk space for ${label}: it needs about ${fmtBytes(p.size)} and the drive has ${fmtBytes(free)}.`);
    }
    let got = 0;
    await run(job, py, ['-I', tool, file, dest], { env: toolchain.buildEnv(root) }, (line) => {
      job.quiet(line);
      const m = /^f\s+(\d+)\s+(.*)$/.exec(line.trim());
      if (m) {
        got += Number(m[1]);
        job.progress(p.size ? Math.min(1, got / p.size) : null, `${label}: ${m[2]}`);
      }
    });
    const update = register(root, id, pkg, {
      name: label, source: file, nameBe: p.nameBe.toString('hex'), licenseMask: p.licenseMask, packageVersion: p.version,
    }, on);
    job.log(`Installed ${label}${update ? ` (Update ${update})` : ''}.`);
    res.done.push(pkg);
    if (inTmp(file)) rmrf(file);
  };

  const addLoose = async (dir) => {
    const mft = fs.readFileSync(path.join(dir, 'package.mft'), 'latin1');
    const sig = (/^\s*Signature\s+([0-9a-f]{8,})/im.exec(mft) || [])[1];
    const update = mftVersion(dir);
    const base = path.basename(dir);
    const pkg = /^[0-9A-F]{16,42}$/i.test(base) ? base.toUpperCase() : (sig ? sig.toUpperCase().slice(0, 42) : `LOOSE${Date.now()}`);
    const d = describe(dir);
    const name = d && update != null ? d.name : /^[0-9A-F]{16,42}$/i.test(base) || /^\d+$/.test(base)
      ? `Battlefield Bad Company 2 Update${update > 1 ? ` #${update}` : ''}` : base;
    job.log(`Adding the unpacked pack ${name} (${base})`);
    const dest = path.join(D.store, pkg);
    disable(root, id, pkg);
    rmrf(dest);
    rmrf(path.join(D.store, `${pkg}.json`));
    if (inTmp(dir)) {
      fs.renameSync(dir, dest);
    } else {
      const total = dirSize(dir);
      const free = freeSpace(D.store);
      if (free != null && free < total + 256 * 1024 * 1024) throw new Error(`Not enough disk space for ${name}: it needs about ${fmtBytes(total)} and the drive has ${fmtBytes(free)}.`);
      const timer = setInterval(() => { const got = dirSize(dest); job.progress(total ? Math.min(0.99, got / total) : null, `${name}: copying ${fmtBytes(got)} of ${fmtBytes(total)}`); }, 700);
      try { await fs.promises.cp(dir, dest, { recursive: true }); } finally { clearInterval(timer); }
    }
    const nameBe = Buffer.from(name.slice(0, 63), 'utf16le').swap16();
    register(root, id, pkg, { name, source: dir, nameBe: nameBe.toString('hex'), licenseMask: 0, loose: true }, on);
    job.log(`Installed ${name}${update ? ` (Update ${update})` : ''}.`);
    res.done.push(pkg);
  };

  // A map is in one pack only: the newest that has it.
  const got = new Set();
  const addMaps = async (pack) => {
    const store = mapsStore(root, id);
    if (path.resolve(path.dirname(pack.dir)).toLowerCase() === path.resolve(store).toLowerCase()) {
      if (mapsOnly) throw new Error('This pack is already in the installed maps folder. Choose the original pack to update it.');
      return;
    }
    // The tool writes the same maps in more than one form: once is enough.
    if (pack.maps.every((m) => got.has(m.id))) return;
    job.log(`Adding the map pack ${pack.name} (${pack.maps.map((m) => m.name).join(', ')})`);
    const extras = [...pack.weapons, ...pack.armory, ...pack.voices.map(v => path.join(pack.base, v))];
    if (pack.sounds) extras.push(pack.sounds);
    const total = pack.maps.reduce((n, m) => n + dirSize(m.folder), 0) +
      extras.reduce((n, file) => n + fs.statSync(file).size, 0), free = freeSpace(store);
    if (free != null && free < total + 256 * 1024 * 1024) throw new Error(`Not enough disk space for ${pack.name}: it needs about ${fmtBytes(total)} and the drive has ${fmtBytes(free)}.`);
    const incoming = path.join(store, '.incoming-pack');
    rmrf(incoming);
    const timer = setInterval(() => { const n = dirSize(incoming); job.progress(total ? Math.min(0.99, n / total) : null, `${pack.name}: copying ${fmtBytes(n)} of ${fmtBytes(total)}`); }, 700);
    try {
      for (const m of pack.maps) await fs.promises.cp(m.folder, path.join(incoming, 'levels', m.id), { recursive: true });
      if (pack.sounds) await fs.promises.copyFile(pack.sounds, path.join(incoming, SOUNDS));
      for (const voice of pack.voices) {
        const dest = path.join(incoming, voice.toLowerCase());
        fs.mkdirSync(path.dirname(dest), { recursive: true });
        await fs.promises.copyFile(path.join(pack.base, voice), dest);
      }
      if (pack.weapons.length) fs.mkdirSync(path.join(incoming, 'async', 'weapon'), { recursive: true });
      for (const w of pack.weapons) await fs.promises.copyFile(w, path.join(incoming, 'async', 'weapon', path.basename(w).toLowerCase()));
      if (pack.armory && pack.armory.length) fs.mkdirSync(path.join(incoming, 'armory'), { recursive: true });
      for (const a of pack.armory || []) await fs.promises.copyFile(a, path.join(incoming, 'armory', path.basename(a).toLowerCase()));
    } catch (e) {
      rmrf(incoming);
      throw e;
    } finally {
      clearInterval(timer);
    }
    writeJson(path.join(incoming, 'pack.json'), { id: pack.id, name: pack.name,
      levels: Object.fromEntries(pack.maps.map((m) => [m.id, { display_name: m.name, game_mode: m.mode.toLowerCase(), base: m.base }])) });
    rmrf(path.join(store, pack.id));
    for (const other of mapPacks(root, id)) {
      const left = other.maps.filter((m) => !pack.maps.some((n) => n.id === m.id));
      for (const m of other.maps) if (!left.includes(m)) rmrf(m.folder);
      if (!left.length) rmrf(other.dir);
    }
    fs.renameSync(incoming, path.join(store, pack.id));
    pack.maps.forEach((m) => got.add(m.id));
    job.log(`Installed the map pack ${pack.name}. Its maps are on the game's "Host a game" page.`);
    res.done.push(pack.id);
  };

  const visit = async (src, nest, depth) => {
    job.check();
    let st;
    try { st = fs.statSync(src); } catch { res.skipped.push(`${path.basename(src)}: can't be read`); return; }
    if (st.isDirectory()) {
      if (path.resolve(src).toLowerCase() === path.resolve(D.store).toLowerCase()) return;
      if (isLooseDlc(src)) return addLoose(src);
      const maps = lookMaps(src);
      if (maps) return addMaps(maps);
      if (depth > 8) return;
      const entries = fs.readdirSync(src, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name));
      for (const e of entries) if (e.isDirectory() || e.isFile()) await visit(path.join(src, e.name), nest, depth + 1);
      return;
    }
    if (/\.xex$/i.test(src) && isPlugin(id, src)) {
      const p = pluginPaths(root, id);
      fs.mkdirSync(p.dir, { recursive: true });
      rmrf(p.off);
      fs.copyFileSync(src, p.on);
      job.log('Installed PS Restored\'s plugin. Build DLC support to add it to the game (it needs Title Update 6).');
      res.done.push('psrestored');
      return;
    }
    const p = readPackage(src);
    if (p) {
      const why = rejectReason(id, p);
      if (why) res.skipped.push(`${path.basename(src)}: ${why}`);
      else await unpackPackage(src, p);
      return;
    }
    if (isArchive(src)) {
      if (nest >= 3) { res.skipped.push(`${path.basename(src)}: archives inside archives inside archives aren't opened`); return; }
      const out = path.join(tmp, String(++n));
      await extract(job, src, out);
      try { await visit(out, nest + 1, 0); } finally { rmrf(out); }
    }
  };

  try {
    for (const s of sources) {
      if (mapsOnly) {
        job.check();
        await addMaps(mapFolder(s));
        continue;
      }
      job.log(`Looking for downloadable content in ${s}`);
      await visit(s, 0, 0);
    }
  } finally {
    rmrf(tmp);
  }
  for (const s of res.skipped) job.log(`Skipped ${s}.`);
  if (!res.done.length) {
    throw new Error(res.skipped.length ? `Nothing was installed. ${res.skipped[0]}.` : 'No Bad Company 2 downloadable content was found there.');
  }
  return res;
}
// For the screen: the packs, which can be switched on, and whether a build is needed.
function overview(root, id) {
  const s = support(root, id);
  let opener = null;
  try { opener = archiver().kind === '7z' ? '7-Zip' : 'Windows tar'; } catch { /* none */ }
  const tus = updates(root, id).map((t) => ({
    id: `${UPDATE_PREFIX}${t.id}`, name: t.name, package: t.id, update: null, size: t.size, installed: t.installed,
    enabled: t.enabled, canEnable: true, why: '', maps: [],
    about: t.program ? 'A newer game program (game_03.xex) for Update 3. Required by the PS Restored plugin.' : 'Not Title Update 6.',
  }));
  const pp = pluginPaths(root, id);
  const plugin = pp && (fs.existsSync(pp.on) || fs.existsSync(pp.off)) ? [{
    id: PLUGIN_ID, name: 'PS Restored plugin', package: PLUGIN[id].file, update: null, size: null, installed: null,
    enabled: fs.existsSync(pp.on), canEnable: true, why: '', maps: [],
    about: 'Online play on PS Restored\'s servers. Requires Update 3 and Title Update 6, then Build DLC support. '
      + 'Its console.key (in userdata\\plugins\\454108A8) is your identity there: keep it safe and never share it.',
  }] : [];
  const maps = mapPacks(root, id).map((p) => ({
    id: `${MAPS_PREFIX}${p.folder}`, name: p.name, package: p.folder, update: null, size: dirSize(p.dir), installed: null,
    enabled: p.on, canEnable: true, why: '', maps: p.maps.map((m) => m.name),
    about: 'A map pack. Its maps are on the game\'s "Host a game" page. Requires Update 3; who joins needs the same pack.',
  }));
  return { packs: [...s.packs, ...tus, ...plugin, ...maps], built: s.built, needsBuild: s.needsBuild, newest: s.newest, opener };
}

module.exports = { TITLES, list, overview, install, mapFolder, setEnabled, enableBuilt, checkPlayable, syncLicenses, remove, findPackages, readPackage, headerBytes, newestXex, xexSha, updates, pluginXex };
