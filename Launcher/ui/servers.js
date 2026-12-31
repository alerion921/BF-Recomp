'use strict';
// The Servers tab (the server list and hosting) and the master server preference.

const MP = { bf1943: { ports: 'UDP 1003 and 19430' }, bfbc1: { ports: 'UDP 1503 and 19431' }, bfbc2: { ports: 'UDP 19567 and 19432', listen: true } };
const SV = {}; // game id -> {view, info, list, loading, error, masterError, at, join, form, log}
const LOCK = '<svg viewBox="0 0 24 24"><rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/></svg>';

const sv = (id) => (SV[id] ||= { view: 'browse', info: null, list: null, loading: false, error: null, masterError: null, at: 0, join: null, form: null, log: [] });
const mapName = (id, m) => { const x = ((sv(id).info || {}).maps || []).find(([k]) => k.toLowerCase() === String(m || '').toLowerCase()); return x ? x[1] : (m || '—'); };
const serverKey = (s) => `${s.address}:${s.port}`;

function renderServers(g) {
  const root = $('tab-servers');
  if (!MP[g.id]) {
    if (root.dataset.game !== g.id) {
      root.dataset.game = g.id;
      root.textContent = '';
      root.append(h('div', { class: 'card' }, h('div', { class: 'empty' },
        h('div', { class: 's-label' }, 'No multiplayer yet'),
        h('div', { class: 'muted small', style: 'margin-top:6px' }, `Multiplayer isn't supported by the ${g.tree.replace(/-recomp$/i, '')} recomp yet. Servers will show up here once it is.`))));
    }
    return;
  }
  const v = sv(g.id);
  if (!v.info) {
    if (!v.loadingInfo) {
      v.loadingInfo = true;
      tryDo(() => window.bfr.hostInfo(g.id)).then((info) => {
        v.loadingInfo = false;
        if (!info) return;
        v.info = info;
        v.form = { ...info.form };
        v.log = info.log;
        render();
      });
    }
    return;
  }
  if (root.dataset.game !== g.id) buildServers(root, g);
  updateServers(g);
  if (v.view === 'browse' && !v.list && !v.loading) loadServers(g.id);
}

function buildServers(root, g) {
  const v = sv(g.id);
  root.dataset.game = g.id;
  root.textContent = '';
  const switcher = h('div', { class: 'seg', id: 'sv-view' },
    h('button', { 'data-v': 'browse', onclick: () => { v.view = 'browse'; render(); } }, 'Browse'),
    h('button', { 'data-v': 'host', onclick: () => { v.view = 'host'; render(); } }, 'Host'));
  root.append(h('div', { class: 'sv-top' }, switcher, h('span', { class: 'muted small', id: 'sv-note' })));

  // Browse
  const direct = h('input', { type: 'text', spellcheck: 'false', id: 'sv-direct', placeholder: `Address, e.g. 192.168.1.20 or 85.10.1.2:${v.info.port}` });
  const directJoin = () => {
    const m = /^\s*([\d.]+)(?::(\d+))?\s*$/.exec(direct.value);
    if (!m) { toast('Type an IP address, optionally with :port.', 'error'); return; }
    joinServer(g, { name: m[1], address: m[1], port: m[2] ? Number(m[2]) : v.info.port, map: '' });
  };
  direct.addEventListener('keydown', (e) => { if (e.key === 'Enter') directJoin(); });
  root.append(h('div', { class: 'card', id: 'sv-browse' },
    h('div', { class: 'card-head' }, h('h3', {}, 'Servers'),
      h('div', { class: 'card-tools' }, h('span', { class: 'muted small', id: 'sv-status' }),
        h('button', { class: 'btn small', id: 'sv-refresh', onclick: () => loadServers(g.id) }, 'Refresh'))),
    h('div', { class: 'alert warn hidden', id: 'sv-alert' }),
    h('div', { class: 'sv-table', id: 'sv-list' }),
    h('div', { class: 'sv-cmd', style: 'margin-top:12px' }, direct,
      h('button', { class: 'btn primary', id: 'sv-direct-join', onclick: directJoin }, 'Join by address'))));

  // Host
  const f = v.form;
  const save = () => saveHostForm(g.id);
  const field = (label, help, control) => settingRow(label, help, control);
  const name = h('input', { type: 'text', maxlength: 48, spellcheck: 'false', value: f.name });
  name.addEventListener('input', () => { f.name = name.value; save(); });
  const pw = h('input', { type: 'text', maxlength: 24, spellcheck: 'false', placeholder: 'None', value: f.password });
  pw.addEventListener('input', () => { f.password = pw.value; save(); });
  const apw = h('input', { type: 'text', maxlength: 24, spellcheck: 'false', placeholder: 'None', value: f.adminPassword });
  apw.addEventListener('input', () => { f.adminPassword = apw.value; save(); });
  const bots = h('input', { type: 'range', min: 0, max: 16, step: 1, value: f.bots });
  const botsOut = h('output', {}, String(f.bots));
  bots.addEventListener('input', () => { f.bots = Number(bots.value); botsOut.textContent = bots.value; save(); });
  const pick = (key, opts) => h('div', { class: 'seg', 'data-key': key },
    opts.map(([text, x]) => h('button', { 'data-x': String(x), onclick: () => { f[key] = x; save(); updateServers(g); } }, text)));
  const toggle = (key) => h('button', { class: 'toggle', 'data-key': key, onclick: () => { f[key] = !f[key]; save(); updateServers(g); } });
  const listen = !!MP[g.id].listen;
  const maxP = h('input', { type: 'range', min: 2, max: 64, step: 1, value: f.maxPlayers || 24, id: 'sv-maxp' });
  const maxPOut = h('output', { id: 'sv-maxp-out' }, String(f.maxPlayers || 24));
  maxP.addEventListener('input', () => { f.maxPlayers = Number(maxP.value); maxPOut.textContent = maxP.value; save(); });
  v.mapMode ||= {};
  const mapKey = (m) => String(m || '').toUpperCase().replace(/_?(CQ|GR|SQR|SR|SDM|R)$/, '').replace(/_(16|32|64)$/, '');
  const mapTitle = (label) => String(label || '').replace(/ \([^)]*\)\s*$/, '');
  const mapMode = (label) => { const x = /\(([^)]*)\)\s*$/.exec(String(label || '')); return x ? x[1] : ''; };
  const mapLayout = (m) => { const x = /_(16|32|64)(?:_(?:CQ|GR|SQR|SR|SDM|R))?$/.exec(String(m || '').toUpperCase()); return x ? x[1] + ' players' : ''; };
  const groups = [];
  const byKey = new Map();
  for (const pair of v.info.maps) {
    const key = mapKey(pair[0]);
    let grp = byKey.get(key);
    if (!grp) { grp = { key, title: mapTitle(pair[1]), maps: [] }; byKey.set(key, grp); groups.push(grp); }
    grp.maps.push(pair);
  }
  const activeMap = (grp) => grp.maps.find(([m]) => f.maps.includes(m))?.[0]
    || grp.maps.find(([m]) => m === v.mapMode[grp.key])?.[0] || grp.maps[0][0];
  const maps = h('div', { class: 'sv-maps', id: 'sv-maps' }, groups.map((grp) => {
    let current = activeMap(grp);
    const pick = h('button', { class: 'sv-map', 'data-m': current, 'data-map-key': grp.key, onclick: () => {
      if (listen) {
        f.maps = [current];
        if (/^ONS_/.test(current)) f.maxPlayers = Math.min(f.maxPlayers || 4, 4);
      } else f.maps = f.maps.includes(current) ? f.maps.filter((x) => x !== current) : [...f.maps, current];
      save();
      updateServers(g);
    } }, h('i'), grp.title);
    const mode = h('select', { class: 'sv-map-mode', 'data-map-key': grp.key, 'aria-label': `Game mode for ${grp.title}` },
      grp.maps.map(([m, label]) => {
        const bits = [mapMode(label), mapLayout(m)].filter(Boolean).join(' · ');
        return h('option', { value: m, selected: m === current }, bits || m);
      }));
    mode.addEventListener('change', () => {
      if (v.info && v.info.running) return;
      const id = mode.value;
      current = id;
      pick.dataset.m = id;
      v.mapMode[grp.key] = id;
      if (f.maps.some((m) => mapKey(m) === grp.key)) f.maps = f.maps.map((m) => (mapKey(m) === grp.key ? id : m));
      save();
      updateServers(g);
    });
    return h('span', { class: 'sv-map-group' }, pick, grp.maps.length > 1 ? mode : null);
  }));
  const form = h('fieldset', { class: 'sv-form', id: 'sv-form' },
    field('Server name', null, name),
    h('div', { class: 'setting sv-maps-row' }, h('div', {}, h('div', { class: 's-label' }, listen ? 'Map' : 'Maps'),
      h('div', { class: 's-help' }, listen ? 'The game hosts it from its own window; you play on it. Onslaught is co-op for up to 4.' : 'Played in the order you pick them.')), maps),
    ...(listen ? [field('Max players', 'All players need the updated game. Squad Rush and Squad Deathmatch stay at 16.', h('div', { class: 'slider' }, maxP, maxPOut))] : [
      field('Bots', 'Fill the empty slots. 0 for none.', h('div', { class: 'slider' }, bots, botsOut)),
      field('Tick rate', 'Updates a second. 75 is the default; 30 is the original game\'s.', pick('tickrate', [['30', 30], ['60', 60], ['75', 75], ['100', 100]])),
      field('Weather', null, pick('weather', [['Clear', 'clear'], ['Rain', 'rain']])),
      field('Time of day', null, pick('time', [['Dawn', 'dawn'], ['Day', 'day'], ['Sunset', 'sunset'], ['Night', 'night']])),
      field('Password', 'Players need it to join.', pw),
      field('Admin password', 'Lets players run admin commands in the game.', apw),
      field('Hardcore', 'No HUD help and more damage.', toggle('hardcore'))]),
    field('List on the master server', `Off: a private game, no master server needed. Friends join with your address. On: players on the internet see it; your router must forward ${MP[g.id].ports} to this PC.`, toggle('publish')));
  const startBtn = h('button', { class: 'btn primary', id: 'sv-start', onclick: () => hostToggle(g.id) }, 'Start server');
  const cmd = h('input', { type: 'text', spellcheck: 'false', placeholder: 'Command, e.g. help, map, bots 8, kick #1', id: 'sv-cmd' });
  const sendCmd = () => {
    const line = cmd.value.trim();
    if (!line) return;
    tryDo(async () => { await window.bfr.hostSend(g.id, line); cmd.value = ''; });
  };
  cmd.addEventListener('keydown', (e) => { if (e.key === 'Enter') sendCmd(); });
  root.append(h('div', { id: 'sv-host' },
    h('div', { class: 'grid sv-host-grid' },
      h('div', { class: 'card' }, h('div', { class: 'card-head' }, h('h3', {}, 'Server'), h('span', { class: 'muted small', id: 'sv-form-note' })), form),
      h('div', { class: 'card sv-status-card' },
        h('div', { class: 'card-head' }, h('h3', {}, 'Status'), h('span', { class: 'tag', id: 'sv-state' })),
        h('div', { class: 'list', id: 'sv-facts' }),
        h('div', { class: 'row-btns' }, startBtn),
        h('div', { class: 'alert warn hidden', id: 'sv-host-alert' }),
        h('div', { class: 'card-head', style: 'margin-top:18px' }, h('h3', {}, 'Players'), h('span', { class: 'muted small', id: 'sv-pcount' })),
        h('div', { class: 'list', id: 'sv-players' }))),
    h('div', { class: 'card console-card open' },
      h('div', { class: 'card-head' }, h('h3', {}, 'Server console'),
        h('div', { class: 'card-tools' }, h('button', { class: 'btn small', onclick: () => { v.log = []; drawLog(g.id, true); } }, 'Clear'))),
      h('pre', { class: 'console', id: 'sv-log' }),
      h('div', { class: 'sv-cmd' }, cmd, h('button', { class: 'btn', id: 'sv-send', onclick: sendCmd }, 'Send')))));
  drawLog(g.id, true);
}

function updateServers(g) {
  const v = sv(g.id);
  const info = v.info;
  for (const b of $('sv-view').children) b.classList.toggle('on', b.dataset.v === v.view);
  $('sv-browse').classList.toggle('hidden', v.view !== 'browse');
  $('sv-host').classList.toggle('hidden', v.view !== 'host');
  const master = (S.prefs.master || '').trim();
  $('sv-note').textContent = master ? '' : 'No master server set: only servers on your network are shown.';

  if (v.view === 'browse') drawList(g);

  // Host
  const f = v.form;
  $('sv-form').disabled = info.running;
  $('sv-form-note').textContent = info.running ? 'Stop the server to change these.' : '';
  for (const s of document.querySelectorAll('#sv-form .seg[data-key]')) {
    for (const b of s.children) b.classList.toggle('on', b.dataset.x === String(f[s.dataset.key]));
  }
  for (const t of document.querySelectorAll('#sv-form .toggle[data-key]')) t.classList.toggle('on', !!f[t.dataset.key]);
  const maxP = $('sv-maxp');
  if (maxP) {
    const squad = (f.maps || []).some((map) => /(?:_SDM|SDM|_SQR|_SR|SQR|SR)$/.test(String(map || '')));
    const cap = /^ONS_/.test(f.maps[0] || '') ? 4 : squad ? 16 : 64;
    if ((f.maxPlayers || 24) > cap) f.maxPlayers = cap;
    maxP.max = cap;
    maxP.value = f.maxPlayers || 24;
    $('sv-maxp-out').textContent = String(f.maxPlayers || 24);
  }
  const dj = $('sv-direct-join');
  dj.disabled = !g.status.installed || !!g.running;
  dj.title = !g.status.installed ? `Build ${g.title} to join.` : g.running ? `${g.title} is running already.` : '';
  for (const b of $('sv-maps').querySelectorAll('.sv-map')) {
    const i = f.maps.indexOf(b.dataset.m);
    b.classList.toggle('on', i >= 0);
    b.firstChild.textContent = i >= 0 ? String(i + 1) : '';
  }
  const st = $('sv-state');
  st.className = `tag ${info.running ? 'ok' : ''}`;
  st.textContent = info.running ? 'Running' : 'Stopped';
  const start = $('sv-start');
  start.className = info.running ? 'btn danger' : 'btn primary';
  start.textContent = info.running ? 'Stop server' : 'Start server';
  let why = '';
  if (!g.status.installed) why = `Build ${g.title} first: the server is the game.`;
  else if (!f.maps.length) why = 'Choose at least one map.';
  start.disabled = !info.running && !!why;
  const al = $('sv-host-alert');
  al.classList.toggle('hidden', !why || info.running);
  al.textContent = why;
  const facts = $('sv-facts');
  facts.textContent = '';
  const fact = (label, value) => facts.append(h('div', { class: 'li sv-fact' }, h('span', { class: 'muted' }, label), h('span', {}, value)));
  fact('Map', !info.running ? '—' : info.map ? mapName(g.id, info.map) : 'Loading…');
  fact('Ports', MP[g.id].ports);
  if (MP[g.id].listen && (info.addresses || []).length) fact('Friends join with', info.addresses.map((a) => `${a}:${info.port}`).join(', '));
  fact('Master server', !f.publish ? 'Not listed (private)' : !master ? 'No master server set' : info.listed || (info.running ? 'Waiting…' : 'Listed when running'));
  if (info.running && info.since) fact('Up', upTime(info.since));
  const pl = $('sv-players');
  pl.textContent = '';
  const players = info.running ? info.players : null;
  $('sv-pcount').textContent = players ? `${players.length}${info.bots != null ? ` + ${info.bots} bots` : ''}` : '';
  if (!info.running) pl.append(h('div', { class: 'muted small sv-pempty' }, 'Start the server to see who is on it.'));
  else if (MP[g.id].listen) pl.append(h('div', { class: 'muted small sv-pempty' }, 'See the scoreboard in the game.'));
  else if (!players) pl.append(h('div', { class: 'muted small sv-pempty' }, 'Checking…'));
  else if (!players.length) pl.append(h('div', { class: 'muted small sv-pempty' }, 'Nobody yet.'));
  else {
    for (const p of players) {
      pl.append(h('div', { class: 'li' },
        h('div', { class: 'li-main' }, h('div', { class: 'li-title' }, p.name), h('div', { class: 'li-sub mono' }, `${p.address}:${p.port}`)),
        h('button', { class: 'btn small', onclick: () => hostCommand(g.id, `kick #${p.n}`) }, 'Kick'),
        h('button', { class: 'btn small danger', onclick: () => hostCommand(g.id, `ban #${p.n}`) }, 'Ban')));
    }
  }
  $('sv-cmd').disabled = !info.running || !!MP[g.id].listen;
  $('sv-send').disabled = !info.running || !!MP[g.id].listen;
}

function upTime(since) {
  const m = Math.floor((Date.now() - since) / 60000);
  return m < 1 ? 'Just started' : m < 60 ? `${m} min` : `${Math.floor(m / 60)} h ${m % 60} min`;
}

// ---- Browse ----

async function loadServers(id) {
  const v = sv(id);
  if (v.loading) return;
  v.loading = true;
  if (sel === id) updateBrowseStatus(id);
  try {
    const r = await window.bfr.servers(id);
    v.list = r.servers;
    v.masterError = r.masterError;
    v.error = null;
    v.at = r.at;
  } catch (e) {
    v.error = e.message;
    v.list ||= [];
  }
  v.loading = false;
  if (sel === id && page === 'game' && tab === 'servers') { const g = game(id); if (g) drawList(g); }
}

function updateBrowseStatus(id) {
  const v = sv(id);
  const n = (v.list || []).length;
  $('sv-status').textContent = v.loading ? 'Looking for servers…'
    : v.at ? `${n} server${n === 1 ? '' : 's'} · ${new Date(v.at).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}` : '';
  $('sv-refresh').disabled = v.loading;
}

function drawList(g) {
  const v = sv(g.id);
  updateBrowseStatus(g.id);
  const al = $('sv-alert');
  const msg = v.error || (v.masterError && `Master server: ${v.masterError} Only servers on your network are shown.`);
  al.classList.toggle('hidden', !msg);
  al.textContent = msg || '';
  const list = $('sv-list');
  const focused = list.contains(document.activeElement) ? document.activeElement : null;
  if (focused && focused.tagName === 'INPUT') return; // typing a password: keep it
  list.textContent = '';
  if (!v.list) { list.append(h('div', { class: 'empty' }, 'Looking for servers…')); return; }
  if (!v.list.length) {
    list.append(h('div', { class: 'empty' }, v.loading ? 'Looking for servers…' : 'No servers found. Host one, or refresh in a bit.'));
    return;
  }
  let why = '';
  if (!g.status.installed) why = `Build ${g.title} to join.`;
  else if (g.running) why = `${g.title} is running already.`;
  list.append(h('div', { class: 'sv-row sv-head' },
    h('span', {}, 'Name'), h('span', {}, 'Map'), h('span', { class: 'r' }, 'Players'), h('span', { class: 'r' }, 'Ping'),
    h('span', {}, 'Address'), h('span', {}, 'Country'), h('span')));
  for (const s of v.list) {
    const key = serverKey(s);
    const ping = s.ping == null ? h('span', { class: 'r muted', title: 'No answer to the ping' }, '—')
      : h('span', { class: `r sv-ping ${s.ping < 60 ? 'ok' : s.ping < 130 ? 'warn' : 'bad'}` }, `${s.ping} ms`);
    const geo = s.geo && s.geo.lan ? h('span', {}, h('span', { class: 'chip' }, 'LAN'), ' This network')
      : s.geo && s.geo.code ? h('span', { title: s.geo.country }, h('span', { class: 'chip sv-cc' }, s.geo.code), ' ', s.geo.country)
        : h('span', { class: 'muted' }, '—');
    const full = s.players != null && s.max && s.players >= s.max;
    const join = h('button', {
      class: 'btn small primary', disabled: !!why || full, title: why || (full ? 'The server is full.' : null),
      onclick: () => (s.locked ? (v.join = v.join === key ? null : key, drawList(g)) : joinServer(g, s)),
    }, 'Join');
    list.append(h('div', { class: 'sv-row' },
      h('span', { class: 'sv-name' },
        s.locked ? h('i', { class: 'sv-lock', title: 'Needs a password', html: LOCK }) : null,
        h('b', { title: s.name }, s.name || 'Server'),
        s.hardcore ? h('span', { class: 'tag bad sv-badge' }, 'Hardcore') : null),
      h('span', { class: 'sv-cell' }, mapName(g.id, s.map)),
      h('span', { class: 'r', title: s.bots == null ? '' : `${s.players} human players, ${s.bots} bots` },
        s.players == null ? '—' : `${s.players}/${s.max || 24}${s.bots == null ? '' : ' (' + s.bots + ')'}`),
      ping,
      h('span', { class: 'sv-addr' }, key),
      h('span', { class: 'sv-cell' }, geo),
      h('span', { class: 'r' }, join)));
    if (s.locked && v.join === key && !why) {
      const pw = h('input', { type: 'text', spellcheck: 'false', placeholder: 'Password' });
      const go = () => joinServer(g, s, pw.value);
      pw.addEventListener('keydown', (e) => { if (e.key === 'Enter') go(); if (e.key === 'Escape') { v.join = null; drawList(g); } });
      list.append(h('div', { class: 'sv-join' }, h('span', { class: 'muted small' }, `${s.name} needs a password.`), pw,
        h('button', { class: 'btn small primary', onclick: go }, 'Join'),
        h('button', { class: 'btn small', onclick: () => { v.join = null; drawList(g); } }, 'Cancel')));
      setTimeout(() => pw.focus(), 0);
    }
  }
}

async function joinServer(g, s, password) {
  const ok = await tryDo(() => window.bfr.join(g.id, { address: s.address, port: s.port, map: s.map, max: s.max, password: password || '' }));
  if (!ok) return;
  sv(g.id).join = null;
  toast(`Joining ${s.name}…`, 'ok');
  refresh();
}

// ---- Host ----

const saveTimers = {};
function saveHostForm(id) {
  clearTimeout(saveTimers[id]);
  saveTimers[id] = setTimeout(async () => {
    const p = await tryDo(() => window.bfr.prefs({ host: { ...(S.prefs.host || {}), [id]: sv(id).form } }));
    if (p) S.prefs = p;
  }, 400);
}

async function hostToggle(id) {
  const v = sv(id);
  if (v.info.running) { await tryDo(() => window.bfr.hostStop(id)); return; }
  clearTimeout(saveTimers[id]);
  v.log = [];
  drawLog(id, true);
  const r = await tryDo(() => window.bfr.hostStart(id, v.form));
  if (!r) return;
  delete r.log;
  Object.assign(v.info, r);
  refresh();
}

function hostCommand(id, line) {
  tryDo(() => window.bfr.hostSend(id, line));
}

function drawLog(id, all, fresh = []) {
  if (sel !== id || $('tab-servers').dataset.game !== id) return;
  const pre = $('sv-log');
  const v = sv(id);
  const atEnd = pre.scrollTop + pre.clientHeight >= pre.scrollHeight - 30;
  const lines = all ? v.log : fresh;
  if (all) pre.textContent = '';
  for (const l of lines) {
    const cls = /^\[[EW]|error|failed/i.test(l) ? 'err' : /^(==|> )/.test(l) || /admin> /.test(l) ? 'hi' : null;
    pre.append(cls ? h('span', { class: cls }, l + '\n') : l + '\n');
  }
  while (pre.childNodes.length > 2000) pre.firstChild.remove();
  if (all && !v.log.length) pre.append(h('span', { class: 'muted' }, 'The server\'s output shows up here.\n'));
  if (atEnd || all) pre.scrollTop = pre.scrollHeight;
}

window.bfr.onHost((m) => {
  const v = sv(m.game);
  if (!v.info) return;
  if (m.lines) {
    const empty = !v.log.length;
    v.log.push(...m.lines);
    if (v.log.length > 2000) v.log.splice(0, v.log.length - 2000);
    drawLog(m.game, empty, m.lines);
    return;
  }
  for (const k of ['running', 'map', 'players', 'bots', 'listed', 'since']) if (k in m) v.info[k] = m[k];
  if (sel === m.game && page === 'game' && tab === 'servers') { const g = game(m.game); if (g) updateServers(g); }
});

setInterval(() => {
  if (!S || page !== 'game' || tab !== 'servers' || !MP[sel]) return;
  const v = sv(sel);
  if (v.view === 'browse' && v.info && !v.loading && Date.now() - v.at > 20000) loadServers(sel);
  if (v.view === 'host' && v.info && v.info.running) { const g = game(sel); if (g) updateServers(g); }
}, 5000);

// ---- Preferences: the master server ----

let masterWired = false;
function renderMasterPref() {
  const input = $('pref-master');
  if (document.activeElement !== input) input.value = S.prefs.master || '';
  if (masterWired) return;
  masterWired = true;
  input.addEventListener('change', async () => {
    const p = await tryDo(() => window.bfr.prefs({ master: input.value.trim() }));
    if (!p) return;
    S.prefs = p;
    for (const v of Object.values(SV)) v.at = 0, v.list = null;
    toast('Saved.', 'ok');
  });
  $('pref-master-test').onclick = async () => {
    const b = $('pref-master-test');
    b.disabled = true;
    b.textContent = 'Testing…';
    try { toast(await window.bfr.testMaster(input.value.trim()), 'ok'); } catch (e) { toast(e.message, 'error'); }
    b.disabled = false;
    b.textContent = 'Test';
  };
}
