'use strict';
// A server instance's admins.txt and admin-requests.txt (bfbc2_admin.cpp).
const fs = require('fs');
const path = require('path');
const { atoi, isDir, lines, moveReplace, statSafe } = require('./util');
const { MAX_FILL } = require('./plan');

const REQUEST_TTL = 12000;

function serverDir(folder) { return folder; }
function fileOf(root, saved) {
  return path.join(serverDir(root), saved ? 'admins.txt' : 'admin-requests.txt');
}

function validName(name) {
  if (typeof name !== 'string' || !name.length || name.length > 15) return false;
  if (name.trim() === '') return false;
  for (let i = 0; i < name.length; i++) {
    const c = name.charCodeAt(i);
    if (c < 32 || c === 127 || name[i] === '|') return false;
  }
  return true;
}

function validHex(s) {
  return typeof s === 'string' && /^[0-9a-f]{64}$/.test(s);
}

function read(root, saved) {
  const file = fileOf(root, saved);
  if (!saved) {
    const st = statSafe(file);
    if (!st || !st.isFile() || st.mtimeMs < Date.now() - REQUEST_TTL) return {};
  }
  let text;
  try { text = fs.readFileSync(file, 'utf8'); } catch { return {}; }
  const records = Object.create(null);
  for (const line of lines(text)) {
    const tab = line.indexOf('\t');
    if (tab < 0) continue;
    const name = line.slice(0, tab), id = line.slice(tab + 1);
    if (!validName(name) || !validHex(id)) continue;
    records[name] = id;
  }
  return records;
}

function save(root, saved, records) {
  const dir = serverDir(root);
  try { fs.mkdirSync(dir, { recursive: true }); } catch { return false; }
  const file = fileOf(root, saved);
  const tmp = file + '.tmp';
  const names = Object.keys(records).sort();
  const text = names.map((n) => `${n}\t${records[n]}\n`).join('');
  try {
    fs.writeFileSync(tmp, text);
    if (moveReplace(tmp, file)) return true;
    try { fs.unlinkSync(tmp); } catch {}
    return false;
  } catch {
    try { fs.unlinkSync(tmp); } catch {}
    return false;
  }
}

function lookup(root, name) {
  if (!validName(name)) return { name: '', id: '', approved: false };
  for (const saved of [true, false]) {
    const records = read(root, saved);
    if (Object.prototype.hasOwnProperty.call(records, name)) {
      return { name, id: records[name], approved: saved };
    }
  }
  return { name: '', id: '', approved: false };
}

// Grant/revoke exactly like admin::Change. g.approved === true means revoke a saved grant.
function change(root, g) {
  if (!g || !validName(g.name) || !validHex(g.id)) return false;
  const saved = read(root, true);
  if (g.approved) {
    if (saved[g.name] !== g.id) return false;
    delete saved[g.name];
  } else {
    if (Object.prototype.hasOwnProperty.call(saved, g.name)) return false;
    if (read(root, false)[g.name] !== g.id) return false;
    saved[g.name] = g.id;
  }
  return save(root, true, saved);
}

function list(root) {
  const savedMap = read(root, true);
  const reqMap = read(root, false);
  const saved = Object.keys(savedMap).sort().map((name) => ({ name, id: savedMap[name] }));
  const st = statSafe(fileOf(root, false));
  const remainingMs = st && st.isFile() ? Math.max(0, REQUEST_TTL - (Date.now() - st.mtimeMs)) : 0;
  const pending = Object.keys(reqMap).sort()
    .filter((name) => !Object.prototype.hasOwnProperty.call(savedMap, name))
    .map((name) => ({ name, id: reqMap[name], remainingMs: Math.round(remainingMs) }));
  return { saved, pending, requestsFresh: pending.length > 0 && remainingMs > 0 };
}

function permitted(action) {
  if (typeof action !== 'string') return false;
  if (action === 'next' || action === 'restart') return true;
  const split = action.indexOf(' ');
  if (split < 0 || split + 1 === action.length) return false;
  const op = action.slice(0, split), arg = action.slice(split + 1);
  if (op === 'kick' || op === 'keepout' || op === 'team' || op === 'respawn') return validName(arg);
  if (!/^\d+$/.test(arg)) return false;
  const i = parseInt(arg, 10);
  if (!Number.isFinite(i) || i < 0) return false;
  if (op === 'map') return i < 32;
  if (op === 'bots') return i <= MAX_FILL;
  if (op === 'skill') return i <= 3;
  if (op === 'tickets') return i >= 10 && i <= 1000;
  if (op === 'lock') return i <= 1;
  return false;
}

module.exports = { REQUEST_TTL, serverDir, fileOf, validName, validHex, read, save, lookup, change, list, permitted };
