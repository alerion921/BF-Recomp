// Telling the player's game files apart: disc images (XISO), Xbox 360
// packages (STFS) and unpacked folders with default.xex. Only headers are read.
'use strict';
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const GAMES = {
  bf1943: {
    title: 'Battlefield 1943',
    titleId: 0x5841097E,
    sha1: 'b5aaa325ff358d66a116000931b7204da3f14534',
    wrongSha1: { '1c1f22606fa1eff15bf0409214279118dc805c28':
      'This is version 1.05 of Battlefield 1943. Use the 1.06 package (the title update the console installs).' },
    expected: 'Battlefield 1943 version 1.06',
  },
  bfbc1: {
    title: 'Battlefield: Bad Company',
    titleId: 0x454107F9,
    sha1: 'c1ad8ac5c18b1b0b23a4c3476721462852af1a93',
    wrongSha1: {},
    expected: 'the Battlefield: Bad Company USA disc',
  },
  bfbc2: {
    title: 'Battlefield: Bad Company 2',
    titleId: 0x454108A8,
    sha1: null,
    // The digest of each program's sections, as the game's own Game files page compares it (bfbc2_install.cpp). The
    // hooks are for this edition's addresses.
    programs: {
      'default.xex': '5b73c7307ee8654ee74b3bba56b19fad2aa59646',
      'game.xex': '0510a44de44d267353e5e32eb28edf95986fd065',
      'splash.xex': 'f9ba10d7f5f6414d8d5339f6a49a0db489753eff',
    },
    wrongSha1: {},
    expected: 'the European Limited Edition disc',
    discSize: 7838695424,
  },
};

function readAt(fd, pos, len) {
  const b = Buffer.alloc(len);
  return b.subarray(0, fs.readSync(fd, b, 0, len, pos));
}

function sha1(buf) { return crypto.createHash('sha1').update(buf).digest('hex'); }

// XEX2 execution info: title ID, version and media ID.
function xexInfo(buf) {
  if (!buf || buf.length < 0x20 || buf.toString('latin1', 0, 4) !== 'XEX2') return null;
  const n = buf.readUInt32BE(20);
  for (let i = 0; i < Math.min(n, 64); ++i) {
    const o = 0x18 + i * 8;
    if (o + 8 > buf.length) break;
    if (buf.readUInt32BE(o) !== 0x00040006) continue;
    const e = buf.readUInt32BE(o + 4);
    if (e + 16 > buf.length) return null;
    return { mediaId: buf.readUInt32BE(e), version: buf.readUInt32BE(e + 4), titleId: buf.readUInt32BE(e + 12) };
  }
  return null;
}
const versionText = (v) => `${v >>> 28}.${(v >>> 24) & 0xF}.${(v >>> 8) & 0xFFFF}.${v & 0xFF}`;
const hex8 = (v) => v.toString(16).toUpperCase().padStart(8, '0');

// The digest of a program's sections, or null.
function sectionDigest(buf) {
  if (!buf || buf.length < 0x20 || buf.toString('latin1', 0, 4) !== 'XEX2') return null;
  const at = buf.readUInt32BE(0x10) + 0x114;
  return at + 20 <= buf.length ? buf.toString('hex', at, at + 20) : null;
}

// A program in the root of an Xbox 360 disc image (default.xex), or null.
function isoXex(file, wanted = 'default.xex') {
  const fd = fs.openSync(file, 'r');
  try {
    for (const base of [0, 0xFD90000, 0x2080000, 0x18300000]) {
      const vd = readAt(fd, base + 32 * 2048, 28);
      if (vd.length < 28 || vd.toString('latin1', 0, 20) !== 'MICROSOFT*XBOX*MEDIA') continue;
      const dir = readAt(fd, base + vd.readUInt32LE(20) * 2048, vd.readUInt32LE(24));
      const stack = [0];
      const seen = new Set();
      while (stack.length) {
        const o = stack.pop() * 4;
        if (seen.has(o) || o + 14 > dir.length || dir.readUInt16LE(o) === 0xFFFF) continue;
        seen.add(o);
        const name = dir.toString('latin1', o + 14, o + 14 + dir[o + 13]);
        if (name.toLowerCase() === wanted && !(dir[o + 12] & 0x10)) {
          return readAt(fd, base + dir.readUInt32LE(o + 4) * 2048, dir.readUInt32LE(o + 8));
        }
        if (dir.readUInt16LE(o)) stack.push(dir.readUInt16LE(o));
        if (dir.readUInt16LE(o + 2)) stack.push(dir.readUInt16LE(o + 2));
      }
      return null;
    }
    return null;
  } finally {
    fs.closeSync(fd);
  }
}

function stfsInfo(file) {
  const fd = fs.openSync(file, 'r');
  try {
    const h = readAt(fd, 0, 0x364);
    if (h.length < 0x364 || !['CON ', 'LIVE', 'PIRS'].includes(h.toString('latin1', 0, 4))) return null;
    return { title: h.readUInt32BE(0x360), version: h.readUInt32BE(0x358) };
  } finally {
    fs.closeSync(fd);
  }
}

const wrongEdition = (g) => `This is ${g.title}, but another edition of it. It has to be ${g.expected}. The USA and Korea discs do not work.`;

// Checks one default.xex's bytes against a game: null when right, or why not.
function checkXex(gameId, buf) {
  const g = GAMES[gameId];
  const h = sha1(buf);
  if (g.wrongSha1[h]) return g.wrongSha1[h];
  if (g.sha1 && h === g.sha1) return null;
  const info = xexInfo(buf);
  if (!info) return 'This is not an Xbox 360 game program (default.xex).';
  if (info.titleId !== g.titleId) return `This is a different game (title ID ${hex8(info.titleId)}), not ${g.title}.`;
  if (g.programs && sectionDigest(buf) !== g.programs['default.xex']) return wrongEdition(g);
  if (!g.sha1) return null;
  return `This is ${g.title} (version ${versionText(info.version)}, media ID ${hex8(info.mediaId)}), but not `
    + `${g.expected}. Other editions and regions contain different code and cannot be used.`;
}

// The game's other programs beside its default.xex: null when they are this edition's too.
function checkPrograms(gameId, read) {
  const g = GAMES[gameId];
  for (const [name, digest] of Object.entries(g.programs || {})) {
    if (name === 'default.xex') continue;
    const buf = read(name);
    if (!buf) return `${name} is missing. This copy of the game is not complete.`;
    if (sectionDigest(buf) !== digest) return wrongEdition(g);
  }
  return null;
}
const readFolder = (dir) => (name) => {
  const found = fs.readdirSync(dir).find((n) => n.toLowerCase() === name);
  return found ? fs.readFileSync(path.join(dir, found)) : null;
};

// What a file the player picked is: { kind: 'iso'|'stfs'|'xex'|'folder', game, error? }.
function identify(file) {
  let st;
  try { st = fs.statSync(file); } catch { return { error: 'The file could not be read.' }; }
  if (st.isDirectory()) {
    const xex = ['default.xex', 'Default.xex'].map((n) => path.join(file, n)).find((f) => fs.existsSync(f));
    if (!xex) return { error: 'There is no default.xex in that folder.' };
    return { ...identifyXex(fs.readFileSync(xex)), kind: 'folder' };
  }
  try {
    if (path.basename(file).toLowerCase() === 'default.xex') return { ...identifyXex(fs.readFileSync(file)), kind: 'xex' };
    if (/\.iso$/i.test(file) || st.size > 100 * 1024 * 1024) {
      const xex = isoXex(file);
      if (xex) return { ...identifyXex(xex), kind: 'iso', size: st.size };
    }
    const info = stfsInfo(file);
    if (info) {
      const game = Object.keys(GAMES).find((k) => GAMES[k].titleId === info.title);
      if (!game) return { kind: 'stfs', error: `This package is for another game (title ID ${hex8(info.title)}).` };
      if (game === 'bf1943' && info.version !== 0x106) return { kind: 'stfs', game, error: GAMES.bf1943.wrongSha1['1c1f22606fa1eff15bf0409214279118dc805c28'] };
      return { kind: 'stfs', game };
    }
  } catch (e) {
    return { error: `The file could not be read: ${e.message}` };
  }
  return { error: 'This is not a disc image, Xbox 360 package or default.xex the launcher knows.' };
}

function identifyXex(buf) {
  const info = xexInfo(buf);
  if (!info) return { error: 'This is not an Xbox 360 game program.' };
  const game = Object.keys(GAMES).find((k) => GAMES[k].titleId === info.titleId);
  if (!game) return { error: `This is a different game (title ID ${hex8(info.titleId)}).` };
  const why = checkXex(game, buf);
  return why ? { game, error: why } : { game };
}

// The game's files the player picked, checked for this game.
function checkSource(gameId, file) {
  const r = identify(file);
  if (r.game && r.game !== gameId) return { ...r, error: `That is ${GAMES[r.game].title}, not ${GAMES[gameId].title}.` };
  if (!r.error && GAMES[gameId].programs && r.kind !== 'stfs') {
    try {
      const why = checkPrograms(gameId, r.kind === 'iso' ? (name) => isoXex(file, name) : readFolder(r.kind === 'folder' ? file : path.dirname(file)));
      if (why) return { ...r, error: why };
    } catch (e) {
      return { ...r, error: `The file could not be read: ${e.message}` };
    }
  }
  if (!r.error && gameId === 'bfbc2' && r.kind === 'iso' && GAMES.bfbc2.discSize && r.size !== GAMES.bfbc2.discSize) {
    r.warning = 'This disc image has another size than usual, but its programs are right.';
  }
  return r;
}

module.exports = { GAMES, identify, checkSource, checkXex, checkPrograms, readFolder, xexInfo };
