'use strict';
// Renderer for BF Remastered Dedicated Server.
const $ = (id) => document.getElementById(id);
const $$ = (sel, root = document) => Array.from(root.querySelectorAll(sel));

const esc = (s) => String(s == null ? '' : s).replace(/[&<>"']/g, (c) => (
  { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]
));
const upper = (s) => String(s == null ? '' : s).toUpperCase();
const sameMaster = (a, b) => String(a == null ? '' : a).toLowerCase() === String(b == null ? '' : b).toLowerCase();
const LOG_CAP = 2000;

const NUM_FIELDS = new Set([
  'where', 'players', 'start', 'tickets', 'rate', 'xp', 'destruction', 'spotting', 'hardcore', 'friendly_fire',
  'unlocks', 'kicks', 'difficulty', 'enemy_health', 'bots', 'bot_skill', 'infantry_only', 'port', 'beacon',
]);

const S = {
  loaded: false,
  info: null,
  id: '',
  label: '',
  servers: [],
  serversSig: '',
  system: { cores: 1, totalMemMb: 0, hostname: '' },
  gameFolder: '',
  defaultGameFolder: '',
  gameFolderCustom: false,
  dataFolder: '',
  install: { running: false, kind: '', progress: null, text: '', error: '', done: false, result: null, startedAt: 0 },
  installPolling: false,
  setup: { isoSource: '', isoInfo: null, packSource: '', contentSource: '', packBusy: '' },
  constants: null,
  plan: null,
  levels: [],
  weaponSets: [],
  diagnostics: null,
  masters: [],
  usualMaster: '127.0.0.1:27787',
  noMaster: 'none',
  mastersUi: { selected: '', editingOld: null, text: '', tests: {}, testing: {}, note: null, busy: false, lastAuto: 0 },
  server: {
    running: false, own: false, external: false, state: '', map: '', round: 0, players: 0,
    bots: -1, bot_skill: 1, tickets: 100, locked: false,
    roster_people: 0, roster_bots: 0, engine_slots: 0,
    listing: '', seconds: 0, plan: null, names: [], lastError: '',
  },
  admin: { saved: [], pending: [], requestsFresh: false },
  addresses: [],
  logs: [],
  running: false,
  wasRunning: false,
  page: 'host',
  hostTab: 'quick',
  mapFilters: { mode: '', game: '', layout: '' },
  portText: '19567',
  beaconText: '19432',
  startError: '',
  saveTimer: null,
  polling: false,
  progression: { loaded: false, loading: false, players: [], error: '', selected: '', search: '', note: null, busy: false },
  adminUi: {
    player: '', lookup: null, lookupFor: '', lookupLoading: false, note: null, rawOrder: '',
    optimistic: {}, mapSel: 0, lookupSeq: 0,
  },
};

let sidebarListHtml = '';

// ---- Small helpers ----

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

function validAdminName(name) {
  if (typeof name !== 'string' || !name.length || name.length > 15) return false;
  if (name.trim() === '') return false;
  for (let i = 0; i < name.length; i++) {
    const c = name.charCodeAt(i);
    if (c < 32 || c === 127 || name[i] === '|') return false;
  }
  return true;
}

function portTextGood(text) {
  const t = String(text == null ? '' : text).trim();
  if (!/^\d{1,5}$/.test(t)) return false;
  const n = Number(t);
  return n >= 1024 && n <= 65535;
}

function isOnslaught(plan) {
  return !!(plan && Array.isArray(plan.maps) && plan.maps.length && String(plan.maps[0]).startsWith('ONS_'));
}

function isSquadMatch(plan) {
  return !!(plan && Array.isArray(plan.maps) && plan.maps.some((map) => /(?:_SDM|SDM|_SQR|_SR|SQR|SR)$/.test(String(map || ''))));
}

function playersOf(plan) {
  const n = Number(plan && plan.players) || 0;
  if (isOnslaught(plan)) return Math.min(n, 4);
  if (isSquadMatch(plan)) return Math.min(n, 16);
  return n;
}

function rosterInfo(s, maxPlayers) {
  const st = s || {};
  const pick = (a, b) => (a != null ? a : b);
  const planMax = Number(maxPlayers) || 0;
  const engine = Number(pick(st.engine_slots, st.engineSlots)) || 0;
  const botsSetting = Number(st.bots) || 0;
  const activeBots = engine > 0 && botsSetting > 0;
  const people = Number(pick(st.roster_people, st.rosterPeople)) || 0;
  const bots = Number(pick(st.roster_bots, st.rosterBots)) || 0;
  const players = Number(st.players) || 0;
  const limited = engine > 0 && planMax > 0 && engine < planMax;
  return {
    activeBots, people, bots, players, planMax, engine, limited,
    shortText: activeBots ? `${people}+${bots} bots / ${planMax}` : `${players}/${planMax}`,
    sideText: activeBots ? `${people} human + ${bots} bots / ${planMax}` : `${players}/${planMax} players`,
    lineup: activeBots ? `${people} human + ${bots} bots / ${planMax}` : `${players} of ${planMax}`,
  };
}

function levelById(id) {
  return S.levels.find((l) => l.id === id);
}

function rotationName(id) {
  if (!id) return '-';
  const level = levelById(id);
  if (!level) return String(id);
  let short = level.mode || '';
  if (short === 'Conquest') short = 'CQ';
  else if (short === 'Squad Rush') short = 'SQR';
  else if (short === 'Squad Deathmatch') short = 'SQDM';
  if (layoutOf(level)) short += ' / ' + layoutOf(level);
  return `${level.game || ''} / ${level.name || ''}${short ? ` (${short})` : ''}`;
}

function toast(msg, kind) {
  const root = $('toasts');
  if (!root) return;
  const el = document.createElement('div');
  el.className = `toast${kind ? ` ${kind}` : ''}`;
  el.textContent = String(msg == null ? '' : msg);
  el.addEventListener('click', () => el.remove());
  root.appendChild(el);
  setTimeout(() => el.remove(), 4600);
}

function confirmDialog({ title, body, confirmLabel, cancelLabel = 'Cancel', danger = false }) {
  return new Promise((resolve) => {
    const root = $('modal-root');
    root.innerHTML = `<div class="modal-back"><div class="modal-box" role="dialog" aria-modal="true">
      <h3>${esc(title)}</h3>
      <p>${esc(body)}</p>
      <div class="modal-actions">
        <button class="btn ${danger ? 'danger' : 'primary'}" data-modal-ok>${esc(confirmLabel)}</button>
        <button class="btn" data-modal-cancel>${esc(cancelLabel)}</button>
      </div>
    </div></div>`;
    const onKey = (e) => {
      if (e.key === 'Escape') { e.preventDefault(); done(false); }
    };
    const done = (v) => {
      document.removeEventListener('keydown', onKey);
      root.innerHTML = '';
      resolve(v);
    };
    document.addEventListener('keydown', onKey);
    root.querySelector('[data-modal-ok]').addEventListener('click', () => done(true));
    root.querySelector('[data-modal-cancel]').addEventListener('click', () => done(false));
    root.querySelector('.modal-back').addEventListener('click', (e) => {
      if (e.target === e.currentTarget) done(false);
    });
    const focusEl = danger ? root.querySelector('[data-modal-cancel]') : root.querySelector('[data-modal-ok]');
    if (focusEl) focusEl.focus();
  });
}

function promptDialog({ title, body = '', label, value = '', placeholder = '', maxlength = 40, confirmLabel = 'Save', cancelLabel = 'Cancel' }) {
  return new Promise((resolve) => {
    const root = $('modal-root');
    root.innerHTML = `<div class="modal-back"><div class="modal-box" role="dialog" aria-modal="true">
      <h3>${esc(title)}</h3>
      ${body ? `<p>${esc(body)}</p>` : ''}
      <label class="s-label modal-label" for="modal-input">${esc(label)}</label>
      <input class="ds-input modal-input" id="modal-input" type="text" maxlength="${Number(maxlength) || 40}" placeholder="${esc(placeholder)}" value="${esc(value)}">
      <div class="modal-actions">
        <button class="btn primary" data-modal-ok>${esc(confirmLabel)}</button>
        <button class="btn" data-modal-cancel>${esc(cancelLabel)}</button>
      </div>
    </div></div>`;
    const input = root.querySelector('#modal-input');
    const onKey = (e) => {
      if (e.key === 'Escape') { e.preventDefault(); done(null); }
      else if (e.key === 'Enter' && e.target === input) { e.preventDefault(); done(input.value); }
    };
    const done = (v) => {
      document.removeEventListener('keydown', onKey);
      root.innerHTML = '';
      resolve(v);
    };
    document.addEventListener('keydown', onKey);
    root.querySelector('[data-modal-ok]').addEventListener('click', () => done(input.value));
    root.querySelector('[data-modal-cancel]').addEventListener('click', () => done(null));
    root.querySelector('.modal-back').addEventListener('click', (e) => {
      if (e.target === e.currentTarget) done(null);
    });
    input.focus();
    input.select();
  });
}

function formatMem(mb) {
  const n = Number(mb) || 0;
  if (n >= 1024) {
    const gb = n / 1024;
    return `${Number.isInteger(gb) ? gb : gb.toFixed(1)} GB`;
  }
  return `${n} MB`;
}

function withFocus(fn) {
  const ae = document.activeElement;
  const id = ae && ae.id ? ae.id : '';
  const st = ae && typeof ae.selectionStart === 'number' ? ae.selectionStart : null;
  const en = ae && typeof ae.selectionEnd === 'number' ? ae.selectionEnd : null;
  fn();
  if (!id) return;
  const el = $(id);
  if (!el) return;
  try { el.focus({ preventScroll: true }); } catch {}
  if (st != null && en != null && typeof el.setSelectionRange === 'function') {
    try { el.setSelectionRange(st, en); } catch {}
  }
}

// ---- Saving the plan ----

function cancelPendingSave() {
  if (S.saveTimer) {
    clearTimeout(S.saveTimer);
    S.saveTimer = null;
  }
}

function clampStart() {
  if (!S.plan) return;
  const max = Math.max(1, playersOf(S.plan));
  if (!Number.isFinite(Number(S.plan.start))) S.plan.start = 1;
  S.plan.start = Math.max(1, Math.min(Number(S.plan.start), max));
}

function applyBackendPlan(p) {
  cancelPendingSave();
  S.plan = { ...p };
  S.portText = String(p.port);
  S.beaconText = String(p.beacon);
  clampStart();
}

function scheduleSave() {
  if (S.running || !S.loaded) return;
  cancelPendingSave();
  S.saveTimer = setTimeout(async () => {
    S.saveTimer = null;
    if (S.running || !S.loaded) return;
    try {
      await window.ds.savePlan(S.plan);
    } catch (e) {
      toast(e.message, 'error');
    }
  }, 300);
}

async function flushSave() {
  cancelPendingSave();
  if (S.running || !S.loaded) return S.plan;
  try {
    const saved = await window.ds.savePlan(S.plan);
    S.plan = { ...saved };
    S.portText = String(saved.port);
    S.beaconText = String(saved.beacon);
    clampStart();
  } catch (e) {
    toast(e.message, 'error');
  }
  return S.plan;
}

async function flushSaveAndRender() {
  await flushSave();
  if (S.page === 'host') {
    renderHostTab();
    renderHostLive();
    renderSidebar();
  }
}

function serversSignature(list) {
  return (Array.isArray(list) ? list : []).map((s) => `${s.id}:${s.running ? 1 : 0}:${s.state || ''}`).join('|');
}

function resetServerUi() {
  S.mapFilters = { mode: '', game: '', layout: '' };
  S.startError = '';
  S.wasRunning = false;
  S.progression = { loaded: false, loading: false, players: [], error: '', selected: '', search: '', note: null, busy: false };
  S.adminUi = {
    player: '', lookup: null, lookupFor: '', lookupLoading: false, note: null, rawOrder: '',
    optimistic: {}, mapSel: 0, lookupSeq: 0,
  };
  S.setup.isoSource = '';
  S.setup.isoInfo = null;
  S.setup.packSource = '';
  S.setup.contentSource = '';
  S.setup.packBusy = '';
}

function applyInfo(info, opts = {}) {
  if (!info) return;
  S.info = info;
  S.id = info.id || S.id;
  S.label = info.label || S.label || '';
  S.gameFolder = info.gameFolder || '';
  S.defaultGameFolder = info.defaultGameFolder || '';
  S.gameFolderCustom = !!info.gameFolderCustom;
  S.dataFolder = info.dataFolder || '';
  S.constants = info.constants || {};
  S.levels = Array.isArray(info.levels) ? info.levels : [];
  S.weaponSets = Array.isArray(info.weaponSets) ? info.weaponSets : [];
  S.diagnostics = info.diagnostics || {};
  S.masters = Array.isArray(info.masters) ? info.masters : [];
  S.usualMaster = info.usualMaster || S.usualMaster;
  S.noMaster = info.noMaster || S.noMaster;
  S.server = info.server || S.server;
  S.admin = info.admin || { saved: [], pending: [], requestsFresh: false };
  S.addresses = Array.isArray(info.addresses) ? info.addresses : [];
  S.servers = Array.isArray(info.servers) ? info.servers : S.servers;
  S.serversSig = serversSignature(S.servers);
  S.system = info.system || S.system;
  S.install = info.install || S.install;
  if (!opts.keepLogs) S.logs = Array.isArray(info.logs) ? info.logs.slice(-LOG_CAP) : [];
  S.running = !!S.server.running;
  S.wasRunning = S.running;
  S.loaded = true;
  applyBackendPlan(info.plan);
}

async function loadServer(id) {
  cancelPendingSave();
  try {
    const info = await window.ds.info(id);
    resetServerUi();
    applyInfo(info);
    renderPage();
    if (S.page === 'host' && S.hostTab === 'history') loadProgression(true);
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function refreshInfo({ keepLogs = true, render = true } = {}) {
  if (!S.id) return;
  try {
    const info = await window.ds.info(S.id);
    applyInfo(info, { keepLogs });
    if (render) {
      renderPage();
      if (S.page === 'host' && S.hostTab === 'history') loadProgression(true);
    }
  } catch (e) {
    toast(e.message, 'error');
  }
}

// ---- Alerts and sidebar ----

function renderAlerts() {
  const d = S.diagnostics || {};
  let out = '';
  const gameDir = S.gameFolder || 'the game folder';
  if (S.loaded && d.exeExists === false) {
    out += `<div class="alert bad">The game program was not found: ${esc(d.exe || '')}\nSet the game folder on the Game &amp; files page (currently ${esc(gameDir)}).</div>`;
  }
  if (S.loaded && d.gameFilesExists === false) {
    out += `<div class="alert bad">The game files folder was not found: ${esc((S.info && S.info.paths && S.info.paths.files) || '')}\nUnpack the game disc on the Game &amp; files page into ${esc(gameDir)}.</div>`;
  }
  if (S.loaded && d.complete === false) {
    const missing = [];
    if (!d.update3) missing.push('Multiplayer Update 3');
    if (!d.titleUpdate) missing.push('Title Update 6 (game_03.xex with entry 83201AC8)');
    out += `<div class="alert warn">${missing.length ? `Not found: ${esc(missing.join(' and '))}. ` : ''}DLC maps and custom map packs need both Multiplayer Update 3 and Title Update 6. Disc maps can still be hosted; add the missing parts on the Game &amp; files page to host the rest.</div>`;
  }
  if (S.loaded && S.levels.length === 0) {
    out += `<div class="alert bad">No maps can be hosted yet. Unpack the game disc on the Game &amp; files page (or install Multiplayer Update 3 and Title Update 6 for DLC and map-pack maps), then press Refresh maps.</div>`;
  }
  return out ? `<div class="ds-alerts">${out}</div>` : '';
}

function renderSidebar() {
  const hostDot = $('nav-host-dot');
  if (hostDot) {
    const d = S.diagnostics || {};
    hostDot.className = 'dot' + (S.running ? ' run' : (S.loaded && d.exeExists === false ? ' bad' : ''));
  }
  const adminDot = $('nav-admin-dot');
  if (adminDot) {
    const pending = (S.admin && S.admin.pending) ? S.admin.pending.length : 0;
    adminDot.className = 'dot warn' + (pending ? '' : ' hidden');
    adminDot.title = pending ? `${pending} admin request${pending === 1 ? '' : 's'} waiting` : '';
  }
  const gameDot = $('nav-game-dot');
  if (gameDot) {
    const d = S.diagnostics || {};
    const bad = S.loaded && (d.exeExists === false || d.gameFilesExists === false || S.levels.length === 0);
    const warn = S.loaded && !bad && (d.complete === false || S.gameFolderCustom);
    gameDot.className = `dot ${bad ? 'bad' : 'warn'}${bad || warn ? '' : ' hidden'}`;
    gameDot.title = bad ? 'Game files are incomplete' : (warn ? 'Game folder is custom or DLC/TU is incomplete' : '');
  }
  const list = $('server-list');
  if (list) {
    const servers = Array.isArray(S.servers) ? S.servers : [];
    let html;
    if (!servers.length) {
      html = '<div class="srv-empty">No servers yet.</div>';
    } else {
      html = servers.map((s) => {
        const running = !!s.running;
        const state = s.state || '';
        const bad = running && state !== 'playing' && Number(s.seconds) > 90;
        const dotCls = running ? (state === 'playing' ? 'run' : bad ? 'bad' : 'warn') : '';
        const ri = rosterInfo(s, Number(s.maxPlayers) || 0);
        const playingText = `${ri.activeBots ? ri.shortText : `${ri.shortText} playing`}${ri.limited ? ` (engine ${ri.engine})` : ''}`;
        const sub = running
          ? (state === 'playing' ? playingText : bad ? 'Not ready' : 'Starting...')
          : 'Stopped';
        const res = [];
        if (s.memoryMb) res.push(formatMem(s.memoryMb));
        if (Array.isArray(s.cores) && s.cores.length) res.push(`${s.cores.length} core${s.cores.length === 1 ? '' : 's'}`);
        return `<button class="srv-item${s.id === S.id ? ' on' : ''}" data-server-id="${esc(s.id)}" title="${esc(s.label || s.name || s.id)}">
          <i class="dot ${dotCls}"></i>
          <span class="srv-text">
            <span class="srv-name">${esc(s.label || s.name || s.id)}</span>
            <span class="srv-sub">UDP ${Number(s.port) || 0} · ${esc(sub)}${res.length ? ` · ${esc(res.join(' / '))}` : ''}</span>
          </span>
        </button>`;
      }).join('');
    }
    if (html !== sidebarListHtml) {
      sidebarListHtml = html;
      list.innerHTML = html;
    }
    const startAll = document.querySelector('[data-start-all]');
    if (startAll) startAll.disabled = !servers.some((s) => !s.running);
    const stopAll = document.querySelector('[data-stop-all]');
    if (stopAll) stopAll.disabled = !servers.some((s) => s.running);
  }
  const dataPath = $('side-data-path');
  if (dataPath) {
    dataPath.textContent = S.dataFolder ? `Data: ${S.dataFolder}` : '';
    dataPath.title = S.dataFolder || 'Portable data folder';
  }
  const side = $('side-status');
  if (!side || !S.plan) return;
  const s = S.server || {};
  const running = !!S.running;
  if (running) {
    const p = s.plan || S.plan;
    const state = s.state || 'starting';
    const isBad = state !== 'playing' && s.seconds > 90;
    const dotCls = state === 'playing' ? 'run' : isBad ? 'bad' : 'warn';
    const stateText = state === 'playing' ? 'Server running' : isBad ? 'Server not ready' : 'Server starting';
    const addr = (S.addresses && S.addresses[0]) || '127.0.0.1';
    const ri = rosterInfo(s, Number(p.players) || 0);
    side.innerHTML = `<div class="ss-top"><i class="dot ${dotCls}"></i><span>${stateText}</span></div>
      <div class="ss-sub">${esc(upper(p.name))}</div>
      <div class="ss-sub">${esc(s.map ? rotationName(s.map) : 'No map yet')} · ${esc(ri.sideText)}${ri.limited ? ` · engine limit ${ri.engine}` : ''}</div>
      <div class="ss-addr">${esc(addr)}:${Number(p.port) || 0}</div>
      ${s.limits ? `<div class="ss-sub ss-limits">${esc(s.limits)}</div>` : ''}`;
  } else {
    const n = S.plan.maps.length;
    side.innerHTML = `<div class="ss-top"><i class="dot"></i><span>Server stopped</span></div>
      <div class="ss-sub">${esc(S.plan.name || 'BC2 Server')}</div>
      <div class="ss-sub">${n} map${n === 1 ? '' : 's'} chosen · Port ${Number(S.plan.port) || 0}</div>`;
  }
}

// ---- Host page ----

function startProblems() {
  const out = [];
  const p = S.plan;
  const d = S.diagnostics || {};
  if (!p.maps.length) out.push('Choose at least one map in the rotation.');
  if (!S.levels.length) {
    out.push('No maps are installed for hosting.');
  } else {
    const installed = new Set(S.levels.map((l) => l.id));
    const missing = p.maps.filter((id) => !installed.has(id));
    if (missing.length) out.push(`Some chosen maps are not installed: ${missing.join(', ')}. Pick them again or refresh maps.`);
  }
  if (!portTextGood(S.portText)) out.push('Set a UDP port from 1024 to 65535 in Rules & server.');
  if (!portTextGood(S.beaconText)) out.push('Set a beacon port from 1024 to 65535 in Rules & server.');
  if (S.loaded && d.exeExists === false) out.push(`The game program was not found: ${d.exe || ''}`);
  if (p.where === 2 && sameMaster(p.master, S.noMaster)) {
    out.push('Choose a master server in Rules & server before listing, or use This network.');
  }
  const ws = (S.weaponSets || []).find((w) => w.id === p.weapons);
  if (ws && !ws.available) {
    out.push(`${ws.why ? `${ws.why} ` : ''}Choose other weapons in Quick setup.`);
  }
  return out;
}

function canStart() {
  return !S.running && startProblems().length === 0;
}

function renderHost() {
  const host = $('page-host');
  if (!host || !S.plan) return;
  const main = $('main');
  const top = main ? main.scrollTop : 0;
  const p = S.plan;
  const tabs = [
    ['quick', 'Quick setup'],
    ['rules', 'Rules & server'],
    ['resources', 'Resources'],
    ['progression', 'Progression'],
    ['history', 'Player history'],
  ];
  const runningNote = S.running
    ? `<div class="alert warn" style="margin:0 0 14px">This server is running. Hosting settings are locked until you stop it; use the Admin page for live changes.</div>`
    : '';
  const lockSettings = S.running && S.hostTab !== 'history';
  host.innerHTML = `
    <div class="ds-page-head">
      <div>
        <h1>${esc(S.label || 'Dedicated server')}</h1>
        <p>Dedicated server instance on UDP port ${Number(p.port) || 0}. Pick its rotation, rules, CPU cores and RAM limit, then start it; the game runs without a window.</p>
      </div>
      <div class="ds-head-actions">
        <button class="btn" data-server-duplicate ${S.running ? 'disabled title="Stop this server before duplicating it"' : ''}>Duplicate</button>
        <button class="btn" data-server-rename>Rename</button>
        <button class="btn danger" data-server-delete ${(S.running || (S.servers || []).length <= 1) ? `disabled title="${S.running ? 'Stop this server before deleting it' : 'Keep at least one server'}"` : ''}>Delete</button>
        <button class="btn" data-open="server">Server folder</button>
        <button class="btn" data-refresh-maps ${S.running ? 'disabled title="Stop the server before refreshing maps"' : ''}>Refresh maps</button>
      </div>
    </div>
    <div class="ds-body">
      ${renderAlerts()}
      <div class="ds-layout">
        <div class="ds-col">
          <div class="card host-card">
            <div class="tabs">${tabs.map(([key, label]) => `<button data-htab="${key}" class="${S.hostTab === key ? 'on' : ''}">${label}</button>`).join('')}</div>
            ${runningNote}
            <fieldset id="host-fields" class="plain-fieldset" ${lockSettings ? 'disabled' : ''}>
              <div id="host-tab-body">${renderHostTabInner()}</div>
            </fieldset>
          </div>
        </div>
        <div class="ds-col">
          <div class="card map-card">${renderMapCard()}</div>
          <div class="card live-card" id="host-live">${renderLiveInner()}</div>
        </div>
      </div>
      <div class="card ds-console-card">
        <div class="card-head">
          <h3>Server log</h3>
          <div class="ds-console-tools">
            <button class="btn small" data-clear-log>Clear view</button>
            <button class="btn small" data-open="log">Open log</button>
          </div>
        </div>
        <pre id="server-console" class="console"></pre>
      </div>
    </div>`;
  if (main) main.scrollTop = top;
  renderConsole();
}

function renderHostTab() {
  const body = $('host-tab-body');
  if (!body) return;
  withFocus(() => { body.innerHTML = renderHostTabInner(); });
}

function renderHostTabInner() {
  switch (S.hostTab) {
    case 'rules': return renderRulesTab();
    case 'resources': return renderResourcesTab();
    case 'progression': return renderProgressionTab();
    case 'history': return renderHistoryTab();
    default: return renderQuickTab();
  }
}

function numOptions(values, current, labelFn) {
  const list = [];
  const seen = new Set();
  for (const v of values) {
    const n = Number(v);
    if (seen.has(n)) continue;
    seen.add(n);
    list.push({ v: n, label: labelFn(n) });
  }
  const cur = Number(current);
  if (Number.isFinite(cur) && !seen.has(cur)) {
    list.push({ v: cur, label: labelFn(cur) });
    list.sort((a, b) => a.v - b.v);
  }
  return list.map((o) => `<option value="${o.v}" ${o.v === cur ? 'selected' : ''}>${esc(o.label)}</option>`).join('');
}

function strOptions(items, current) {
  const cur = String(current == null ? '' : current);
  const list = items.map((it) => ({ ...it, value: String(it.value) }));
  if (!list.some((it) => it.value === cur)) list.push({ value: cur, label: cur, disabled: true });
  return list.map((it) => `<option value="${esc(it.value)}" ${it.value === cur ? 'selected' : ''} ${it.disabled ? 'disabled' : ''}>${esc(it.label)}</option>`).join('');
}

function renderQuickTab() {
  const p = S.plan;
  const C = S.constants || {};
  const coop = isOnslaught(p);
  const rules = C.rules || [];
  const skies = C.skies || [];
  const skills = C.skills || [];
  const diffs = C.difficulties || [];
  const standardSlots = Number(C.standardSlots) || 24;
  const maxSlots = Number(C.maxSlots) || 64;
  const maxFill = Number(C.maxFill) || 32;
  const squad = !coop && isSquadMatch(p);
  const playerSteps = coop ? (C.onslaughtPlayerSteps || [1, 2, 3, 4])
    : squad ? (C.squadPlayerSteps || [2, 4, 8, 12, 16])
    : (C.playerSteps || [2, 4, 8, 12, 16, 20, 24, 32, 40, 48, 56, 64]);
  const curPlayers = coop || squad ? playersOf(p) : Number(p.players) || 0;
  const largeMatch = !coop && !squad && (Number(p.players) || 0) > standardSlots;
  const playerLabel = (v) => (coop ? `${v} (Onslaught)` : squad ? `${v} (squad modes)` : String(v));
  const botLabel = (v) => (v === maxFill ? 'Fill all slots' : v ? String(v) : 'No bots');
  const accessHelp = p.where === 0
    ? 'Only players on this PC can join at 127.0.0.1.'
    : p.where === 1
      ? 'Players on your network can join with your local address. The server is not put on the master server list.'
      : 'The server asks the selected master server to list it so players can find it in the server browser.';
  const weaponCurrent = (S.weaponSets || []).find((w) => w.id === p.weapons);
  const weaponsOpts = (S.weaponSets || []).map((w) => (
    `<option value="${esc(w.id)}" ${w.id === p.weapons ? 'selected' : ''} ${w.available ? '' : 'disabled'}>${esc(w.name)}${w.available ? '' : ' (not installed)'}</option>`
  )).join('');
  const weaponNote = weaponCurrent && !weaponCurrent.available
    ? `<div class="ds-error-text">${esc(weaponCurrent.why || 'This weapon set is not installed.')} Choose other weapons or install a map pack that includes them.</div>`
    : '';
  const gear = p.unlocks === 1 ? 'All gear this session' : 'Earned gear';
  const xpText = p.xp ? `${p.xp}% XP` : 'XP paused';

  let matchRows = '';
  if (!coop) {
    matchRows += `<div class="setting">
      <div><div class="s-label">Bot fill per team</div></div>
      <select class="ds-select" id="plan-bots" data-plan-select="bots">${numOptions(C.botSteps || [0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 28, 32], p.bots, botLabel)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">Bot skill</div></div>
      <select class="ds-select" id="plan-bot_skill" data-plan-select="bot_skill">${strOptions(skills.map((name, i) => ({ value: i, label: name })), p.bot_skill)}</select>
    </div>`;
  } else {
    matchRows += `<div class="setting">
      <div><div class="s-label">Difficulty</div></div>
      <select class="ds-select" id="plan-difficulty" data-plan-select="difficulty">${strOptions(diffs.map((name, i) => ({ value: i, label: name })), p.difficulty)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">Enemies' health</div></div>
      <select class="ds-select" id="plan-enemy_health" data-plan-select="enemy_health">${numOptions(C.healthSteps || [25, 50, 75, 100, 125, 150, 200, 300, 500], p.enemy_health, (v) => `${v}%`)}</select>
    </div>`;
  }

  return `
    <div class="ds-section-title">Server</div>
    <div class="setting">
      <label class="s-label" for="plan-name">Server name</label>
      <input class="ds-input ds-text-input" id="plan-name" data-plan-text="name" type="text" maxlength="40" placeholder="BC2 Server" value="${esc(p.name)}">
    </div>
    <div class="setting">
      <div>
        <div class="s-label">Host type</div>
        <div class="s-help">Runs as a separate dedicated server without a game window.</div>
      </div>
      <span class="ds-fixed">Dedicated</span>
    </div>
    <div class="setting col">
      <div>
        <div class="s-label">Access</div>
        <div class="s-help">${esc(accessHelp)}</div>
      </div>
      <div class="seg">
        <button data-set-plan="where" data-value="0" class="${p.where === 0 ? 'on accent' : ''}">Local only</button>
        <button data-set-plan="where" data-value="1" class="${p.where === 1 ? 'on accent' : ''}">This network</button>
        <button data-set-plan="where" data-value="2" class="${p.where === 2 ? 'on accent' : ''}">Internet</button>
      </div>
    </div>
    <div class="setting${largeMatch ? ' col' : ''}">
      <div>
        <div class="s-label">${coop ? 'Player limit' : (p.bots > 0 ? 'Slots incl. bots' : 'Player limit')}</div>
        ${squad ? `<div class="s-help">Squad Rush and Squad Deathmatch use four squads of four, so the limit stays at 16.</div>` : ''}
      </div>
      <select class="ds-select" id="plan-players" data-plan-select="players">${numOptions(playerSteps, curPlayers, playerLabel)}</select>
    </div>
    <div class="ds-section-title">${coop ? 'Co-op' : 'Match'}</div>
    ${matchRows}
    <div class="setting">
      <div><div class="s-label">${!p.maps.some(id => id.endsWith('SDM')) ? 'Tickets' : p.maps.every(id => id.endsWith('SDM')) ? 'Kills' : 'Tickets / kills'}</div></div>
      <select class="ds-select" id="plan-tickets" data-plan-select="tickets">${numOptions(C.ticketSteps || [25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000], p.tickets, (v) => `${v}%`)}</select>
    </div>
    <div class="setting col">
      <div>
        <div class="s-label">Infantry only</div>
        <div class="s-help">Disables vehicles for everyone in this match; bots stay on foot. Shown to players while the map loads.</div>
      </div>
      <div class="seg">
        <button data-set-plan="infantry_only" data-value="0" class="${p.infantry_only ? '' : 'on accent'}">Off</button>
        <button data-set-plan="infantry_only" data-value="1" class="${p.infantry_only ? 'on accent' : ''}">On</button>
      </div>
    </div>
    <div class="setting col">
      <div><div class="s-label">Weapons</div></div>
      <select class="ds-select" id="plan-weapons" data-plan-select="weapons">${weaponsOpts}</select>
      ${weaponNote}
    </div>
    <button class="btn gear-btn" data-htab="progression" style="margin-top:14px">
      <span>${esc(gear)}   /   ${esc(xpText)}   /</span><span class="gb-edit">Edit</span>
    </button>`;
}

function chosenMasterStatus() {
  const plan = S.plan;
  if (!plan || sameMaster(plan.master, S.noMaster)) return { text: 'NOT USED', cls: '' };
  const m = S.masters.find((x) => sameMaster(x, plan.master)) || plan.master;
  if (S.mastersUi.testing[m]) return { text: 'CONNECTING ...', cls: 'asking' };
  const t = S.mastersUi.tests[m];
  if (!t) return { text: 'NOT TESTED', cls: '' };
  if (t.link === 'good') return { text: 'CONNECTED', cls: 'good' };
  if (t.link === 'other') return { text: 'DOES NOT LIST THIS GAME', cls: 'other' };
  return { text: 'NO ANSWER', cls: 'silent' };
}

function renderRulesTab() {
  const p = S.plan;
  const C = S.constants || {};
  const rules = C.rules || [];
  const skies = C.skies || [];
  const maxStart = Math.max(1, playersOf(p));
  const startOpts = [];
  for (let i = 1; i <= maxStart; i++) startOpts.push({ value: i, label: i === 1 ? '1 player' : `${i} players` });
  const masterOpts = [];
  const isNone = sameMaster(p.master, S.noMaster);
  for (const m of S.masters) {
    masterOpts.push(`<option value="${esc(m)}" ${!isNone && sameMaster(m, p.master) ? 'selected' : ''}>${esc(m)}</option>`);
  }
  if (!isNone && p.master && !S.masters.some((m) => sameMaster(m, p.master))) {
    masterOpts.push(`<option value="${esc(p.master)}" selected>${esc(p.master)}</option>`);
  }
  masterOpts.push(`<option value="${esc(S.noMaster)}" ${isNone ? 'selected' : ''}>None</option>`);
  const portBad = !portTextGood(S.portText);
  const beaconBad = !portTextGood(S.beaconText);
  const masterMissing = p.where === 2 && isNone;
  const mst = chosenMasterStatus();
  const masterHelp = masterMissing
    ? '<div class="ds-error-text">Choose a master server before listing, or switch Access to This network.</div>'
    : p.where === 1
      ? '<div class="ds-inline-note">The master server is only asked when Access is Internet.</div>'
      : p.where === 2
        ? '<div class="ds-inline-note">Players who use this master server will see your match.</div>'
        : '<div class="ds-inline-note">Local only matches are not listed on a master server.</div>';

  const ruleSeg = (field, value) => `<div class="seg">${rules.map((r) => (
    `<button data-set-plan="${field}" data-value="${r.value}" class="${Number(value) === Number(r.value) ? 'on accent' : ''}">${esc(r.name)}</button>`
  )).join('')}</div>`;

  return `
    <div class="ds-section-title">Gameplay</div>
    <div class="setting">
      <div><div class="s-label">Round starts with</div></div>
      <select class="ds-select" id="plan-start" data-plan-select="start">${strOptions(startOpts, p.start)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">Time of day</div></div>
      <select class="ds-select" id="plan-sky" data-plan-select="sky">${strOptions(skies.map((s) => ({ value: s.id, label: s.name })), p.sky)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">Hardcore</div></div>
      <div class="seg">
        <button data-set-plan="hardcore" data-value="0" class="${p.hardcore ? '' : 'on accent'}">Off</button>
        <button data-set-plan="hardcore" data-value="1" class="${p.hardcore ? 'on accent' : ''}">On</button>
      </div>
    </div>
    <div class="setting">
      <div>
        <div class="s-label">Friendly fire</div>
        <div class="s-help">Use the map's setting, allow full team damage, or disable team damage.</div>
      </div>
      ${ruleSeg('friendly_fire', p.friendly_fire)}
    </div>
    <div class="setting">
      <div><div class="s-label">Destruction</div></div>
      ${ruleSeg('destruction', p.destruction)}
    </div>
    <div class="setting">
      <div>
        <div class="s-label">Spotting while aiming</div>
        <div class="s-help">Spotted enemies stay visible to the whole team while a player aims at them.</div>
      </div>
      ${ruleSeg('spotting', p.spotting)}
    </div>
    <div class="setting">
      <div>
        <div class="s-label">Infantry only</div>
        <div class="s-help">Disables vehicles for everyone in this match; bots stay on foot. Shown to players while the map loads.</div>
      </div>
      <div class="seg">
        <button data-set-plan="infantry_only" data-value="0" class="${p.infantry_only ? '' : 'on accent'}">Off</button>
        <button data-set-plan="infantry_only" data-value="1" class="${p.infantry_only ? 'on accent' : ''}">On</button>
      </div>
    </div>
    <div class="setting">
      <div><div class="s-label">Kick after team kills</div></div>
      <select class="ds-select" id="plan-kicks" data-plan-select="kicks">${numOptions(C.kickSteps || [0, 2, 3, 5, 10, 20], p.kicks, (v) => (v ? String(v) : "Game's own"))}</select>
    </div>
    <div class="ds-section-title">Network</div>
    <div class="setting">
      <div><div class="s-label">Updates a second</div></div>
      <select class="ds-select" id="plan-rate" data-plan-select="rate">${numOptions(C.rateSteps || [0, 10, 15, 20, 30, 60], p.rate, (v) => (v === 0 ? "Game's own" : v > 30 ? '60 (experimental)' : String(v)))}</select>
    </div>
    <div class="setting col">
      <label class="s-label" for="plan-port">UDP port</label>
      <input class="ds-input short${portBad ? ' invalid' : ''}" id="plan-port" data-port-field="port" type="text" inputmode="numeric" maxlength="5" placeholder="19567" value="${esc(S.portText)}">
      <div id="port-error" class="ds-error-text${portBad ? '' : ' hidden'}">${portBad ? 'Set a UDP port from 1024 to 65535 in Rules & server.' : ''}</div>
    </div>
    <div class="setting col">
      <div>
        <label class="s-label" for="plan-beacon">Beacon port</label>
        <div class="s-help">Used to find the server on the local network.</div>
      </div>
      <input class="ds-input short${beaconBad ? ' invalid' : ''}" id="plan-beacon" data-port-field="beacon" type="text" inputmode="numeric" maxlength="5" placeholder="19432" value="${esc(S.beaconText)}">
      <div id="beacon-error" class="ds-error-text${beaconBad ? '' : ' hidden'}">${beaconBad ? 'Set a beacon port from 1024 to 65535 in Rules & server.' : ''}</div>
    </div>
    <div class="setting col">
      <div>
        <div class="s-label">Master server</div>
        <div class="s-help">A master server lists matches in the server browser.</div>
      </div>
      <div class="row-btns" style="margin-top:0; width:100%">
        <select class="ds-select" id="plan-master" data-plan-select="master" style="flex:1; max-width:none">${masterOpts.join('')}</select>
        <button class="btn" data-goto-masters>Edit</button>
      </div>
      <div class="ds-inline-note" style="margin-top:0">Master server status: <span class="master-status ${mst.cls}" style="text-align:left">${esc(mst.text)}</span></div>
      ${masterHelp}
    </div>`;
}

function renderResourcesTab() {
  const p = S.plan;
  const sys = S.system || {};
  const count = Math.max(1, Math.min(64, Number(sys.cores) || 1));
  const chosen = new Set((p.cpu_cores || []).map(Number));
  const mem = Number(p.memory_mb) || 0;
  const presets = [0, 512, 1024, 2048, 4096, 8192];
  if (mem > 0 && !presets.includes(mem)) presets.push(mem);
  presets.sort((a, b) => a - b);
  const chips = [];
  for (let i = 0; i < count; i++) {
    const on = chosen.has(i);
    chips.push(`<button type="button" class="core-chip${on ? ' on' : ''}" data-core="${i}" title="Allow this server to run on CPU ${i}">CPU ${i}</button>`);
  }
  const coreList = [...chosen].sort((a, b) => a - b).filter((i) => i >= 0 && i < count);
  const coreSummary = coreList.length
    ? `Using ${coreList.length} of ${count} logical core${count === 1 ? '' : 's'}: ${coreList.join(', ')}`
    : `All ${count} logical core${count === 1 ? '' : 's'} available (Windows decides)`;
  const memSummary = mem ? `Memory limit: ${formatMem(mem)} (${mem} MB)` : 'Memory: no limit';
  return `
    <div class="ds-section-title">This machine</div>
    <div class="res-summary">
      <div><span>Logical CPU cores</span><b>${count}</b></div>
      <div><span>Installed RAM</span><b>${sys.totalMemMb ? formatMem(sys.totalMemMb) : 'Unknown'}</b></div>
      <div><span>Host</span><b>${esc(sys.hostname || 'This PC')}</b></div>
    </div>
    <div class="ds-section-title" style="margin-top:18px">CPU cores</div>
    <div class="setting col">
      <div>
        <div class="s-label">Allowed cores for this server</div>
        <div class="s-help">Pick the logical processors this server may run on. Every server has its own selection; limiting one server to different cores than another keeps them from competing for the same CPU time.</div>
      </div>
      <div class="core-grid">${chips.join('')}</div>
      <div class="res-line">${esc(coreSummary)}</div>
      <div class="row-btns">
        <button type="button" class="btn small" data-core-clear ${coreList.length ? '' : 'disabled'}>Clear (all cores)</button>
      </div>
    </div>
    <div class="ds-section-title">Memory</div>
    <div class="setting col">
      <div>
        <label class="s-label" for="plan-memory">RAM limit in MB</label>
        <div class="s-help">Caps how much memory this server process can commit. Leave empty or 0 for no limit. The minimum limit is 128 MB; a limit that is too small can make the server fail to start or fail when loading a map.</div>
      </div>
      <div class="res-mem-row">
        <input class="ds-input res-mem-input" id="plan-memory" data-memory-input type="text" inputmode="numeric" maxlength="7" placeholder="Unlimited" value="${mem ? String(mem) : ''}">
        <span class="ds-muted">MB</span>
      </div>
      <div class="res-presets">
        ${presets.map((v) => `<button type="button" class="btn small${mem === v ? ' on' : ''}" data-memory-preset="${v}">${v === 0 ? 'No limit' : formatMem(v)}</button>`).join('')}
      </div>
      <div class="res-line" id="res-mem-line">${esc(memSummary)}</div>
    </div>
    <div class="ds-inline-note res-note">Limits are applied when the server starts through a Windows Job Object and cover the server process and anything it starts. Leave both unset to let Windows manage resources. Changes take effect the next time this server starts.</div>`;
}

function renderProgressionTab() {
  const p = S.plan;
  const C = S.constants || {};
  const busy = S.running || S.progression.busy;
  const note = S.progression.note;
  const xpSteps = C.xpSteps || [0, 10, 25, 50, 75, 100, 125, 150, 200, 300, 500, 1000];
  const xpOpts = numOptions(xpSteps, p.xp, (v) => (v ? `${v}%` : 'Paused'));
  return `
    <div class="ds-section-title">Next hosted session</div>
    <div class="setting">
      <div><div class="s-label">Gear access</div></div>
      <div class="seg">
        <button data-set-plan="unlocks" data-value="2" class="${p.unlocks === 1 ? '' : 'on'}">Earn by rank</button>
        <button data-set-plan="unlocks" data-value="1" class="${p.unlocks === 1 ? 'on accent' : ''}">All this session</button>
      </div>
    </div>
    <div class="setting">
      <div><div class="s-label">XP rate</div></div>
      <select class="ds-select" id="plan-xp" data-plan-select="xp">${xpOpts}</select>
    </div>
    <div class="gear-panel">
      <b>${p.unlocks === 1 ? 'Temporary access' : 'Ranked unlocks'}</b>
      <p>${p.unlocks === 1
        ? 'Everyone can use all gear in the selected weapon set until the host stops. Saved ranks stay intact.'
        : 'Players unlock gear in the selected weapon set as they earn ranks on this host.'}</p>
      <p>${p.xp
        ? 'XP is saved at the selected rate, even with all gear enabled.'
        : 'No XP is earned while paused. This setting carries over.'}</p>
    </div>
    <div class="ds-section-title" style="margin-top:20px">SAVED RANKS   /   DEDICATED SERVER</div>
    <div class="ds-inline-note">Use Player history to manage one player at a time. Each host has its own records.</div>
    <div class="row-btns">
      <button class="btn danger" data-prof-reset-all ${busy ? 'disabled' : ''}>${busy ? 'Stop host to reset ranks' : 'Reset all player ranks'}</button>
    </div>
    ${note ? `<div class="hist-note ${note.ok ? 'ok' : 'bad'}">${esc(note.text)}</div>` : ''}`;
}

function historyShownPlayers() {
  const query = keyOf(S.progression.search);
  return S.progression.players.filter((p) => String(p.name).includes(query));
}

function renderHistoryTab() {
  const busy = S.running || S.progression.busy;
  const shown = historyShownPlayers();
  if (!shown.some((p) => p.name === S.progression.selected)) {
    S.progression.selected = shown.length ? shown[0].name : '';
  }
  const note = S.progression.note;
  let body = '';
  if (!S.progression.loaded && S.progression.loading) {
    body = '<div class="admin-empty">Loading saved players ...</div>';
  } else if (S.progression.error) {
    body = `<div class="admin-empty ds-bad-text">${esc(S.progression.error)}</div>`;
  } else if (shown.length === 0) {
    body = `<div class="admin-empty">${S.progression.players.length === 0 ? 'No saved players on this host yet.' : 'No players match your search.'}</div>`;
  } else {
    body = `<div class="hist-table">
      <div class="hist-head"><span>PLAYER  (${shown.length})</span><span class="r">RANK</span><span class="r">XP</span></div>
      <div class="hist-scroll">${shown.map((p) => `
        <button class="hist-row${p.name === S.progression.selected ? ' on' : ''}" data-hist-player="${esc(p.name)}">
          <span class="pname">${esc(p.name)}</span>
          <span class="r">${p.rank}</span>
          <span class="r">${p.xpValue}</span>
        </button>`).join('')}
      </div>
    </div>`;
  }

  let detail = '';
  const selected = shown.find((p) => p.name === S.progression.selected);
  if (selected) {
    const pct = Math.max(0, Math.min(100, (Number(selected.progress) || 0) * 100));
    detail = `<div class="hist-detail">
      <div class="hist-detail-name">${esc(selected.name)}</div>
      <div class="hist-rank-line">RANK ${selected.rank}     /     ${selected.xpValue} XP</div>
      <div class="hist-next">${selected.rank >= 50 ? 'Maximum rank' : `${selected.toNext} XP to rank ${selected.rank + 1}`}</div>
      <div class="progress slim"><div class="bar"><i style="width:${pct.toFixed(1)}%"></i></div></div>
      <div class="hist-actions">
        <button class="btn" data-prof-act="max" ${busy || selected.rank === 50 ? 'disabled' : ''}>Set rank to 50</button>
        <button class="btn" data-prof-act="reset" ${busy || selected.xp === 0 ? 'disabled' : ''}>Reset to 0 XP</button>
        <button class="btn danger" data-prof-act="delete" ${busy ? 'disabled' : ''}>Delete record</button>
      </div>
      <div class="hist-note${busy ? ' busy' : ''}">${esc(busy
        ? 'Stop this host before editing ranks. Refresh to load its latest saved XP.'
        : 'Changes apply to this host only. Players are identified by saved name. A deleted player starts fresh when they return.')}</div>
    </div>`;
  } else if (!S.progression.loading) {
    detail = `<div class="hist-note">Select a saved player to view rank and XP. In-game and dedicated hosts keep separate records.</div>`;
  }

  return `
    <div class="ds-section-title">Saved ranks</div>
    <div class="setting" style="padding-top:4px">
      <div>
        <div class="s-label">Saved ranks</div>
        <div class="s-help">This server instance keeps its own records in ${esc(S.info && S.info.serverFolder ? `${S.info.serverFolder}\\progression.txt` : 'its server folder\\progression.txt')}.</div>
      </div>
      <span class="ds-fixed">Dedicated</span>
    </div>
    <div class="hist-toolbar">
      <input class="ds-input" id="hist-search" data-hist-search type="text" maxlength="40" placeholder="All players" value="${esc(S.progression.search)}">
      <button class="btn" data-hist-refresh>Refresh</button>
    </div>
    ${body}
    ${detail}
    ${note ? `<div class="hist-note ${note.ok ? 'ok' : 'bad'}">${esc(note.text)}</div>` : ''}`;
}

// ---- Map rotation ----

function mapFilter(field, title, all, values) {
  const options = [...new Set(values.filter(Boolean))];
  if (!options.includes(S.mapFilters[field])) S.mapFilters[field] = '';
  return `<label>${title}<select class="ds-select" id="map-filter-${field}" data-map-filter="${field}">
    <option value="">${all}</option>
    ${options.map((value) => `<option value="${esc(value)}" ${value === S.mapFilters[field] ? 'selected' : ''}>${esc(value)}</option>`).join('')}
  </select></label>`;
}

function matchesFilters(level) {
  const { mode, game, layout } = S.mapFilters;
  return (!mode || level.mode === mode) && (!game || level.game === game)
    && (!layout || (layoutOf(level) || 'Default') === layout);
}

function layoutOf(level) {
  const id = String(level.id || '');
  const m = /_(16|32|64)(?:_(?:CQ|GR|SQR|SR|SDM|R))?$/.exec(id);
  return m ? `${m[1]} players` : '';
}

function modeRank(mode) {
  const order = { Conquest: 0, Rush: 1, 'Squad Rush': 2, 'Squad Deathmatch': 3, Onslaught: 4 };
  return mode in order ? order[mode] : 5;
}

function renderMapCard() {
  return `<div class="card-head"><h3>Maps &amp; rotation</h3><span class="muted small" id="map-count-head">${S.plan.maps.length} selected · ${S.levels.length} available</span></div>
    <div id="map-card-body">${renderMapCardBody()}</div>`;
}

function renderMapCardBody() {
  const runs = S.running;
  const filters = [
    mapFilter('mode', 'Game mode', 'All modes', S.levels.map(l => l.mode).sort((a,b) => modeRank(a) - modeRank(b))),
    mapFilter('game', 'Source game', 'All games', S.levels.map(l => l.game).sort()),
    mapFilter('layout', 'Map layout', 'All sizes', S.levels.map(l => layoutOf(l) || 'Default').sort()),
  ].join('');
  const variants = S.levels.filter(matchesFilters);
  let listHtml = '';
  if (S.levels.length === 0) {
    listHtml = `<div class="admin-empty" style="padding:12px">No maps can be hosted yet. Open Game &amp; files to unpack the game disc and add Multiplayer Update 3, Title Update 6 (game_03.xex) and map packs.</div>`;
  } else if (variants.length === 0) {
    listHtml = `<div class="admin-empty" style="padding:12px">No installed maps match these filters.</div>`;
  } else {
    listHtml = variants.map((level) => {
      const order = S.plan.maps.indexOf(level.id);
      const on = order >= 0;
      const label = [level.mode, layoutOf(level)].filter(Boolean).join(" / ");
      return `<button type="button" aria-pressed="${on}" ${runs ? "disabled" : ""} class="map-row${on ? ' on' : ''}${runs ? ' disabled' : ''}" data-map-id="${esc(level.id)}" title="${esc(level.label || level.id)}">
        <span class="map-check">✓</span>
        <span class="map-order">${on ? order + 1 : ''}</span>
        <span class="map-game">${esc(level.game || '')}</span>
        <span class="map-name">${esc(level.name || level.id)}</span>
        <span class="map-mode">${esc(label)}</span>
      </button>`;
    }).join('');
  }
  const installedIds = new Set(S.levels.map((l) => l.id));
  const missingRows = S.plan.maps.filter((id) => !installedIds.has(id)).map((id) => {
    const order = S.plan.maps.indexOf(id);
    return `<button class="map-row on" data-map-id="${esc(id)}" ${runs ? 'disabled' : ''} title="This map is not installed. Click to remove it.">
      <span class="map-check">✓</span>
      <span class="map-order">${order + 1}</span>
      <span class="map-game">GONE</span>
      <span class="map-name">${esc(id)}</span>
      <span class="map-mode">not installed · click to remove</span>
    </button>`;
  }).join('');
  if (missingRows) listHtml = missingRows + listHtml;

  const maps = S.plan.maps;
  let turn;
  if (maps.length === 0) {
    turn = 'Choose at least one map.';
  } else {
    turn = maps.length === 1 ? 'Repeat   /   ' : `${maps.length} maps   /   `;
    for (let i = 0; i < maps.length; i++) {
      const base = maps.length === 1 ? 'Repeat   /   ' : `${maps.length} maps   /   `;
      const next = (i === 0 ? base : turn) + (i ? ', ' : '') + rotationName(maps[i]);
      const rest = i + 1 < maps.length ? `   +${maps.length - i - 1} more` : '';
      if (i > 0 && (next + rest).length > 82) {
        if (i === 0) turn = next;
        turn += `   +${maps.length - i} more`;
        break;
      }
      turn = next;
    }
  }

  const d = S.diagnostics || {};
  const packs = d.packs || [];
  const onPacks = packs.filter((p) => p.enabled);
  const offPacks = packs.filter((p) => !p.enabled);
  let packLine = '';
  if (packs.length) {
    const mapCount = onPacks.reduce((n, p) => n + (p.maps ? p.maps.length : 0), 0);
    packLine = `Custom map packs: ${onPacks.length} enabled (${mapCount} map${mapCount === 1 ? '' : 's'}).`;
    if (offPacks.length) packLine += ` Switched off: ${offPacks.map((p) => p.name).join(', ')}.`;
    if (onPacks.length && d.dlcVersion !== 3) packLine += ' They join the rotation once Update 3 and Title Update 6 are ready.';
  } else {
    packLine = `No custom map packs installed. Add them on the Game & files page; a pack switched off stays off.`;
  }

  const tags = [
    `<span class="tag ${d.exeExists ? 'ok' : 'bad'}">Dedicated program ${d.exeExists ? 'found' : 'missing'}</span>`,
    `<span class="tag ${d.update3 ? 'ok' : 'bad'}">Update 3 ${d.update3 ? 'found' : 'missing'}</span>`,
    `<span class="tag ${d.titleUpdate ? 'ok' : 'bad'}">Title Update 6 ${d.titleUpdate ? 'found' : 'missing'}</span>`,
    `<span class="tag ${S.levels.length ? 'ok' : 'bad'}">${S.levels.length} map${S.levels.length === 1 ? '' : 's'}</span>`,
  ];

  return `
    <div class="map-kind-row">
      ${filters}
    </div>
    <div class="map-list">${listHtml}</div>
    <div class="map-summary">${maps.length ? esc(turn) : '<span class="ds-muted">Choose at least one map.</span>'}</div>
    <div class="map-foot"><span>${esc(packLine)}</span><button class="link-btn" data-goto-game>Game &amp; files</button></div>
    <div class="ds-diag">${tags.join('')}</div>`;
}

function renderMapCardOnly() {
  const body = $('map-card-body');
  if (!body) return;
  withFocus(() => { body.innerHTML = renderMapCardBody(); });
  const head = $('map-count-head');
  if (head) head.textContent = `${S.plan.maps.length} selected · ${S.levels.length} available`;
}

function toggleMap(id) {
  if (S.running) return;
  const p = S.plan;
  const at = p.maps.indexOf(id);
  if (at >= 0) {
    p.maps.splice(at, 1);
  } else {
    if (p.maps.length && isOnslaught(p) !== String(id).startsWith('ONS_')) p.maps = [];
    if (p.maps.length >= 32) {
      toast('A rotation can hold up to 32 maps.', 'error');
      return;
    }
    p.maps.push(id);
  }
  clampStart();
  scheduleSave();
  const list = document.querySelector('.map-list');
  const scroll = list ? list.scrollTop : 0;
  renderHost();
  const next = document.querySelector('.map-list');
  if (next) next.scrollTop = scroll;
  renderSidebar();
}

// ---- Live server card ----

function joinAddresses(port) {
  const list = [];
  for (const ip of S.addresses || []) list.push(`${ip}:${port}`);
  if (!list.length) list.push(`127.0.0.1:${port}`);
  return list;
}

function renderLiveInner() {
  const s = S.server || {};
  const running = !!S.running;
  const p = running && s.plan ? s.plan : S.plan;
  if (running) {
    const state = s.state || 'starting';
    const name = upper(p.name);
    let tail, cls;
    if (state === 'playing') { tail = 'IS RUNNING'; cls = 'st-good'; }
    else if (Number(s.seconds) > 90) { tail = 'DOES NOT GET READY: STOP IT'; cls = 'st-bad'; }
    else { tail = 'IS STARTING'; cls = 'st-warn'; }
    const mapText = s.map ? rotationName(s.map) : '-';
    const wanted = p.where === 2;
    const listing = String(s.listing || '');
    const there = listing.startsWith('listed');
    let listingLine, listingCls;
    if (!wanted) {
      listingLine = "Not on a master server's list";
      listingCls = 'ds-muted';
    } else if (there) {
      listingLine = listing === 'listed' ? "Online: on the master server's list" : "LAN only: the master server has your network's address";
      listingCls = 'ds-ok-text';
    } else if (!listing) {
      listingLine = 'Asking the master server ...';
      listingCls = 'ds-muted';
    } else {
      listingLine = `Not listed: ${listing}`;
      listingCls = 'ds-bad-text';
    }
    const ri = rosterInfo(s, Number(p.players) || 0);
    const addrs = joinAddresses(Number(p.port) || 0);
    return `
      <div class="card-head"><h3>Server</h3><span class="tag ${s.own ? 'run' : 'warn'}">${s.own ? 'Running here' : 'Running outside'}</span></div>
      <div class="status-title"><span class="st-normal">${esc(name)}</span>&nbsp;&nbsp;<span class="${cls}">${esc(tail)}</span></div>
      <div class="status-meta">Map: ${esc(mapText)}     Players: ${esc(ri.lineup)}${ri.limited ? `<span class="ds-warn-text"> (engine limit ${ri.engine})</span>` : ''}     Port: ${Number(p.port) || 0}</div>
      <div class="status-listing ${listingCls}">${esc(listingLine)}</div>
      ${state !== 'playing' ? '<div class="progress slim"><div class="bar indeterminate"><i></i></div></div>' : ''}
      ${!s.own ? '<div class="ds-inline-note">This server was started outside this launcher. Stop it here before changing settings.</div>' : ''}
      <div class="ds-inline-note">Join with UDP port ${Number(p.port) || 0}; beacon port ${Number(p.beacon) || 0}:</div>
      <div class="status-addr">${addrs.map(esc).join('<br>')}<br>127.0.0.1:${Number(p.port) || 0}</div>
      ${s.lastError ? `<div class="alert bad">${esc(s.lastError)}</div>` : ''}
      <div class="status-buttons">
        <button class="btn danger" data-stop-server>Stop your server</button>
        <button class="btn primary" disabled>The server is running</button>
      </div>`;
  }

  const problems = startProblems();
  return `
    <div class="card-head"><h3>Server</h3><span class="tag">Stopped</span></div>
    <div class="status-stopped">The server is stopped.</div>
    ${problems.length ? `<div class="ds-inline-note ds-bad-text" style="margin-top:8px">${problems.map(esc).join('<br>')}</div>` : `<div class="ds-inline-note" style="margin-top:8px">Ready to start on UDP port ${Number(p.port) || 0} with ${p.maps.length} map${p.maps.length === 1 ? '' : 's'}.</div>`}
    ${S.startError ? `<div class="alert bad">${esc(S.startError)}</div>` : ''}
    ${!S.startError && s.lastError ? `<div class="alert bad">${esc(s.lastError)}</div>` : ''}
    <div class="status-buttons">
      <button class="btn primary" data-start-server ${canStart() ? '' : 'disabled'}>Start the server</button>
    </div>`;
}

function renderHostLive() {
  const el = $('host-live');
  if (!el) return;
  el.innerHTML = renderLiveInner();
}

function updatePortErrorUi() {
  const portBad = !portTextGood(S.portText);
  const beaconBad = !portTextGood(S.beaconText);
  const pe = $('port-error');
  if (pe) {
    pe.textContent = portBad ? 'Set a UDP port from 1024 to 65535 in Rules & server.' : '';
    pe.classList.toggle('hidden', !portBad);
  }
  const pi = $('plan-port');
  if (pi) pi.classList.toggle('invalid', portBad);
  const be = $('beacon-error');
  if (be) {
    be.textContent = beaconBad ? 'Set a beacon port from 1024 to 65535 in Rules & server.' : '';
    be.classList.toggle('hidden', !beaconBad);
  }
  const bi = $('plan-beacon');
  if (bi) bi.classList.toggle('invalid', beaconBad);
}

// ---- Console ----

function renderConsole() {
  const pre = $('server-console');
  if (!pre) return;
  if (!S.logs.length) {
    pre.textContent = 'No server output yet.';
    return;
  }
  pre.textContent = S.logs.join('\n') + '\n';
  pre.scrollTop = pre.scrollHeight;
}

function appendConsole(lines) {
  if (!Array.isArray(lines) || !lines.length) return;
  const before = S.logs.length;
  S.logs.push(...lines);
  const trimmed = before + lines.length > LOG_CAP;
  if (trimmed) S.logs = S.logs.slice(-LOG_CAP);
  const pre = $('server-console');
  if (!pre) return;
  const atBottom = pre.scrollTop + pre.clientHeight >= pre.scrollHeight - 30;
  if (pre.textContent === 'No server output yet.') pre.textContent = '';
  if (trimmed) pre.textContent = S.logs.join('\n') + '\n';
  else pre.textContent += lines.join('\n') + '\n';
  if (atBottom) pre.scrollTop = pre.scrollHeight;
}

// ---- Start / stop / status ----

function redrawForStateChange() {
  if (S.page === 'host') renderHost();
  else if (S.page === 'admin') renderAdmin();
  else if (S.page === 'masters') renderMasters();
  else if (S.page === 'game') renderGamePage();
}

async function startServer() {
  if (!canStart()) return;
  S.startError = '';
  cancelPendingSave();
  try {
    const res = await window.ds.start(S.plan);
    applyBackendPlan(res.plan);
    S.server = res.server || S.server;
    S.running = !!S.server.running;
    S.adminUi.optimistic = {};
    S.adminUi.note = null;
    redrawForStateChange();
    renderSidebar();
    pollStatus();
  } catch (e) {
    S.startError = e.message;
    toast(e.message, 'error');
    renderHostLive();
  }
}

async function stopServer() {
  try {
    await window.ds.stop();
    const st = await window.ds.status();
    S.server = st.server;
    S.admin = st.admin || S.admin;
    S.servers = st.servers || S.servers;
    S.serversSig = serversSignature(S.servers);
    S.running = !!st.running;
    S.adminUi.optimistic = {};
    S.adminUi.note = null;
    if (!S.running) S.progression.busy = false;
    redrawForStateChange();
    renderSidebar();
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function pollStatus() {
  if (!S.loaded || S.polling) return;
  S.polling = true;
  try {
    const st = await window.ds.status();
    if (!st) return;
    const prev = S.running;
    const prevSig = S.serversSig;
    S.server = st.server;
    S.admin = st.admin || S.admin;
    S.running = !!st.running;
    if (Array.isArray(st.servers)) {
      S.servers = st.servers;
      S.serversSig = serversSignature(S.servers);
    }
    if (prev !== S.running) {
      S.startError = '';
      S.adminUi.optimistic = {};
      if (!S.running) S.progression.busy = false;
      redrawForStateChange();
    } else if (S.page === 'host') {
      renderHostLive();
    } else if (S.page === 'admin') {
      renderAdmin();
    } else if (S.page === 'game' && prevSig !== S.serversSig) {
      renderGamePage();
    }
    maybeAutoTestMasters();
    renderSidebar();
    if (S.install.running || S.page === 'game') pollInstall();
  } catch {} finally {
    S.polling = false;
  }
}

// ---- Server instances and resources ----

async function selectServer(id) {
  if (!id || id === S.id) return;
  await flushSave();
  await loadServer(id);
}

async function createServer() {
  await flushSave();
  try {
    const r = await window.ds.createServer();
    await loadServer(r.id);
    toast(`${r.label} created.`, 'ok');
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function duplicateCurrent() {
  await flushSave();
  try {
    const r = await window.ds.duplicateServer(S.id);
    await loadServer(r.id);
    toast(`${r.label} created as a copy of ${S.label}.`, 'ok');
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function renameCurrent() {
  const raw = await promptDialog({
    title: 'Rename server',
    body: 'This changes the name shown in the server list. The in-game server name on Quick setup stays unless it matched the old label.',
    label: 'Server label',
    value: S.label || '',
    placeholder: 'Expanse Server 1',
    confirmLabel: 'Rename',
  });
  if (raw == null) return;
  const label = String(raw).trim();
  if (!label) { toast('Give the server a name.', 'error'); return; }
  if (label === S.label) return;
  try {
    await flushSave();
    const r = await window.ds.renameServer(S.id, label);
    if (r.plan) applyBackendPlan(r.plan);
    await refreshInfo();
    toast(`Renamed to ${r.label}.`, 'ok');
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function deleteCurrent() {
  const label = S.label || S.id;
  const others = (S.servers || []).length - 1;
  const ok = await confirmDialog({
    title: `Delete ${label}?`,
    body: `Its settings, saved admins and player ranks are deleted from this PC. ${others} other server${others === 1 ? '' : 's'} stay. This cannot be undone.`,
    confirmLabel: 'Delete server',
    cancelLabel: 'Keep it',
    danger: true,
  });
  if (!ok) return;
  try {
    await flushSave();
    const r = await window.ds.deleteServer(S.id);
    await loadServer(r.activeId);
    toast(`${label} deleted.`, 'ok');
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function startAllServers() {
  await flushSave();
  const targets = (S.servers || []).filter((s) => !s.running);
  if (!targets.length) return;
  const errors = [];
  let started = 0;
  for (const s of targets) {
    try {
      await window.ds.startById(s.id);
      started++;
    } catch (e) {
      errors.push(`${s.label}: ${e.message}`);
    }
  }
  await pollStatus();
  if (started) toast(`${started} server${started === 1 ? '' : 's'} started.`, 'ok');
  if (errors.length) toast(errors.length === 1 ? errors[0] : `${errors[0]} (+${errors.length - 1} more)`, 'error');
}

async function stopAllServers() {
  const targets = (S.servers || []).filter((s) => s.running);
  if (!targets.length) return;
  const errors = [];
  let stopped = 0;
  for (const s of targets) {
    try {
      await window.ds.stopById(s.id);
      stopped++;
    } catch (e) {
      errors.push(`${s.label}: ${e.message}`);
    }
  }
  await pollStatus();
  if (stopped) toast(`${stopped} server${stopped === 1 ? '' : 's'} stopped.`, 'ok');
  if (errors.length) toast(errors.length === 1 ? errors[0] : `${errors[0]} (+${errors.length - 1} more)`, 'error');
}

function toggleCore(index) {
  if (S.running || !S.plan) return;
  const set = new Set((S.plan.cpu_cores || []).map(Number));
  if (set.has(index)) set.delete(index); else set.add(index);
  S.plan.cpu_cores = [...set].sort((a, b) => a - b);
  scheduleSave();
  renderHostTab();
  renderSidebar();
}

function clearCores() {
  if (S.running || !S.plan) return;
  S.plan.cpu_cores = [];
  scheduleSave();
  renderHostTab();
  renderSidebar();
}

function setMemoryPreset(raw) {
  if (S.running || !S.plan) return;
  const n = Math.max(0, Math.round(Number(raw) || 0));
  S.plan.memory_mb = n;
  scheduleSave();
  renderHostTab();
  renderSidebar();
}

function commitMemoryInput(el) {
  if (S.running || !S.plan) return;
  let n = Number(String(el.value || '').replace(/\D/g, ''));
  if (!String(el.value || '').trim() || !Number.isFinite(n) || n <= 0) n = 0;
  else n = Math.max(128, Math.min(1048576, Math.round(n)));
  S.plan.memory_mb = n;
  el.value = n ? String(n) : '';
  scheduleSave();
  const line = $('res-mem-line');
  if (line) line.textContent = n ? `Memory limit: ${formatMem(n)} (${n} MB)` : 'Memory: no limit';
  $$('[data-memory-preset]').forEach((b) => b.classList.toggle('on', Number(b.dataset.memoryPreset) === n));
  renderSidebar();
}

// ---- Game & files page ----

function installKindLabel(kind) {
  if (kind === 'iso') return 'Game disc unpack';
  if (kind === 'maps') return 'Map pack install';
  if (kind === 'content') return 'DLC & update install';
  return 'Game files task';
}

function installResultText(ins) {
  if (!ins || !ins.result) return '';
  const r = ins.result;
  if (ins.kind === 'iso') return r.detail || 'Game files ready.';
  if (ins.kind === 'maps' && r.pack) {
    const n = Array.isArray(r.pack.maps) ? r.pack.maps.length : 0;
    return `${r.pack.name} installed with ${n} map${n === 1 ? '' : 's'}.`;
  }
  if (ins.kind === 'content') {
    const parts = [];
    if (Array.isArray(r.dlc) && r.dlc.length) parts.push(`DLC: ${r.dlc.join(', ')}`);
    if (Array.isArray(r.updates) && r.updates.length) parts.push(`Title update: ${r.updates.join(', ')}`);
    return parts.join(' · ') || 'Content installed.';
  }
  return '';
}

function installSignature(ins) {
  if (!ins) return '';
  return [
    ins.running ? 1 : 0, ins.kind || '', ins.progress == null ? '' : Math.round(ins.progress * 100),
    ins.text || '', ins.error || '', ins.done ? 1 : 0, ins.startedAt || 0, JSON.stringify(ins.result || null),
  ].join('|');
}

function renderInstallProgressHtml(ins) {
  if (!ins.running) return '';
  if (ins.progress == null) return '<div class="progress slim"><div class="bar indeterminate"><i></i></div></div>';
  const pct = Math.max(0, Math.min(100, Math.round(ins.progress * 100)));
  return `<div class="progress slim"><div class="bar"><i style="width:${pct}%"></i></div></div><div class="install-pct">${pct}%</div>`;
}

function updateInstallCard(ins) {
  const card = $('install-card');
  if (!card) return false;
  const title = $('install-title');
  if (title) title.textContent = `${installKindLabel(ins.kind)} in progress`;
  const text = $('install-text');
  if (text) {
    text.textContent = ins.text || '';
    text.classList.toggle('hidden', !ins.text);
  }
  const prog = $('install-progress');
  if (prog) prog.innerHTML = renderInstallProgressHtml(ins);
  return true;
}

function renderInstallTaskCard() {
  const ins = S.install || {};
  if (!ins.running && !ins.done && !ins.error) return '';
  const kind = ins.kind || '';
  const cancelled = ins.error === 'Cancelled.';
  const title = ins.running ? `${installKindLabel(kind)} in progress` : (ins.error ? (cancelled ? 'Task cancelled' : 'Task failed') : 'Task finished');
  const tone = ins.running ? 'warn' : (ins.error ? (cancelled ? 'warn' : 'bad') : 'ok');
  const skipped = ins.result && Array.isArray(ins.result.skipped) ? ins.result.skipped : [];
  return `<div class="card install-card" id="install-card">
    <div class="card-head"><h3 id="install-title">${esc(title)}</h3><span class="tag ${tone}">${esc(ins.running ? 'Working' : (ins.error ? (cancelled ? 'Cancelled' : 'Failed') : 'Done'))}</span></div>
    <div class="install-text${ins.text ? '' : ' hidden'}" id="install-text">${esc(ins.text || '')}</div>
    <div id="install-progress">${renderInstallProgressHtml(ins)}</div>
    ${ins.error && !cancelled ? `<div class="alert bad" style="margin:10px 0 0">${esc(ins.error)}</div>` : ''}
    ${cancelled ? '<div class="hist-note">The task was cancelled. Files that were already copied may remain in the game folder.</div>' : ''}
    ${!ins.running && !ins.error ? `<div class="hist-note ok">${esc(installResultText(ins) || 'Finished.')}</div>` : ''}
    ${skipped.length ? `<div class="install-skipped"><b>Some files were skipped:</b><br>${skipped.map((x) => esc(x)).join('<br>')}</div>` : ''}
    ${ins.running ? '<div class="row-btns"><button class="btn danger" data-game-cancel>Cancel task</button></div>' : ''}
  </div>`;
}

function renderGamePage() {
  const host = $('page-game');
  if (!host || !S.plan || !S.loaded) return;
  const main = $('main');
  const top = main ? main.scrollTop : 0;
  const d = S.diagnostics || {};
  const ins = S.install || {};
  const running = (S.servers || []).filter((s) => s.running);
  const anyRunning = running.length > 0;
  const lockGame = anyRunning || !!ins.running;
  const iso = S.setup.isoSource;
  const chk = S.setup.isoInfo;
  const packBusy = S.setup.packBusy;
  const packs = Array.isArray(d.packs) ? d.packs : [];
  const dlcs = Array.isArray(d.dlc) ? d.dlc : [];

  let checkHtml = '';
  if (iso && !chk) {
    checkHtml = '<div class="ds-inline-note" style="margin-top:10px">Checking the chosen disc source...</div>';
  } else if (iso && chk) {
    checkHtml = chk.ok
      ? `<div class="hist-note ok">${esc(chk.warning || (chk.kind === 'iso' ? 'Valid Bad Company 2 disc image.' : 'Valid Bad Company 2 disc folder.'))}</div>`
      : `<div class="alert bad" style="margin:10px 0 0">${esc(chk.error || 'This is not a Bad Company 2 disc image or disc folder.')}</div>`;
  }

  const folderTags = [
    `<span class="tag ${d.exeExists ? 'ok' : 'bad'}">Dedicated program ${d.exeExists ? 'found' : 'missing'}</span>`,
    `<span class="tag ${d.gameFilesExists ? 'ok' : 'bad'}">Game files ${d.gameFilesExists ? 'found' : 'missing'}</span>`,
    `<span class="tag ${d.update3 ? 'ok' : 'bad'}">Update 3 ${d.update3 ? 'found' : 'missing'}</span>`,
    `<span class="tag ${d.titleUpdate ? 'ok' : 'bad'}">Title Update 6 ${d.titleUpdate ? 'found' : 'missing'}</span>`,
    `<span class="tag ${S.levels.length ? 'ok' : 'bad'}">${S.levels.length} map${S.levels.length === 1 ? '' : 's'}</span>`,
  ].join('');

  const packRows = packs.length
    ? packs.map((p) => {
      const maps = Array.isArray(p.maps) ? p.maps : [];
      const busy = packBusy === p.folderName;
      return `<div class="pack-row${p.enabled ? '' : ' off'}">
        <div class="pack-main">
          <div class="pack-name">${esc(p.name)}</div>
          <div class="pack-meta">${maps.length} map${maps.length === 1 ? '' : 's'} · ${p.enabled ? 'Enabled' : 'Switched off'}${maps.length ? ` · ${esc(maps.slice(0, 3).map((m) => m.name).join(', '))}${maps.length > 3 ? ', ...' : ''}` : ''}</div>
        </div>
        <button class="btn small${p.enabled ? '' : ' primary'}" data-pack-toggle="${esc(p.folderName)}" data-pack-enable="${p.enabled ? '0' : '1'}" ${(lockGame || packBusy) ? 'disabled' : ''}>${busy ? 'Working...' : (p.enabled ? 'Switch off' : 'Enable')}</button>
      </div>`;
    }).join('')
    : '<div class="admin-empty" style="padding:12px">No map packs installed in this game folder yet.</div>';

  const dlcRows = dlcs.length
    ? dlcs.map((x) => `<div class="pack-row">
        <div class="pack-main"><div class="pack-name">${esc(x.name)}</div><div class="pack-meta">${x.version ? `Multiplayer Update ${x.version}` : 'DLC content'}</div></div>
        <span class="tag ok">Ready</span>
      </div>`).join('')
    : '<div class="admin-empty" style="padding:12px">No DLC or multiplayer updates installed yet.</div>';

  const html = `
    <div class="ds-page-head">
      <div>
        <h1>Game &amp; files</h1>
        <p>Point every dedicated server at one game folder and fill it from your game disc, map packs and DLC. Server settings, admins and saved ranks stay separate for each server instance.</p>
      </div>
      <div class="ds-head-actions">
        <button class="btn" data-open="game">Open game folder</button>
        <button class="btn" data-refresh-game>Refresh</button>
      </div>
    </div>
    <div class="ds-body">
      ${anyRunning ? `<div class="alert warn" style="margin:0 0 14px">${running.length === 1 ? esc(running[0].label) : `${running.length} servers`} still running. Stop ${running.length === 1 ? 'it' : 'them'} before changing the game folder, map packs or disc contents.</div>` : ''}
      <div class="game-grid">
        <div class="ds-col">
          <div class="card">
            <div class="card-head"><h3>Game folder</h3><span class="tag ${S.gameFolderCustom ? 'warn' : ''}">${S.gameFolderCustom ? 'Custom folder' : 'Default folder'}</span></div>
            <div class="game-path" title="${esc(S.gameFolder)}">${esc(S.gameFolder || '(not set)')}</div>
            <div class="ds-diag">${folderTags}</div>
            <div class="ds-inline-note">All server instances use this folder. It should contain app\\bfbc2_recomp.exe, files, dlc, title-update and maps. Keep it on a local drive; the launcher's own data stays portable in its data folder.</div>
            <div class="row-btns">
              <button class="btn" data-game-pick="gameFolder" ${ins.running ? 'disabled' : ''}>Choose folder...</button>
              <button class="btn" data-game-reset-folder ${(!S.gameFolderCustom || lockGame) ? 'disabled' : ''}>Use default</button>
            </div>
            ${S.gameFolderCustom ? `<div class="ds-inline-note">Default folder: ${esc(S.defaultGameFolder)}</div>` : ''}
          </div>

          <div class="card">
            <div class="card-head"><h3>Game disc / files</h3><span class="tag ${d.gameFilesExists ? 'ok' : ''}">${d.gameFilesExists ? 'Files present' : 'Needed'}</span></div>
            <div class="ds-inline-note" style="margin-top:0">Choose the Bad Company 2 disc image (.iso) or an unpacked disc folder that has default.xex. The disc is checked first, then its game files are copied into the <b>files</b> subfolder of the game folder.</div>
            <div class="setup-source${iso ? '' : ' empty'}">${iso ? esc(iso) : 'No disc image or disc folder chosen yet.'}</div>
            <div class="row-btns">
              <button class="btn" data-game-pick="isoFile" ${ins.running ? 'disabled' : ''}>Choose disc image...</button>
              <button class="btn" data-game-pick="isoFolder" ${ins.running ? 'disabled' : ''}>Choose disc folder...</button>
              <button class="btn primary" data-game-install="iso" ${(lockGame || !iso || !chk || !chk.ok) ? 'disabled' : ''}>${d.gameFilesExists ? 'Unpack disc again' : 'Unpack disc'}</button>
            </div>
            ${checkHtml}
            ${!d.gameFilesExists ? '<div class="ds-inline-note">This is the first step on a fresh server: without the disc files there are no base maps to host.</div>' : ''}
          </div>

          <div class="card">
            <div class="card-head"><h3>Map packs</h3><span class="muted small">${packs.length} installed · ${packs.filter((p) => p.enabled).length} enabled</span></div>
            <div class="ds-inline-note" style="margin-top:0">Map packs add Battlefield 3, Bad Company 1, 1943 or Vietnam maps and weapons. Choose an unpacked pack folder (with levels/ or dist/xenon/levels/) or an archive (.zip, .7z, .rar). Packs can be switched off without deleting them; installing the same pack again replaces it.</div>
            <div class="pack-list">${packRows}</div>
            <div class="setup-source${S.setup.packSource ? '' : ' empty'}">${S.setup.packSource ? esc(S.setup.packSource) : 'No map pack source chosen.'}</div>
            <div class="row-btns">
              <button class="btn" data-game-pick="packFolder" ${ins.running ? 'disabled' : ''}>Choose pack folder...</button>
              <button class="btn" data-game-pick="packFile" ${ins.running ? 'disabled' : ''}>Choose pack archive...</button>
              <button class="btn primary" data-game-install="maps" ${(lockGame || !S.setup.packSource) ? 'disabled' : ''}>Install map pack</button>
            </div>
            ${d.complete === false ? '<div class="ds-inline-note ds-bad-text">Custom map packs need Multiplayer Update 3 and Title Update 6 installed before their maps can be hosted.</div>' : ''}
          </div>
        </div>

        <div class="ds-col">
          ${renderInstallTaskCard()}

          <div class="card">
            <div class="card-head"><h3>DLC &amp; title updates</h3><span class="tag ${d.complete ? 'ok' : 'warn'}">${d.complete ? 'Update 3 + TU6 ready' : 'Setup needed'}</span></div>
            <div class="ds-inline-note" style="margin-top:0">Multiplayer Update 3 adds the DLC maps; Title Update 6 is the game_03.xex update in title-update. Choose an unpacked DLC/TU folder (with package.mft), an archive, or an Xbox 360 STFS package file. Raw STFS files need Python 3 on PATH; archives are unpacked with 7-Zip or Windows tar.</div>
            <div class="ds-diag">
              <span class="tag ${d.update3 ? 'ok' : 'bad'}">Update 3 ${d.update3 ? 'found' : 'missing'}</span>
              <span class="tag ${d.titleUpdate ? 'ok' : 'bad'}">Title Update 6 ${d.titleUpdate ? 'found' : 'missing'}</span>
            </div>
            <div class="pack-list">${dlcRows}</div>
            <div class="setup-source${S.setup.contentSource ? '' : ' empty'}">${S.setup.contentSource ? esc(S.setup.contentSource) : 'No DLC or update source chosen.'}</div>
            <div class="row-btns">
              <button class="btn" data-game-pick="contentFolder" ${ins.running ? 'disabled' : ''}>Choose DLC/TU folder...</button>
              <button class="btn" data-game-pick="contentFile" ${ins.running ? 'disabled' : ''}>Choose archive or package...</button>
              <button class="btn primary" data-game-install="content" ${(lockGame || !S.setup.contentSource) ? 'disabled' : ''}>Install DLC / update</button>
            </div>
            <div class="ds-inline-note">A title update is recognized by game_03.xex with entry 83201AC8; DLC folders are recognized by package.mft without default.xex.</div>
          </div>

          <div class="card">
            <div class="card-head"><h3>What is ready to host</h3></div>
            <div class="game-ready">
              <div><span>Base game files</span><b class="${d.gameFilesExists ? 'ok' : 'bad'}">${d.gameFilesExists ? 'Ready' : 'Missing'}</b></div>
              <div><span>Multiplayer Update 3</span><b class="${d.update3 ? 'ok' : 'bad'}">${d.update3 ? 'Ready' : 'Missing'}</b></div>
              <div><span>Title Update 6</span><b class="${d.titleUpdate ? 'ok' : 'bad'}">${d.titleUpdate ? 'Ready' : 'Missing'}</b></div>
              <div><span>Installed DLC</span><b>${dlcs.length || 'None'}</b></div>
              <div><span>Map packs enabled</span><b>${packs.filter((p) => p.enabled).length} of ${packs.length}</b></div>
              <div><span>Maps available for rotation</span><b class="${S.levels.length ? 'ok' : 'bad'}">${S.levels.length}</b></div>
            </div>
            <div class="ds-inline-note">After adding files, use Refresh maps on the Host page if its rotation list looks out of date. Each server keeps its own rotation and can host any available map.</div>
          </div>
        </div>
      </div>
    </div>`;
  withFocus(() => { host.innerHTML = html; });
  if (main) main.scrollTop = top;
}

async function pollInstall() {
  if (S.installPolling || !S.id) return;
  S.installPolling = true;
  try {
    const prev = S.install || {};
    const was = !!prev.running;
    const st = await window.ds.gameInstallStatus();
    if (!st) return;
    S.install = st;
    if (was && !st.running) {
      if (st.error) {
        if (st.error !== 'Cancelled.') toast(st.error, 'error');
        if (S.page === 'game') renderGamePage();
      } else {
        toast(installResultText(st) || 'Game files updated.', 'ok');
        await refreshInfo({ render: false });
        renderPage();
      }
      return;
    }
    if (S.page === 'game') {
      if (!updateInstallCard(st)) renderGamePage();
    }
  } catch {} finally {
    S.installPolling = false;
  }
}

async function gamePick(what) {
  let opts;
  if (what === 'gameFolder') {
    opts = { kind: 'folder', title: 'Choose the Bad Company 2 game folder', defaultPath: S.gameFolder };
  } else if (what === 'isoFile') {
    opts = { kind: 'file', title: 'Choose the Bad Company 2 disc image', filters: [{ name: 'Xbox 360 disc image (.iso)', extensions: ['iso'] }, { name: 'All files', extensions: ['*'] }], defaultPath: S.gameFolder };
  } else if (what === 'isoFolder') {
    opts = { kind: 'folder', title: 'Choose the unpacked Bad Company 2 disc folder', defaultPath: S.gameFolder };
  } else if (what === 'packFolder') {
    opts = { kind: 'folder', title: 'Choose a map pack folder', defaultPath: S.gameFolder };
  } else if (what === 'packFile') {
    opts = { kind: 'file', title: 'Choose a map pack archive', filters: [{ name: 'Archives (.zip, .7z, .rar, .tar)', extensions: ['zip', '7z', 'rar', 'tar', 'tgz', 'gz', 'xz', 'bz2'] }, { name: 'All files', extensions: ['*'] }] };
  } else if (what === 'contentFolder') {
    opts = { kind: 'folder', title: 'Choose a DLC or title update folder', defaultPath: S.gameFolder };
  } else if (what === 'contentFile') {
    opts = { kind: 'file', title: 'Choose a DLC/title update archive or Xbox 360 package', filters: [{ name: 'Packages and archives', extensions: ['zip', '7z', 'rar', 'tar', 'tgz', 'gz', 'xz', 'bz2', 'bin', 'pkg', 'xcp', 'data'] }, { name: 'All files', extensions: ['*'] }] };
  } else return;
  let p = '';
  try {
    p = await window.ds.pick(opts);
  } catch (e) {
    toast(e.message, 'error');
    return;
  }
  if (!p) return;
  if (what === 'gameFolder') {
    try {
      const norm = (x) => String(x || '').replace(/[\\/]+$/, '').toLowerCase();
      await window.ds.setGameFolder(norm(p) === norm(S.defaultGameFolder) ? '' : p);
      toast('Game folder saved.', 'ok');
      await refreshInfo();
    } catch (e) {
      toast(e.message, 'error');
    }
    return;
  }
  if (what === 'isoFile' || what === 'isoFolder') {
    S.setup.isoSource = p;
    S.setup.isoInfo = null;
    renderGamePage();
    try {
      const chk = await window.ds.gameCheckSource(p);
      if (S.setup.isoSource === p) {
        S.setup.isoInfo = chk;
        renderGamePage();
      }
    } catch (e) {
      if (S.setup.isoSource === p) {
        S.setup.isoInfo = { ok: false, error: e.message };
        renderGamePage();
      }
    }
    return;
  }
  if (what === 'packFolder' || what === 'packFile') {
    S.setup.packSource = p;
    renderGamePage();
    return;
  }
  if (what === 'contentFolder' || what === 'contentFile') {
    S.setup.contentSource = p;
    renderGamePage();
  }
}

async function startGameInstall(kind) {
  const src = kind === 'iso' ? S.setup.isoSource : kind === 'maps' ? S.setup.packSource : S.setup.contentSource;
  if (!src) return;
  if (kind === 'iso' && !(S.setup.isoInfo && S.setup.isoInfo.ok)) {
    toast('Choose and check a valid game disc first.', 'error');
    return;
  }
  try {
    await window.ds.gameInstall(kind, src);
    S.install = { running: true, kind, progress: null, text: 'Starting...', error: '', done: false, result: null, startedAt: Date.now() };
    renderGamePage();
    pollInstall();
  } catch (e) {
    toast(e.message, 'error');
  }
}

async function cancelGameInstall() {
  try {
    await window.ds.gameInstallCancel();
    pollInstall();
  } catch (e) {
    toast(e.message, 'error');
  }
}

function applyMapsInfo(m) {
  if (!m) return;
  S.levels = Array.isArray(m.levels) ? m.levels : [];
  S.diagnostics = m.diagnostics || S.diagnostics;
  S.weaponSets = Array.isArray(m.weaponSets) ? m.weaponSets : S.weaponSets;
  clampStart();
}

async function togglePack(folderName, enabled) {
  if (!folderName || S.setup.packBusy) return;
  S.setup.packBusy = folderName;
  renderGamePage();
  try {
    const m = await window.ds.setMapPackEnabled(folderName, enabled);
    applyMapsInfo(m);
    toast(enabled ? 'Map pack enabled.' : 'Map pack switched off.', 'ok');
  } catch (e) {
    toast(e.message, 'error');
  }
  S.setup.packBusy = '';
  renderPage();
}

async function resetGameFolder() {
  try {
    await window.ds.setGameFolder('');
    toast('Using the default game folder.', 'ok');
    await refreshInfo();
  } catch (e) {
    toast(e.message, 'error');
  }
}

// ---- Progression and history ----

async function loadProgression(doRender = true) {
  S.progression.loading = true;
  if (doRender && S.page === 'host' && S.hostTab === 'history') renderHostTab();
  try {
    const res = await window.ds.progressionList();
    S.progression.loaded = true;
    S.progression.players = Array.isArray(res.players) ? res.players : [];
    S.progression.error = res.ok ? '' : (res.error || 'Cannot read progression.txt.');
    S.progression.busy = !!res.busy;
  } catch (e) {
    S.progression.loaded = true;
    S.progression.players = [];
    S.progression.error = e.message;
  }
  S.progression.loading = false;
  if (doRender && S.page === 'host' && S.hostTab === 'history') renderHostTab();
}

async function resetAllPrompt() {
  if (S.running || S.progression.busy) return;
  const ok = await confirmDialog({
    title: 'Reset all player ranks?',
    body: 'This clears every saved player record on the dedicated server. A backup is saved first. To change one player, cancel and open Player history.',
    confirmLabel: 'Reset everyone',
    cancelLabel: 'Cancel',
    danger: true,
  });
  if (!ok) return;
  try {
    const res = await window.ds.progressionReset();
    S.progression.busy = !!res.busy;
    if (res.ok) {
      if (res.plan) applyBackendPlan(res.plan);
      S.progression.players = [];
      S.progression.selected = '';
      S.progression.error = '';
      S.progression.loaded = true;
      S.progression.note = { ok: true, text: res.message || 'Ranks reset.' };
      await loadProgression(false);
    } else {
      S.progression.note = { ok: false, text: res.message || 'Ranks were left alone.' };
      await loadProgression(false);
    }
  } catch (e) {
    S.progression.note = { ok: false, text: e.message };
    toast(e.message, 'error');
  }
  if (S.page === 'host') {
    renderHostTab();
    renderHostLive();
  }
  renderSidebar();
}

async function doProgressionEdit(edit) {
  const selected = S.progression.players.find((p) => p.name === S.progression.selected);
  if (!selected) return;
  if (S.running || S.progression.busy) return;
  const copy = {
    max: { caption: 'Set rank to 50', effect: 'will receive 5,400,000 total XP and all rank unlocks.' },
    reset: { caption: 'Reset to 0 XP', effect: 'will lose earned XP and unlocks but stay on this list.' },
    delete: { caption: 'Delete record', effect: 'will lose the saved rank and XP and leave this list.' },
  }[edit];
  if (!copy) return;
  const ok = await confirmDialog({
    title: `${copy.caption}?`,
    body: `${selected.name} on the dedicated server ${copy.effect} A backup will be saved first.`,
    confirmLabel: copy.caption,
    cancelLabel: 'Cancel',
    danger: edit === 'delete',
  });
  if (!ok) return;
  try {
    const res = await window.ds.progressionEdit({ name: selected.name, xp: selected.xp }, edit);
    S.progression.busy = !!res.busy;
    if (res.ok) {
      S.progression.players = Array.isArray(res.players) ? res.players : [];
      S.progression.loaded = true;
      S.progression.error = '';
      if (edit === 'delete') S.progression.selected = '';
      S.progression.note = { ok: true, text: res.message || '' };
    } else {
      await loadProgression(false);
      S.progression.note = { ok: false, text: res.message || 'Could not change the record.' };
    }
  } catch (e) {
    S.progression.note = { ok: false, text: e.message };
    toast(e.message, 'error');
  }
  if (S.page === 'host') {
    renderHostTab();
    renderHostLive();
  }
}

// ---- Admin page ----

function adminPlan() {
  return S.running && S.server.plan ? S.server.plan : S.plan;
}

function adminMaps() {
  const p = adminPlan();
  return p && Array.isArray(p.maps) ? p.maps : [];
}

function adminChosenName() {
  return String(S.adminUi.player || '').trim();
}

function optimisticValue(key, fallback) {
  const o = S.adminUi.optimistic[key];
  if (o && o.until > Date.now()) return o.value;
  return fallback;
}

function setOptimistic(key, value) {
  S.adminUi.optimistic[key] = { value, until: Date.now() + 5000 };
}

function renderAdmin() {
  const host = $('page-admin');
  if (!host || !S.plan) return;
  const main = $('main');
  const top = main ? main.scrollTop : 0;
  withFocus(() => { host.innerHTML = renderAdminHtml(); });
  if (main) main.scrollTop = top;
}

function renderAdminChosen() {
  const name = adminChosenName();
  if (!name) {
    return `<div class="chosen-line">Chosen player: <span class="ds-muted">none</span></div>
      <div class="lookup-line">Select a player from the match or type a name to look up their admin ID and send player orders.</div>`;
  }
  const nameOk = validAdminName(name);
  let lookupHtml = '';
  let adminBtn = '<button class="btn primary" data-admin-act="grant" disabled title="Look up this player\'s ID first">Grant admin</button>';
  if (!nameOk) {
    lookupHtml = '<div class="lookup-line ds-bad-text">A player name is 1 to 15 characters and cannot contain a pipe character or control characters.</div>';
  } else if (S.adminUi.lookupLoading) {
    lookupHtml = '<div class="lookup-line">Looking up admin ID ...</div>';
  } else if (S.adminUi.lookupFor === name && S.adminUi.lookup) {
    const g = S.adminUi.lookup;
    if (g.approved) {
      lookupHtml = `<div class="lookup-line">Has server admin access. Code ID: <span style="font-family:'Cascadia Mono',Consolas,monospace">${esc(g.id)}</span></div>`;
      adminBtn = '<button class="btn" data-admin-act="revoke">Revoke admin</button>';
    } else if (g.id) {
      lookupHtml = `<div class="lookup-line">Asked for server admin access. Code ID: <span style="font-family:'Cascadia Mono',Consolas,monospace">${esc(g.id)}</span></div>`;
      adminBtn = '<button class="btn primary" data-admin-act="grant">Grant admin</button>';
    } else {
      lookupHtml = '<div class="lookup-line">No admin request from this name.</div>';
    }
  } else {
    lookupHtml = '<div class="lookup-line">Press Look up ID to check for an admin request or saved access.</div>';
  }
  const orderOff = (!S.running || !nameOk) ? 'disabled' : '';
  return `<div class="chosen-line">Chosen player: <b>${esc(name)}</b></div>
    ${lookupHtml}
    <div class="admin-actions">
      ${adminBtn}
      <button class="btn danger" data-admin-act="kick" ${orderOff}>Kick</button>
      <button class="btn danger" data-admin-act="keepout" ${orderOff}>Kick and ban</button>
      <button class="btn" data-admin-act="team" ${orderOff}>Move to other team</button>
      <button class="btn" data-admin-act="respawn" ${orderOff}>Force respawn</button>
    </div>`;
}

function renderAdminHtml() {
  const s = S.server || {};
  const running = !!S.running;
  const p = adminPlan();
  const names = running && Array.isArray(s.names) ? s.names : [];
  const chosen = adminChosenName();
  const admin = S.admin || { saved: [], pending: [] };
  const saved = admin.saved || [];
  const pending = admin.pending || [];
  const maps = adminMaps();
  const count = maps.length;
  let at = 0;
  for (let i = 0; i < maps.length; i++) {
    if (String(maps[i]).toLowerCase() === String(s.map || '').toLowerCase()) { at = i; break; }
  }
  const called = (i) => (count > 0 ? rotationName(maps[((i % count) + count) % count]) : '-');
  const selIdx = count > 0 ? Math.max(0, Math.min(Number(S.adminUi.mapSel) || 0, count - 1)) : 0;

  const stHas = running && Number(s.bots) >= 0;
  const coop = isOnslaught(p);
  const botsVal = optimisticValue('bots', stHas ? Number(s.bots) : Number(p.bots) || 0);
  const skillVal = optimisticValue('skill', stHas ? Number(s.bot_skill) : Number(p.bot_skill) || 0);
  const ticketsVal = optimisticValue('tickets', stHas ? Number(s.tickets) : Number(p.tickets) || 100);
  const lockedVal = optimisticValue('locked', stHas ? (s.locked ? 1 : 0) : 0);
  const C = S.constants || {};
  const maxFill = Number(C.maxFill) || 32;
  const botLabel = (v) => (v === maxFill ? 'Fill all slots' : v ? String(v) : 'No bots');
  const orderOff = running ? '' : 'disabled';

  const roster = names.length
    ? names.map((n) => `<button class="player-chip${n === chosen ? ' on' : ''}" data-player-chip="${esc(n)}">${esc(n)}</button>`).join('')
    : '<div class="admin-empty">No player names have been seen in the server log yet.</div>';

  const savedRows = saved.length
    ? saved.map((r) => `<div class="grant-row">
        <div class="grant-main"><div class="grant-name">${esc(r.name)}</div><div class="grant-id" title="${esc(r.id)}">${esc(r.id)}</div></div>
        <button class="btn small danger" data-grant-action="revoke" data-grant-name="${esc(r.name)}" data-grant-id="${esc(r.id)}">Revoke</button>
      </div>`).join('')
    : '<div class="admin-empty">No saved admins yet.</div>';
  const pendingRows = pending.length
    ? pending.map((r) => {
      const secs = Math.max(0, Math.ceil((Number(r.remainingMs) || 0) / 1000));
      return `<div class="grant-row">
        <div class="grant-main"><div class="grant-name">${esc(r.name)}</div><div class="grant-id" title="${esc(r.id)}">${esc(r.id)}</div></div>
        <span class="grant-wait">Waiting (${secs}s)</span>
        <button class="btn small primary" data-grant-action="grant" data-grant-name="${esc(r.name)}" data-grant-id="${esc(r.id)}">Grant</button>
      </div>`;
    }).join('')
    : '<div class="admin-empty">No fresh admin requests. A request lasts 12 seconds; ask the player to request admin again if needed.</div>';

  let serverControls = '';
  if (!coop) {
    serverControls += `<div class="setting">
      <div><div class="s-label">Bot fill per team</div></div>
      <select class="ds-select" id="admin-bots" data-order-field="bots" ${orderOff}>${numOptions(C.botSteps || [0, 2, 4, 6, 8, 10, 12, 16, 20, 24, 28, 32], botsVal, botLabel)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">Bot skill</div></div>
      <select class="ds-select" id="admin-skill" data-order-field="skill" ${orderOff}>${strOptions((C.skills || ['Easy', 'Normal', 'Hard', 'Expert']).map((name, i) => ({ value: i, label: name })), skillVal)}</select>
    </div>
    <div class="setting">
      <div><div class="s-label">${count && maps[(at + 1) % count].endsWith('SDM') ? 'Kills' : 'Tickets'}, next round</div></div>
      <select class="ds-select" id="admin-tickets" data-order-field="tickets" ${orderOff}>${numOptions(C.ticketSteps || [25, 50, 75, 100, 125, 150, 200, 300, 400, 500, 1000], ticketsVal, (v) => `${v}%`)}</select>
    </div>`;
  } else {
    serverControls += '<div class="ds-inline-note">Onslaught does not use bot fill, bot skill or ticket settings. Change its difficulty and enemy health on the Host page before starting.</div>';
  }
  serverControls += `<div class="setting col">
    <div>
      <div class="s-label">New players</div>
      <div class="s-help">Kept out sends every new player away until you let them in again.</div>
    </div>
    <div class="seg">
      <button data-admin-lock="0" class="${lockedVal === 0 ? 'on accent' : ''}" ${orderOff}>Can join</button>
      <button data-admin-lock="1" class="${lockedVal === 1 ? 'on accent' : ''}" ${orderOff}>Kept out</button>
    </div>
  </div>`;

  const mapRow = count > 0
    ? `<div class="live-map-row">
        <select class="ds-select" id="admin-map-select" data-admin-map-select ${(!running || count <= 1) ? 'disabled' : ''}>
          ${maps.map((id, i) => `<option value="${i}" ${i === selIdx ? 'selected' : ''}>${i + 1}. ${esc(rotationName(id))}</option>`).join('')}
        </select>
        <button class="btn" data-admin-map-act="play" ${orderOff}>Play it now</button>
      </div>`
    : '<div class="ds-inline-note">The rotation has no maps. Choose maps on the Host page.</div>';

  const note = S.adminUi.note;

  return `
    <div class="ds-page-head">
      <div>
        <h1>Admin &amp; players</h1>
        <p>Manage the running match, grant server admin access and edit saved player ranks. Live orders are written to the server's orders file and applied at the next safe moment.</p>
      </div>
      <div class="ds-head-actions">
        <button class="btn" data-open="server">Server folder</button>
        <button class="btn" data-refresh-admin>Refresh</button>
      </div>
    </div>
    <div class="ds-body">
      ${!running ? '<div class="alert warn" style="margin:0 0 14px">The server is stopped. Start it on the Host page to send live orders. Admin grants and player records can still be managed.</div>' : ''}
      <div class="admin-grid">
        <div class="ds-col">
          <div class="card">
            <div class="card-head"><h3>Players in the match</h3><span class="muted small">${names.length} seen${running ? ` · ${Number(s.players) || 0} connected` : ''}</span></div>
            <div class="ds-inline-note">Player names are read from the server log while this launcher is attached. For anyone else, type the exact name to change their admin access or send a player order.</div>
            <div class="roster">${roster}</div>
            <div class="setting col" style="margin-top:10px; border-top:1px solid var(--line); border-bottom:0; padding-bottom:0">
              <label class="s-label" for="admin-player-name">Player name</label>
              <div class="row-btns" style="margin-top:0; width:100%">
                <input class="ds-input" id="admin-player-name" data-admin-name type="text" maxlength="15" placeholder="Exact player name" value="${esc(S.adminUi.player)}" style="flex:1; min-width:0">
                <button class="btn" data-admin-lookup>Look up ID</button>
              </div>
              <div class="ds-inline-note">Names are up to 15 characters. Admin access is saved by the player's ID, not only the name.</div>
            </div>
            <div id="admin-chosen">${renderAdminChosen()}</div>
            <div class="admin-section">
              <h4>Saved admins (${saved.length})</h4>
              ${savedRows}
            </div>
            <div class="admin-section">
              <h4>Pending admin requests (${pending.length})</h4>
              ${pendingRows}
            </div>
          </div>
        </div>
        <div class="ds-col">
          <div class="card live-controls">
            <div class="card-head"><h3>Live server controls</h3><span class="tag ${running ? 'run' : ''}">${running ? 'Orders go to the running server' : 'Server stopped'}</span></div>
            <div class="live-map-current">MAP   /   NOW: <b>${esc(called(at))}</b>   /   NEXT: <b>${esc(called(at + 1))}</b></div>
            <div class="live-map-next">${count ? `Rotation: ${count} map${count === 1 ? '' : 's'}` : 'No maps in the rotation.'}</div>
            <div class="live-map-row">
              <button class="btn" data-admin-map-act="next" ${(!running || count < 1) ? 'disabled' : ''}>Next map</button>
              <button class="btn" data-admin-map-act="restart" ${(!running || count < 1) ? 'disabled' : ''}>Restart this map</button>
            </div>
            <div style="height:8px"></div>
            ${mapRow}
            <div class="ds-section-title" style="margin-top:18px">Server</div>
            ${serverControls}
            <div class="live-order">
              <label for="admin-raw-order">Order line</label>
              <div class="row">
                <input class="ds-input" id="admin-raw-order" data-raw-order type="text" maxlength="60" placeholder="e.g. next, kick Player, lock 1, bots 4" value="${esc(S.adminUi.rawOrder)}">
                <button class="btn" data-raw-order-send ${orderOff}>Send</button>
              </div>
              <div class="ds-inline-note">Allowed orders: next, restart, map N, bots N (0-${maxFill}), skill N (0-3), tickets N (10-1000), lock 0/1, kick Name, keepout Name, team Name, respawn Name.</div>
            </div>
            ${note ? `<div class="admin-action-note ${note.ok ? 'ok' : 'bad'}">${esc(note.text)}</div>` : '<div class="admin-action-note"></div>'}
          </div>
        </div>
      </div>
    </div>`;
}

async function lookupAdmin(name, seq) {
  name = String(name || '').trim();
  if (!validAdminName(name)) return;
  const mySeq = seq != null ? seq : ++S.adminUi.lookupSeq;
  S.adminUi.lookupLoading = true;
  if (S.page === 'admin') {
    const chosen = $('admin-chosen');
    if (chosen) chosen.innerHTML = renderAdminChosen();
  }
  try {
    const r = await window.ds.adminLookup(name);
    if (mySeq === S.adminUi.lookupSeq) {
      S.adminUi.lookup = r && r.id ? r : { name: '', id: '', approved: false };
      S.adminUi.lookupFor = name;
    }
  } catch (e) {
    if (mySeq === S.adminUi.lookupSeq) {
      S.adminUi.lookup = { name: '', id: '', approved: false };
      S.adminUi.lookupFor = name;
    }
  } finally {
    if (mySeq === S.adminUi.lookupSeq) S.adminUi.lookupLoading = false;
    if (S.page === 'admin') {
      const chosen = $('admin-chosen');
      if (chosen) chosen.innerHTML = renderAdminChosen();
    }
  }
}

function selectAdminPlayer(name) {
  S.adminUi.player = name;
  S.adminUi.lookup = null;
  S.adminUi.lookupFor = '';
  S.adminUi.note = null;
  const seq = ++S.adminUi.lookupSeq;
  if (validAdminName(String(name).trim())) lookupAdmin(String(name).trim(), seq);
  if (S.page === 'admin') renderAdmin();
}

async function startAdminLookup() {
  const name = adminChosenName();
  S.adminUi.lookup = null;
  S.adminUi.lookupFor = '';
  S.adminUi.lookupLoading = false;
  const seq = ++S.adminUi.lookupSeq;
  if (!validAdminName(name)) {
    if (S.page === 'admin') renderAdmin();
    return;
  }
  S.adminUi.player = name;
  lookupAdmin(name, seq);
  if (S.page === 'admin') renderAdmin();
}

async function sendAdminOrder(line, noteText, optKey) {
  if (!S.running) {
    S.adminUi.note = { ok: false, text: 'The server is not running.' };
    if (optKey) delete S.adminUi.optimistic[optKey];
    if (S.page === 'admin') renderAdmin();
    return false;
  }
  try {
    await window.ds.order(line);
    if (noteText) S.adminUi.note = { ok: true, text: noteText };
    return true;
  } catch (e) {
    if (optKey) delete S.adminUi.optimistic[optKey];
    S.adminUi.note = { ok: false, text: e.message };
    toast(e.message, 'error');
    return false;
  } finally {
    if (S.page === 'admin') renderAdmin();
  }
}

async function doAdminChange(name, id, approved) {
  name = String(name || '').trim();
  id = String(id || '');
  if (!validAdminName(name) || !/^[0-9a-f]{64}$/.test(id)) return;
  const code = id.slice(0, 16);
  const ok = await confirmDialog({
    title: approved ? 'Revoke server admin' : 'Grant server admin',
    body: approved
      ? `Take server admin away from ${name}?`
      : `${name} can then change maps, bots and rules, and kick or ban players. It is saved on this PC with their code (${code}), so they have it again the next time, and nobody else gets it by taking their name.`,
    confirmLabel: approved ? 'Revoke' : 'Grant access',
    cancelLabel: 'Cancel',
    danger: approved,
  });
  if (!ok) return;
  try {
    const list = await window.ds.adminChange({ name, id, approved });
    S.admin = list || S.admin;
    S.adminUi.note = { ok: true, text: approved ? `${name} no longer has admin access.` : `${name} is now a server admin.` };
    const current = adminChosenName();
    if (current) {
      S.adminUi.lookup = null;
      S.adminUi.lookupFor = '';
      const seq = ++S.adminUi.lookupSeq;
      if (validAdminName(current)) lookupAdmin(current, seq);
    }
  } catch (e) {
    S.adminUi.note = { ok: false, text: e.message };
    toast(e.message, 'error');
  }
  if (S.page === 'admin') renderAdmin();
}

async function adminOrderAction(act) {
  const name = adminChosenName();
  if (!validAdminName(name)) {
    S.adminUi.note = { ok: false, text: 'Type a valid player name first.' };
    if (S.page === 'admin') renderAdmin();
    return;
  }
  if (!S.running) {
    S.adminUi.note = { ok: false, text: 'The server is not running.' };
    if (S.page === 'admin') renderAdmin();
    return;
  }
  if (act === 'kick' || act === 'keepout') {
    const ban = act === 'keepout';
    const ok = await confirmDialog({
      title: ban ? 'Kick and ban' : 'Kick',
      body: ban
        ? `${name} leaves the match and cannot come back until your server ends.`
        : `${name} leaves the match, and can join again. A bot is replaced by another one.`,
      confirmLabel: ban ? 'Kick and ban' : 'Kick',
      cancelLabel: 'Cancel',
      danger: true,
    });
    if (!ok) return;
    await sendAdminOrder(`${ban ? 'keepout' : 'kick'} ${name}`, `${name} is sent away.`);
    return;
  }
  if (act === 'team') {
    await sendAdminOrder(`team ${name}`, `${name} changes sides if there is room. Bots stay where they are.`);
    return;
  }
  if (act === 'respawn') {
    await sendAdminOrder(`respawn ${name}`, `${name} has to spawn again.`);
  }
}

async function adminMapAction(act) {
  if (!S.running) {
    S.adminUi.note = { ok: false, text: 'The server is not running.' };
    if (S.page === 'admin') renderAdmin();
    return;
  }
  const maps = adminMaps();
  const count = maps.length;
  if (!count) {
    S.adminUi.note = { ok: false, text: 'The rotation has no maps.' };
    if (S.page === 'admin') renderAdmin();
    return;
  }
  const s = S.server || {};
  let at = 0;
  for (let i = 0; i < count; i++) {
    if (String(maps[i]).toLowerCase() === String(s.map || '').toLowerCase()) { at = i; break; }
  }
  const called = (i) => rotationName(maps[((i % count) + count) % count]);
  let title, order, mapName;
  if (act === 'next') { title = 'Next map'; order = 'next'; mapName = called(at + 1); }
  else if (act === 'restart') { title = 'Restart this map'; order = 'restart'; mapName = called(at); }
  else if (act === 'play') {
    const idx = Math.max(0, Math.min(Number(S.adminUi.mapSel) || 0, count - 1));
    title = 'Play this map'; order = `map ${idx}`; mapName = called(idx);
  } else return;
  const ok = await confirmDialog({
    title,
    body: `The round ends for everybody, and ${mapName} is loaded. A map that was not played yet can need half a minute until its weapons are ready; the round goes on until then.`,
    confirmLabel: 'Load it',
    cancelLabel: 'Cancel',
  });
  if (!ok) return;
  await sendAdminOrder(order, 'The map changes as soon as its weapons are ready.');
}

async function sendRawOrder() {
  const line = String(S.adminUi.rawOrder || '').trim();
  if (!line) return;
  if (!S.running) {
    S.adminUi.note = { ok: false, text: 'The server is not running.' };
    if (S.page === 'admin') renderAdmin();
    return;
  }
  try {
    await window.ds.order(line);
    S.adminUi.note = { ok: true, text: `Order sent: ${line}` };
    S.adminUi.rawOrder = '';
  } catch (e) {
    S.adminUi.note = { ok: false, text: e.message };
    toast(e.message, 'error');
  }
  if (S.page === 'admin') renderAdmin();
}

// ---- Masters page ----

function sanitizeMasterText(text) {
  let out = '';
  for (const ch of String(text == null ? '' : text)) {
    const c = ch.charCodeAt(0);
    if (c > 32 && c < 127 && ch !== '"' && ch !== '|') out += ch;
    if (out.length >= 120) break;
  }
  return out;
}

function masterStatusText(m) {
  if (S.mastersUi.testing[m]) return { text: 'CONNECTING ...', cls: 'asking', title: '' };
  const t = S.mastersUi.tests[m];
  if (!t) return { text: 'NOT TESTED', cls: '', title: '' };
  if (t.link === 'good') return { text: 'CONNECTED', cls: 'good', title: t.text || '' };
  if (t.link === 'other') return { text: 'DOES NOT LIST THIS GAME', cls: 'other', title: t.text || '' };
  return { text: 'NO ANSWER', cls: 'silent', title: t.detail || t.text || '' };
}

function renderMasters() {
  const host = $('page-masters');
  if (!host || !S.plan) return;
  if (!S.masters.includes(S.mastersUi.selected)) {
    const used = S.masters.find((m) => sameMaster(m, S.plan.master));
    S.mastersUi.selected = used || S.masters[0] || '';
  }
  const row = S.masters.find((m) => m === S.mastersUi.selected) || '';
  const used = !!row && sameMaster(row, S.plan.master);
  const noUsed = sameMaster(S.plan.master, S.noMaster);
  const editingOld = S.mastersUi.editingOld || '';
  const tests = S.mastersUi.tests || {};
  const note = S.mastersUi.note;
  const lockUsed = !!S.running;

  const rows = S.masters.map((m) => {
    const st = masterStatusText(m);
    return `<button class="master-row${m === S.mastersUi.selected ? ' on' : ''}${sameMaster(m, S.plan.master) ? ' used' : ''}" data-master-row="${esc(m)}">
      <span class="master-tick">✓</span>
      <span class="master-addr">${esc(m)}</span>
      <span class="master-status ${st.cls}"${st.title ? ` title="${esc(st.title)}"` : ''}>${st.text}</span>
    </button>`;
  }).join('');

  const html = `
    <div class="ds-page-head">
      <div>
        <h1>Master servers</h1>
        <p>A master server lists the matches that players host. The one with the tick lists yours and fills the server browser. PS Restored's own servers are not part of it.</p>
      </div>
      <div class="ds-head-actions">
        <button class="btn" data-master-test-all ${S.masters.length ? '' : 'disabled'}>Test all</button>
      </div>
    </div>
    <div class="ds-body">
      <div class="masters-grid">
        <div class="ds-col">
          <div class="card">
            <div class="card-head">
              <h3>Saved master servers</h3>
              <div class="card-tools">
                <button class="btn small" data-master-test-selected ${row ? '' : 'disabled'}>Test selected</button>
              </div>
            </div>
            <div class="master-list">
              ${rows || '<div class="admin-empty" style="padding:14px">No master server is kept. Add one at the right: its IP address or domain name, with :port behind it.</div>'}
            </div>
            ${S.masters.length ? '<div class="ds-inline-note">The usual address is 127.0.0.1:27787 for a master server on this PC. Status checks send a small list request to each master server.</div>' : ''}
          </div>
        </div>
        <div class="ds-col">
          <div class="card master-form">
            <div class="card-head"><h3>${editingOld ? 'Change master server' : 'Add a master server'}</h3></div>
            <div class="setting col">
              <label class="s-label" for="master-address-input">Address</label>
              <input class="ds-input" id="master-address-input" data-master-input type="text" maxlength="120" placeholder="${esc(editingOld ? `Change ${editingOld}` : 'Add a master server (IP or domain, :port)')}" value="${esc(S.mastersUi.text)}">
              <div class="ds-inline-note">IP address or domain name, with :port behind it when it is not the default.</div>
            </div>
            <div class="master-form-actions">
              <button class="btn primary" id="master-save-btn" data-master-save ${(!S.mastersUi.text || S.mastersUi.busy) ? 'disabled' : ''}>${editingOld ? 'Save' : 'Add'}</button>
              ${editingOld ? '<button class="btn" data-master-leave>Leave it</button>' : ''}
            </div>
            <div class="ds-section-title" style="margin-top:20px">The chosen one</div>
            <div class="ds-value" style="font-family:'Cascadia Mono',Consolas,monospace; font-size:13px; word-break:break-all">${row ? esc(row) : 'None'}</div>
            <div class="master-actions">
              <button class="btn" data-master-use ${(!row || used || lockUsed) ? 'disabled' : ''}>${used ? 'This one is used' : 'Use this one'}</button>
              <button class="btn" data-master-edit ${(!row || (lockUsed && used)) ? 'disabled' : ''}>Edit</button>
              <button class="btn danger" data-master-delete ${(!row || (lockUsed && used)) ? 'disabled' : ''}>Delete</button>
            </div>
            <div class="master-actions" style="margin-top:8px">
              <button class="btn" data-master-none ${(noUsed || lockUsed) ? 'disabled' : ''}>${noUsed ? 'No master server is used' : 'Use none'}</button>
            </div>
            ${lockUsed ? '<div class="ds-inline-note">Stop the server before changing which master server is used. The list itself can still be edited.</div>' : ''}
            <div class="master-help">A master server lists the matches that players host. The one with the tick lists yours and fills the server browser. PS Restored's own servers are not part of it.</div>
            ${note ? `<div class="master-note ${note.ok ? 'ok' : 'bad'}">${esc(note.text)}</div>` : ''}
          </div>
        </div>
      </div>
    </div>`;

  const main = $('main');
  const top = main ? main.scrollTop : 0;
  withFocus(() => { host.innerHTML = html; });
  if (main) main.scrollTop = top;
}

async function masterSave() {
  const text = sanitizeMasterText(S.mastersUi.text);
  const old = S.mastersUi.editingOld || '';
  if (!text) return;
  S.mastersUi.busy = true;
  renderMasters();
  try {
    cancelPendingSave();
    const r = await window.ds.masterSave({ text, old });
    S.masters = Array.isArray(r.masters) ? r.masters : S.masters;
    applyBackendPlan(r.plan);
    S.mastersUi.editingOld = null;
    S.mastersUi.text = '';
    S.mastersUi.selected = text;
    delete S.mastersUi.tests[text];
    delete S.mastersUi.tests[old];
    S.mastersUi.note = { ok: true, text: `${text} is saved.` };
  } catch (e) {
    S.mastersUi.note = { ok: false, text: e.message };
  }
  S.mastersUi.busy = false;
  renderMasters();
  renderSidebar();
}

async function masterUse(value) {
  try {
    cancelPendingSave();
    const r = await window.ds.masterUse(value);
    S.masters = Array.isArray(r.masters) ? r.masters : S.masters;
    applyBackendPlan(r.plan);
    S.mastersUi.note = { ok: true, text: value === S.noMaster ? 'No master server is used.' : `${value} is used now.` };
  } catch (e) {
    S.mastersUi.note = { ok: false, text: e.message };
  }
  renderMasters();
  renderSidebar();
}

async function masterDelete(row) {
  if (!row) return;
  const ok = await confirmDialog({
    title: 'Delete this master server?',
    body: `${row} is taken off your list.`,
    confirmLabel: 'Delete',
    cancelLabel: 'Keep it',
    danger: true,
  });
  if (!ok) return;
  try {
    cancelPendingSave();
    const r = await window.ds.masterDelete(row);
    S.masters = Array.isArray(r.masters) ? r.masters : [];
    applyBackendPlan(r.plan);
    if (S.mastersUi.editingOld && sameMaster(S.mastersUi.editingOld, row)) {
      S.mastersUi.editingOld = null;
      S.mastersUi.text = '';
    }
    if (!S.masters.includes(S.mastersUi.selected)) {
      S.mastersUi.selected = S.masters.find((m) => sameMaster(m, S.plan.master)) || S.masters[0] || '';
    }
    delete S.mastersUi.tests[row];
    S.mastersUi.note = { ok: true, text: `${row} is taken off your list.` };
  } catch (e) {
    S.mastersUi.note = { ok: false, text: e.message };
  }
  renderMasters();
  renderSidebar();
}

async function masterTestList(list) {
  const targets = (Array.isArray(list) ? list : [list]).filter(Boolean);
  if (!targets.length) return;
  for (const m of targets) S.mastersUi.testing[m] = true;
  if (S.page === 'masters') renderMasters();
  await Promise.all(targets.map(async (m) => {
    try {
      const r = await window.ds.masterTest(m);
      S.mastersUi.tests[m] = r;
    } catch (e) {
      S.mastersUi.tests[m] = { link: 'silent', text: 'No answer', detail: e.message };
    } finally {
      delete S.mastersUi.testing[m];
    }
    if (S.page === 'masters') renderMasters();
    else if (S.page === 'host' && S.hostTab === 'rules') renderHostTab();
  }));
}

function maybeAutoTestMasters() {
  if (!S.masters.length) return;
  if (Date.now() - (S.mastersUi.lastAuto || 0) < 15000) return;
  if (Object.keys(S.mastersUi.testing || {}).length) return;
  S.mastersUi.lastAuto = Date.now();
  masterTestList(S.masters);
}

// ---- Pages ----

function setPage(page) {
  if (!['host', 'admin', 'masters', 'game'].includes(page)) return;
  const prev = S.page;
  S.page = page;
  if (prev === 'host' && page !== 'host') flushSave();
  renderPage();
  if (page === 'masters') maybeAutoTestMasters();
  if (page === 'game') pollInstall();
}

function renderPage() {
  $$('.nav-item[data-page]').forEach((b) => b.classList.toggle('on', b.dataset.page === S.page));
  for (const p of ['host', 'admin', 'masters', 'game']) {
    const el = $(`page-${p}`);
    if (el) el.classList.toggle('hidden', S.page !== p);
  }
  if (S.page === 'host') renderHost();
  else if (S.page === 'admin') renderAdmin();
  else if (S.page === 'masters') renderMasters();
  else renderGamePage();
  renderSidebar();
}

// ---- Event wiring ----

function setPlanField(field, raw) {
  if (S.running || !S.plan) return;
  let v;
  if (NUM_FIELDS.has(field)) {
    v = Number(raw);
    if (!Number.isFinite(v)) return;
  } else {
    v = String(raw == null ? '' : raw);
  }
  S.plan[field] = v;
  clampStart();
  scheduleSave();
  renderHostTab();
  renderHostLive();
  renderSidebar();
}

async function refreshMaps() {
  try {
    const m = await window.ds.refreshMaps();
    applyMapsInfo(m);
    if (S.page === 'host') renderHost();
    else if (S.page === 'game') renderGamePage();
    renderSidebar();
  } catch (e) {
    toast(e.message, 'error');
  }
}

function wireEvents() {
  document.addEventListener('click', async (ev) => {
    if (ev.target.closest('select')) return;
    const el = ev.target.closest('button, [data-map-id], [data-master-row], [data-player-chip], [data-hist-player], [data-htab], [data-goto-masters]');
    if (!el) return;
    if (el.disabled) return;

    if (el.dataset.win) { window.ds.win(el.dataset.win); return; }
    if (el.dataset.open) { window.ds.open(el.dataset.open).catch((e) => toast(e.message, 'error')); return; }
    if (el.dataset.page) { setPage(el.dataset.page); return; }

    if (el.dataset.serverId) { selectServer(el.dataset.serverId); return; }
    if (el.dataset.serverNew !== undefined) { createServer(); return; }
    if (el.dataset.serverDuplicate !== undefined) { duplicateCurrent(); return; }
    if (el.dataset.serverRename !== undefined) { renameCurrent(); return; }
    if (el.dataset.serverDelete !== undefined) { deleteCurrent(); return; }
    if (el.dataset.startAll !== undefined) { startAllServers(); return; }
    if (el.dataset.stopAll !== undefined) { stopAllServers(); return; }
    if (el.dataset.core !== undefined) { toggleCore(Number(el.dataset.core)); return; }
    if (el.dataset.coreClear !== undefined) { clearCores(); return; }
    if (el.dataset.memoryPreset !== undefined) { setMemoryPreset(el.dataset.memoryPreset); return; }

    if (el.dataset.gotoGame !== undefined) {
      await flushSave();
      setPage('game');
      return;
    }
    if (el.dataset.gamePick) { gamePick(el.dataset.gamePick); return; }
    if (el.dataset.gameInstall) { startGameInstall(el.dataset.gameInstall); return; }
    if (el.dataset.gameCancel !== undefined) { cancelGameInstall(); return; }
    if (el.dataset.gameResetFolder !== undefined) { resetGameFolder(); return; }
    if (el.dataset.packToggle) { togglePack(el.dataset.packToggle, el.dataset.packEnable === '1'); return; }
    if (el.dataset.refreshGame !== undefined) { refreshInfo(); return; }

    if (el.dataset.htab) {
      const tab = el.dataset.htab;
      S.hostTab = tab;
      if (tab === 'history') {
        S.progression.search = '';
        S.progression.selected = '';
        S.progression.note = null;
        loadProgression(true);
      }
      renderHost();
      return;
    }
    if (el.dataset.gotoMasters !== undefined) {
      await flushSave();
      setPage('masters');
      return;
    }
    if (el.dataset.setPlan !== undefined && el.dataset.value !== undefined) {
      setPlanField(el.dataset.setPlan, el.dataset.value);
      return;
    }
    if (el.dataset.refreshMaps !== undefined) { refreshMaps(); return; }
    if (el.dataset.mapId) { toggleMap(el.dataset.mapId); return; }
    if (el.dataset.startServer !== undefined) { startServer(); return; }
    if (el.dataset.stopServer !== undefined) { stopServer(); return; }
    if (el.dataset.clearLog !== undefined) {
      S.logs = [];
      const pre = $('server-console');
      if (pre) pre.textContent = 'No server output yet.';
      return;
    }

    if (el.dataset.profResetAll !== undefined) { resetAllPrompt(); return; }
    if (el.dataset.profAct) { doProgressionEdit(el.dataset.profAct); return; }
    if (el.dataset.histRefresh !== undefined) { S.progression.note = null; loadProgression(true); return; }
    if (el.dataset.histPlayer !== undefined) {
      S.progression.selected = el.dataset.histPlayer;
      S.progression.note = null;
      renderHostTab();
      return;
    }

    if (el.dataset.playerChip !== undefined) { selectAdminPlayer(el.dataset.playerChip); return; }
    if (el.dataset.adminLookup !== undefined) { startAdminLookup(); return; }
    if (el.dataset.refreshAdmin !== undefined) { pollStatus(); return; }
    if (el.dataset.grantAction && el.dataset.grantName) {
      doAdminChange(el.dataset.grantName, el.dataset.grantId, el.dataset.grantAction === 'revoke');
      return;
    }
    if (el.dataset.adminAct) {
      const act = el.dataset.adminAct;
      if (act === 'grant' || act === 'revoke') {
        const name = adminChosenName();
        const g = S.adminUi.lookup;
        if (g && S.adminUi.lookupFor === name && g.id) {
          doAdminChange(name, g.id, act === 'revoke');
        }
      } else {
        adminOrderAction(act);
      }
      return;
    }
    if (el.dataset.adminMapAct) { adminMapAction(el.dataset.adminMapAct); return; }
    if (el.dataset.adminLock !== undefined) {
      if (!S.running) return;
      const val = el.dataset.adminLock === '1' ? 1 : 0;
      setOptimistic('locked', val);
      sendAdminOrder(val ? 'lock 1' : 'lock 0', null, 'locked');
      renderAdmin();
      return;
    }
    if (el.dataset.rawOrderSend !== undefined) { sendRawOrder(); return; }

    if (el.dataset.masterRow !== undefined) {
      S.mastersUi.selected = el.dataset.masterRow;
      renderMasters();
      return;
    }
    if (el.dataset.masterSave !== undefined) { masterSave(); return; }
    if (el.dataset.masterLeave !== undefined) {
      S.mastersUi.editingOld = null;
      S.mastersUi.text = '';
      S.mastersUi.note = null;
      renderMasters();
      return;
    }
    if (el.dataset.masterUse !== undefined) {
      const row = S.masters.find((m) => m === S.mastersUi.selected);
      if (row) masterUse(row);
      return;
    }
    if (el.dataset.masterEdit !== undefined) {
      const row = S.masters.find((m) => m === S.mastersUi.selected);
      if (!row) return;
      S.mastersUi.editingOld = row;
      S.mastersUi.text = row;
      S.mastersUi.note = null;
      renderMasters();
      const input = $('master-address-input');
      if (input) { input.focus(); input.select(); }
      return;
    }
    if (el.dataset.masterDelete !== undefined) {
      const row = S.masters.find((m) => m === S.mastersUi.selected);
      if (row) masterDelete(row);
      return;
    }
    if (el.dataset.masterNone !== undefined) { masterUse(S.noMaster); return; }
    if (el.dataset.masterTestSelected !== undefined) {
      const row = S.masters.find((m) => m === S.mastersUi.selected);
      if (row) masterTestList([row]);
      return;
    }
    if (el.dataset.masterTestAll !== undefined) {
      S.mastersUi.lastAuto = Date.now();
      masterTestList(S.masters);
      return;
    }
  });

  document.addEventListener('input', (ev) => {
    const el = ev.target;
    if (!el || !el.dataset) return;

    if (el.dataset.planText) {
      if (S.running) return;
      S.plan[el.dataset.planText] = el.value;
      scheduleSave();
      return;
    }
    if (el.dataset.memoryInput !== undefined) {
      if (S.running) return;
      const clean = String(el.value || '').replace(/\D/g, '').slice(0, 7);
      if (clean !== el.value) el.value = clean;
      const n = clean ? Number(clean) : 0;
      if (n === 0) {
        S.plan.memory_mb = 0;
        scheduleSave();
      } else if (n >= 128 && n <= 1048576) {
        S.plan.memory_mb = n;
        scheduleSave();
      }
      return;
    }
    if (el.dataset.portField) {
      if (S.running) return;
      const which = el.dataset.portField;
      const clean = String(el.value || '').replace(/\D/g, '').slice(0, 5);
      if (clean !== el.value) el.value = clean;
      if (which === 'port') {
        S.portText = clean;
        if (portTextGood(clean)) {
          const n = Number(clean);
          if (S.plan.port !== n) { S.plan.port = n; scheduleSave(); }
        }
      } else if (which === 'beacon') {
        S.beaconText = clean;
        if (portTextGood(clean)) {
          const n = Number(clean);
          if (S.plan.beacon !== n) { S.plan.beacon = n; scheduleSave(); }
        }
      }
      updatePortErrorUi();
      renderHostLive();
      renderSidebar();
      return;
    }
    if (el.dataset.histSearch !== undefined) {
      S.progression.search = el.value;
      S.progression.selected = '';
      S.progression.note = null;
      renderHostTab();
      return;
    }
    if (el.dataset.adminName !== undefined) {
      S.adminUi.player = el.value;
      S.adminUi.lookup = null;
      S.adminUi.lookupFor = '';
      S.adminUi.lookupLoading = false;
      S.adminUi.lookupSeq++;
      const chosen = $('admin-chosen');
      if (chosen) chosen.innerHTML = renderAdminChosen();
      return;
    }
    if (el.dataset.rawOrder !== undefined) {
      S.adminUi.rawOrder = el.value;
      return;
    }
    if (el.dataset.masterInput !== undefined) {
      const v = sanitizeMasterText(el.value);
      if (v !== el.value) el.value = v;
      S.mastersUi.text = v;
      const btn = $('master-save-btn');
      if (btn) btn.disabled = !v || S.mastersUi.busy;
    }
  });

  document.addEventListener('change', async (ev) => {
    const el = ev.target;
    if (!el || !el.dataset) return;

    if (el.dataset.planSelect) { setPlanField(el.dataset.planSelect, el.value); return; }
    if (el.dataset.memoryInput !== undefined) { commitMemoryInput(el); return; }
    if (el.dataset.planText) {
      if (S.running) return;
      S.plan[el.dataset.planText] = el.value;
      flushSaveAndRender();
      return;
    }
    if (el.dataset.portField) {
      if (S.running) return;
      const which = el.dataset.portField;
      const text = which === 'port' ? S.portText : S.beaconText;
      if (portTextGood(text)) {
        const n = Number(text.trim());
        if (which === 'port') { S.plan.port = n; S.portText = String(n); }
        else { S.plan.beacon = n; S.beaconText = String(n); }
        el.value = String(n);
        scheduleSave();
      }
      updatePortErrorUi();
      renderHostLive();
      renderSidebar();
      return;
    }
    if (el.dataset.mapFilter !== undefined) {
      S.mapFilters[el.dataset.mapFilter] = el.value;
      renderMapCardOnly();
      return;
    }
    if (el.dataset.orderField) {
      const field = el.dataset.orderField;
      const val = Number(el.value);
      const line = field === 'bots' ? `bots ${val}` : field === 'skill' ? `skill ${val}` : field === 'tickets' ? `tickets ${val}` : '';
      if (!line) return;
      setOptimistic(field, val);
      sendAdminOrder(line, null, field);
      renderAdmin();
      return;
    }
    if (el.dataset.adminMapSelect !== undefined) {
      S.adminUi.mapSel = Number(el.value) || 0;
      return;
    }
  });

  document.addEventListener('keydown', (ev) => {
    if (ev.key !== 'Enter') return;
    const el = ev.target;
    if (!el || !el.id) return;
    if (el.id === 'admin-player-name') {
      ev.preventDefault();
      startAdminLookup();
    } else if (el.id === 'admin-raw-order') {
      ev.preventDefault();
      sendRawOrder();
    } else if (el.id === 'master-address-input') {
      ev.preventDefault();
      if (S.mastersUi.text && !S.mastersUi.busy) masterSave();
    } else if (el.id === 'plan-name') {
      ev.preventDefault();
      el.blur();
    } else if (el.id === 'plan-memory') {
      ev.preventDefault();
      el.blur();
    }
  });

  window.ds.onWindow(() => {});
  window.ds.onLog((msg) => {
    if (!msg || !Array.isArray(msg.lines)) return;
    if (msg.id && S.id && msg.id !== S.id) return;
    appendConsole(msg.lines);
  });
  window.ds.onServer((ev) => {
    if (!ev) return;
    if (ev.id && S.id && ev.id !== S.id) {
      pollStatus();
      return;
    }
    const snap = ev.server || ev;
    const prev = S.running;
    S.server = snap;
    S.running = !!snap.running;
    const entry = (S.servers || []).find((s) => s.id === S.id);
    if (entry) {
      entry.running = S.running;
      entry.state = snap.state || '';
      entry.map = snap.map || '';
      entry.players = snap.players || 0;
      entry.bots = snap.bots;
      entry.rosterPeople = snap.roster_people || 0;
      entry.rosterBots = snap.roster_bots || 0;
      entry.engineSlots = snap.engine_slots || 0;
      entry.seconds = snap.seconds || 0;
      S.serversSig = serversSignature(S.servers);
    }
    if (prev !== S.running) {
      S.startError = '';
      S.adminUi.optimistic = {};
      if (!S.running) S.progression.busy = false;
      redrawForStateChange();
    } else if (S.page === 'host') {
      renderHostLive();
    } else if (S.page === 'admin') {
      renderAdmin();
    }
    renderSidebar();
  });
}

async function init() {
  wireEvents();
  try {
    const info = await window.ds.info();
    applyInfo(info);
    renderPage();
    maybeAutoTestMasters();
    setInterval(pollStatus, 1000);
  } catch (e) {
    const host = $('page-host');
    if (host) host.innerHTML = `<div class="ds-body"><div class="alert bad">${esc(e.message)}</div></div>`;
  }
}

init();
