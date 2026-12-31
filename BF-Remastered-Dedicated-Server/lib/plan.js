'use strict';
// Port of BFBC2-recomp/src/bfbc2_host.cpp plan schema and normalization.
const fs = require('fs');
const path = require('path');
const { atoi, trimTrailingCtl, lines } = require('./util');

const SKIES = [
  { id: 'map', name: "The map's own" },
  { id: 'clear', name: 'Clear day' },
  { id: 'overcast', name: 'Overcast' },
  { id: 'dusk', name: 'Dusk' },
  { id: 'night', name: 'Night' },
];

const WEAPON_SETS = [
  { id: 'maps', name: "The map's own" },
  { id: 'bc2', name: 'Bad Company 2' },
  { id: 'bc1', name: 'Bad Company 1' },
  { id: 'bf1943', name: 'Battlefield 1943' },
  { id: 'vietnam', name: 'Vietnam' },
  { id: 'bf3', name: 'Battlefield 3' },
  { id: 'all', name: 'All of them' },
];

const RULES = [
  { value: 0, id: 'game', name: "Game's own" },
  { value: 1, id: 'on', name: 'On' },
  { value: 2, id: 'off', name: 'Off' },
];

const RULE_TEXT = { 0: 'game', 1: 'on', 2: 'off' };
const DEFAULT_NAME = 'BC2 Server';

const STANDARD_SLOTS = 24;
const MAX_SLOTS = 64;
const MAX_FILL = MAX_SLOTS / 2;
const SQUAD_SLOTS = 16;
const PLAYER_STEPS = [2, 4, 8, 12, 16, 20, 24, 32, 40, 48, 56, 64];
const SQUAD_PLAYER_STEPS = [2, 4, 8, 12, 16];
const ONSLAUGHT_PLAYER_STEPS = [1, 2, 3, 4];
const BOT_STEPS = [0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 28, 32];
const TICKET_STEPS = [25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000];
const RATE_STEPS = [0, 10, 15, 20, 30, 60];
const XP_STEPS = [0, 10, 25, 50, 75, 100, 125, 150, 200, 300, 500, 1000];
const KICK_STEPS = [0, 2, 3, 5, 10, 20];
const HEALTH_STEPS = [25, 50, 75, 100, 125, 150, 200, 300, 500];
const DIFFICULTIES = ['Casual', 'Normal', 'Hard', 'Hardcore'];
const SKILLS = ['Easy', 'Normal', 'Hard', 'Expert'];

function defaults() {
  return {
    name: DEFAULT_NAME,
    maps: [],
    dedicated: true,
    where: 1,
    port: 19567,
    beacon: 19432,
    players: 24,
    start: 1,
    tickets: 100,
    rate: 0,
    xp: 100,
    sky: 'map',
    weapons: 'maps',
    master: '',
    destruction: 0,
    spotting: 0,
    hardcore: false,
    friendly_fire: 0,
    unlocks: 2,
    difficulty: 1,
    enemy_health: 100,
    kicks: 0,
    bots: 8,
    bot_skill: 1,
    infantry_only: false,
    memory_mb: 0,
    cpu_cores: [],
  };
}

function cleanServerName(raw) {
  let out = '';
  for (const ch of String(raw == null ? '' : raw)) {
    const c = ch.charCodeAt(0);
    if (c < 32 || c > 126 || ch === '|' || ch === '"') continue;
    out += ch;
    if (out.length >= 40) break;
  }
  out = out.trim();
  return out || DEFAULT_NAME;
}

function goodMap(map) {
  return typeof map === 'string' && map.length > 0 && map.length <= 32 && /^[A-Z0-9_]+$/.test(map);
}

function onslaught(p) {
  return !!(p && p.maps && p.maps.length && String(p.maps[0]).startsWith('ONS_'));
}

function squadMap(map) {
  const id = String(map || '');
  return /(?:_SDM|SDM|_SQR|_SR|SQR|SR)$/.test(id);
}

function squadMatch(p) {
  return !!(p && Array.isArray(p.maps) && p.maps.some(squadMap));
}

function playersOf(p) {
  const n = Number(p && p.players) || 0;
  if (onslaught(p)) return Math.min(n, 4);
  if (squadMatch(p)) return Math.min(n, SQUAD_SLOTS);
  return n;
}

function ruleOf(s) {
  return s === 'on' ? 1 : s === 'off' ? 2 : 0;
}

function limit(p) {
  const d = defaults();
  const out = { ...d, ...p };
  out.name = cleanServerName(out.name);
  const clamp = (v, lo, hi, def) => {
    v = atoi(Number.isFinite(Number(v)) ? Math.trunc(Number(v)) : v);
    if (!Number.isFinite(v)) v = def;
    return Math.min(hi, Math.max(lo, v));
  };
  out.port = clamp(out.port, 1024, 65535, d.port);
  out.beacon = clamp(out.beacon, 1024, 65535, d.beacon);
  out.players = clamp(out.players, 2, MAX_SLOTS, d.players);
  if (squadMatch(out)) out.players = Math.min(out.players, SQUAD_SLOTS);
  out.start = clamp(out.start, 1, out.players, 1);
  out.tickets = clamp(out.tickets, 10, 1000, d.tickets);
  out.rate = Number(out.rate) > 30 ? 60 : Math.max(atoi(out.rate), 0);
  out.xp = atoi(out.xp);
  if (out.xp !== 0) out.xp = Math.min(1000, Math.max(10, out.xp));
  out.where = Math.min(2, Math.max(0, atoi(out.where)));
  out.destruction = Math.min(2, Math.max(0, atoi(out.destruction)));
  out.hardcore = !!out.hardcore;
  out.friendly_fire = Math.min(2, Math.max(0, atoi(out.friendly_fire)));
  out.spotting = Math.min(2, Math.max(0, atoi(out.spotting)));
  out.unlocks = atoi(out.unlocks) === 1 ? 1 : 2;
  out.kicks = clamp(out.kicks, 0, 50, 0);
  out.difficulty = clamp(out.difficulty, 0, 3, 1);
  out.enemy_health = clamp(out.enemy_health, 25, 500, 100);
  out.bots = clamp(out.bots, 0, MAX_FILL, 0);
  out.bot_skill = clamp(out.bot_skill, 0, 3, 1);
  out.infantry_only = !!out.infantry_only;
  if (!WEAPON_SETS.some((w) => w.id === out.weapons)) out.weapons = 'maps';
  if (!SKIES.some((s) => s.id === out.sky)) out.sky = 'map';
  out.dedicated = !!out.dedicated;
  out.master = String(out.master == null ? '' : out.master).slice(0, 120);
  out.maps = (Array.isArray(out.maps) ? out.maps : []).filter(goodMap).slice(0, 32);
  let mem = Math.trunc(Number(out.memory_mb));
  if (!Number.isFinite(mem) || mem <= 0) mem = 0;
  else mem = Math.min(1048576, Math.max(128, mem));
  out.memory_mb = mem;
  let cores = out.cpu_cores;
  if (typeof cores === 'string') cores = cores.split(/[,\s]+/);
  if (!Array.isArray(cores)) cores = [];
  out.cpu_cores = [...new Set(cores.map((c) => Number(c)).filter((c) => Number.isInteger(c) && c >= 0 && c < 64))]
    .sort((a, b) => a - b);
  return out;
}

function loadFile(file, opts = {}) {
  const p = defaults();
  p.maps = [];
  let text = '';
  try { text = fs.readFileSync(file, 'utf8'); } catch { return limit(defaults()); }
  const hostFile = !!opts.hostFile;
  for (const raw of lines(text)) {
    const line = trimTrailingCtl(raw);
    const eq = line.indexOf('=');
    if (eq < 0) continue;
    const key = line.slice(0, eq);
    const value = line.slice(eq + 1);
    switch (key) {
      case 'name': p.name = value; break;
      case 'map': p.maps.push(value); break;
      case 'dedicated': p.dedicated = atoi(value) !== 0; break;
      case 'where': p.where = Math.min(2, Math.max(0, atoi(value))); break;
      case 'port': p.port = atoi(value); break;
      case 'beacon': p.beacon = atoi(value); break;
      case 'players': p.players = atoi(value); break;
      case 'start': p.start = atoi(value); break;
      case 'tickets': p.tickets = atoi(value); break;
      case 'rate': p.rate = atoi(value); break;
      case 'xp': p.xp = atoi(value); break;
      case 'sky': p.sky = value; break;
      case 'weapons': p.weapons = value; break;
      case 'master': p.master = value.slice(0, 120); break;
      case 'destruction': p.destruction = ruleOf(value); break;
      case 'hardcore': p.hardcore = atoi(value) !== 0; break;
      case 'friendly_fire': p.friendly_fire = ruleOf(value); break;
      case 'spotting': p.spotting = ruleOf(value); break;
      case 'unlocks': if (!hostFile) p.unlocks = ruleOf(value); break;
      case 'kicks': p.kicks = atoi(value); break;
      case 'difficulty': p.difficulty = atoi(value); break;
      case 'enemy_health': p.enemy_health = atoi(value); break;
      case 'bots': p.bots = atoi(value); break;
      case 'bot_skill': p.bot_skill = atoi(value); break;
      case 'infantry_only': p.infantry_only = atoi(value) !== 0; break;
      case 'memory_mb': p.memory_mb = atoi(value); break;
      case 'cpu_cores': p.cpu_cores = value; break;
      default: break;
    }
  }
  return limit(p);
}

function saveFile(file, plan) {
  const p = limit(plan);
  const lines = [
    `master=${p.master}`,
    `name=${p.name}`,
  ];
  for (const m of p.maps) lines.push(`map=${m}`);
  lines.push(
    `dedicated=${p.dedicated ? 1 : 0}`,
    `where=${p.where}`,
    `port=${p.port}`,
    `beacon=${p.beacon}`,
    `players=${p.players}`,
    `start=${p.start}`,
    `tickets=${p.tickets}`,
    `rate=${p.rate}`,
    `xp=${p.xp}`,
    `sky=${p.sky}`,
    `weapons=${p.weapons}`,
    `destruction=${RULE_TEXT[p.destruction]}`,
    `hardcore=${p.hardcore ? 1 : 0}`,
    `friendly_fire=${RULE_TEXT[p.friendly_fire]}`,
    `spotting=${RULE_TEXT[p.spotting]}`,
    `unlocks=${RULE_TEXT[p.unlocks]}`,
    `kicks=${p.kicks}`,
    `difficulty=${p.difficulty}`,
    `enemy_health=${p.enemy_health}`,
    `bots=${p.bots}`,
    `bot_skill=${p.bot_skill}`,
    `infantry_only=${p.infantry_only ? 1 : 0}`,
    `memory_mb=${p.memory_mb}`,
    `cpu_cores=${p.cpu_cores.join(',')}`,
  );
  try {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, lines.join('\n') + '\n');
    return true;
  } catch {
    return false;
  }
}

module.exports = {
  SKIES, WEAPON_SETS, RULES, RULE_TEXT, DEFAULT_NAME,
  STANDARD_SLOTS, MAX_SLOTS, MAX_FILL, SQUAD_SLOTS,
  PLAYER_STEPS, SQUAD_PLAYER_STEPS, ONSLAUGHT_PLAYER_STEPS, BOT_STEPS, TICKET_STEPS, RATE_STEPS, XP_STEPS, KICK_STEPS,
  HEALTH_STEPS, DIFFICULTIES, SKILLS,
  defaults, cleanServerName, goodMap, onslaught, squadMatch, playersOf, limit, loadFile, saveFile,
};
