'use strict';
// A server instance's progression.txt (bfbc2_host.cpp / bfbc2_host_ranks.h).
const fs = require('fs');
const path = require('path');
const { lines } = require('./util');

const RANK_XP = [
  0, 6500, 11000, 18500, 28000, 40000, 53000, 68000, 84000, 100000, 120000,
  138000, 158000, 179000, 200000, 224000, 247000, 272000, 297000, 323000, 350000, 377000,
  405000, 437000, 472000, 537000, 620000, 720000, 832000, 956000, 1090000, 1240000, 1400000,
  1550000, 1730000, 1900000, 2100000, 2300000, 2500000, 2700000, 2900000, 3140000, 3370000, 3600000,
  3800000, 4010000, 4300000, 4600000, 4900000, 5100000, 5400000,
];
const MAX_RANK = 50;
const MAX_XP_CENTI = BigInt(RANK_XP[MAX_RANK]) * 100n;

function serverDir(folder) { return folder; }
function fileOf(root) { return path.join(serverDir(root), 'progression.txt'); }

function keyOf(name) {
  let out = '';
  for (const ch of String(name == null ? '' : name)) {
    const c = ch.charCodeAt(0);
    if (c <= 32) {
      if (out.length && !out.endsWith(' ')) out += ' ';
    } else {
      out += ch.toLowerCase();
    }
  }
  return out.replace(/ +$/, '');
}

function rankFor(xpCenti) {
  let rank = 0;
  const xp = Number(xpCenti);
  for (let i = 1; i < 51; i++) if (xp >= RANK_XP[i] * 100) rank = i;
  return rank;
}

function parseStrictXp(text) {
  if (!/^-?\d+$/.test(text)) return null;
  try {
    const v = BigInt(text);
    if (v < 0n || v > 9223372036854775807n) return null;
    return v;
  } catch { return null; }
}

function readRanks(file) {
  let exists = true;
  try { fs.accessSync(file); } catch (e) {
    if (e && e.code === 'ENOENT') exists = false;
    else return { ok: false, error: 'Cannot open progression.txt.', records: new Map() };
  }
  if (!exists) return { ok: true, error: '', records: new Map() };
  let buf;
  try { buf = fs.readFileSync(file); } catch { return { ok: false, error: 'Cannot open progression.txt.', records: new Map() }; }
  const text = buf.toString('utf8');
  const records = new Map();
  for (let line of lines(text)) {
    if (line.endsWith('\r')) line = line.slice(0, -1);
    if (!line) continue;
    const tab = line.indexOf('\t');
    const key = keyOf(tab < 0 ? line : line.slice(0, tab));
    const xp = tab < 0 ? null : parseStrictXp(line.slice(tab + 1));
    if (!key || xp === null) {
      return { ok: false, error: 'Invalid player record in progression.txt. No changes made.', records: new Map() };
    }
    const prev = records.has(key) ? records.get(key) : -1n;
    if (xp > prev) records.set(key, xp);
  }
  return { ok: true, error: '', records };
}

function history(root) {
  const r = readRanks(fileOf(root));
  if (!r.ok) return { ok: false, error: r.error, players: [] };
  const keys = [...r.records.keys()].sort();
  const rows = keys.map((key) => ({ key, name: key, xp: r.records.get(key) }));
  // Stable descending by XP; ties keep ascending key order.
  rows.sort((a, b) => (b.xp > a.xp ? 1 : b.xp < a.xp ? -1 : 0));
  const players = rows.map((row) => {
    const xp = Number(row.xp);
    const rank = rankFor(xp);
    const next = rank >= MAX_RANK ? null : RANK_XP[rank + 1];
    return {
      name: row.name,
      xp,
      xpValue: Math.floor(xp / 100),
      rank,
      nextXp: next === null ? null : next,
      toNext: next === null ? 0 : Math.max(0, next - Math.floor(xp / 100)),
      rankXp: RANK_XP[rank],
      progress: rank >= MAX_RANK ? 1 : Math.max(0, Math.min(1, (Math.floor(xp / 100) - RANK_XP[rank]) / (RANK_XP[rank + 1] - RANK_XP[rank]))),
    };
  });
  return { ok: true, error: '', players };
}

function makeStamp() {
  return (BigInt(Date.now()) * 10000n + 116444736000000000n).toString();
}

function copyFile(src, dst) {
  try { fs.copyFileSync(src, dst); return true; } catch { return false; }
}

function writeRecordsTemp(temp, records) {
  const keys = [...records.keys()].sort();
  const text = keys.map((k) => `${k}\t${records.get(k).toString()}\n`).join('');
  try {
    fs.writeFileSync(temp, text);
    return true;
  } catch { return false; }
}

// Edit one saved player record. Returns { ok, message, players }.
function editPlayer(root, player, edit, busy) {
  if (busy) return { ok: false, message: 'Stop this host before editing player records.' };
  const file = fileOf(root);
  const read = readRanks(file);
  if (!read.ok) return { ok: false, message: read.error };
  const records = read.records;
  if (!player || !records.has(player.name) || records.get(player.name).toString() !== String(player.xp)) {
    return { ok: false, message: 'This record changed. Review the refreshed list.' };
  }
  const key = player.name;
  const oldXp = records.get(key);
  if (edit === 'delete') records.delete(key);
  else if (edit === 'reset') records.set(key, 0n);
  else {
    const base = oldXp > MAX_XP_CENTI ? oldXp : MAX_XP_CENTI;
    records.set(key, base);
  }
  const dir = serverDir(root);
  const stamp = makeStamp();
  const backup = path.join(dir, `progression-${stamp}.bak`);
  const temp = path.join(dir, `progression-${stamp}.tmp`);
  if (!copyFile(file, backup)) return { ok: false, message: 'Backup failed. No changes made.' };
  const wrote = writeRecordsTemp(temp, records);
  if (!wrote) {
    try { fs.unlinkSync(temp); } catch {}
    return { ok: false, message: 'Could not save the change. Original records kept.' };
  }
  let renamed = false;
  try { fs.renameSync(temp, file); renamed = true; } catch {}
  if (!renamed) {
    try { fs.unlinkSync(temp); } catch {}
    return { ok: false, message: 'Could not save the change. Original records kept.' };
  }
  const suffix = edit === 'delete' ? ' removed.' : edit === 'reset' ? ' reset to 0 XP.' : ' promoted to rank 50.';
  return { ok: true, message: player.name + suffix, players: history(root).players };
}

function resetAll(root, busy) {
  if (busy) return { ok: false, message: 'Stop the hosted session before resetting ranks.' };
  const file = fileOf(root);
  let st = null;
  try { st = fs.statSync(file); } catch (e) {
    if (e && e.code === 'ENOENT') return { ok: true, message: 'There is no saved XP for this host.' };
    return { ok: false, message: 'Could not back up progression.txt. Ranks were left alone.' };
  }
  const dir = serverDir(root);
  const backup = path.join(dir, `progression-${makeStamp()}.bak`);
  if (!st.isFile()) return { ok: false, message: 'Could not back up progression.txt. Ranks were left alone.' };
  try {
    fs.renameSync(file, backup);
    return { ok: true, message: `Ranks reset. XP backed up in ${path.basename(backup)}` };
  } catch {
    return { ok: false, message: 'Could not back up progression.txt. Ranks were left alone.' };
  }
}

module.exports = { RANK_XP, MAX_RANK, serverDir, fileOf, keyOf, rankFor, readRanks, history, editPlayer, resetAll };
