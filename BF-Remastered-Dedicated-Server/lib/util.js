'use strict';
const fs = require('fs');
const path = require('path');
const os = require('os');
const { execFileSync } = require('child_process');

function killTree(pid) {
  try {
    execFileSync('taskkill.exe', ['/PID', String(pid), '/T', '/F'], { stdio: 'ignore', windowsHide: true });
    return true;
  } catch {
    return false;
  }
}

function readJson(file, fallback) {
  try { return JSON.parse(fs.readFileSync(file, 'utf8')); } catch { return fallback; }
}

function statSafe(file) {
  try { return fs.statSync(file); } catch { return null; }
}

function lstatSafe(file) {
  try { return fs.lstatSync(file); } catch { return null; }
}

function exists(file) { return !!statSafe(file); }
function isFile(file) { const s = statSafe(file); return !!s && s.isFile(); }
function isDir(file) { const s = statSafe(file); return !!s && s.isDirectory(); }

function isLink(file) {
  const s = lstatSafe(file);
  return !!s && s.isSymbolicLink();
}

// Removes a link without following it; otherwise removes the whole folder or file.
function removePath(target) {
  const s = lstatSafe(target);
  if (!s) return;
  if (s.isSymbolicLink()) {
    try { fs.unlinkSync(target); return; } catch {}
    try { fs.rmdirSync(target); return; } catch {}
    try { fs.rmSync(target); return; } catch {}
    return;
  }
  fs.rmSync(target, { recursive: true, force: true });
}

function readText(file, fallback = '') {
  try { return fs.readFileSync(file, 'utf8'); } catch { return fallback; }
}

function writeText(file, text) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, text);
}

function moveReplace(from, to) {
  try {
    fs.renameSync(from, to);
    return true;
  } catch {
    try { fs.rmSync(to, { recursive: true, force: true }); } catch {}
    try { fs.renameSync(from, to); return true; } catch { return false; }
  }
}

// C atoi: leading whitespace, optional sign, digits, stops at the first other byte.
function atoi(s) {
  if (s == null) return 0;
  const m = /^\s*([+-]?\d+)/.exec(String(s));
  if (!m) return 0;
  const n = parseInt(m[1], 10);
  return Number.isFinite(n) ? n : 0;
}

function sameText(a, b) {
  return String(a || '').toLowerCase() === String(b || '').toLowerCase();
}

function trimTrailingCtl(s) {
  let end = s.length;
  while (end > 0 && s.charCodeAt(end - 1) <= 32) end--;
  return s.slice(0, end);
}

function lines(text) {
  if (!text) return [];
  const out = text.split('\n');
  if (out.length && out[out.length - 1] === '') out.pop();
  return out.map((l) => (l.endsWith('\r') ? l.slice(0, -1) : l));
}

function lanAddresses() {
  const out = [];
  const nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    for (const ni of nets[name] || []) {
      if (ni && ni.family === 'IPv4' && !ni.internal) out.push(ni.address);
    }
  }
  return out;
}

function isGoodPort(n) {
  n = Number(n);
  return Number.isInteger(n) && n >= 1024 && n <= 65535;
}

function formatDuration(seconds) {
  seconds = Math.max(0, Math.floor(seconds || 0));
  const h = Math.floor(seconds / 3600), m = Math.floor((seconds % 3600) / 60), s = seconds % 60;
  if (h) return `${h}:${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`;
  return `${m}:${String(s).padStart(2, '0')}`;
}

module.exports = {
  killTree, readJson, statSafe, lstatSafe, exists, isFile, isDir, isLink, removePath,
  readText, writeText, moveReplace, atoi, sameText, trimTrailingCtl, lines, lanAddresses,
  isGoodPort, formatDuration,
};
