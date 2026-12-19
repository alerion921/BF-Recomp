'use strict';
const $ = (id) => document.getElementById(id);
const h = (tag, attrs = {}, ...kids) => {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v == null || v === false) continue;
    if (k === 'class') e.className = v;
    else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (k === 'html') e.innerHTML = v;
    else e.setAttribute(k, v === true ? '' : v);
  }
  for (const c of kids.flat()) if (c != null && c !== false) e.append(c.nodeType ? c : document.createTextNode(String(c)));
  return e;
};
const ICON = {
  check: '<svg viewBox="0 0 24 24"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>',
  x: '<svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg>',
  skip: '<svg viewBox="0 0 24 24"><path d="M5 12.5l4.5 4.5L19 7.5"/></svg>',
};
const fmtBytes = (n) => { const u = ['B', 'KB', 'MB', 'GB']; let i = 0; while (n >= 1024 && i < 3) { n /= 1024; i++; } return `${n.toFixed(i ? (n < 10 ? 1 : 0) : 0)} ${u[i]}`; };

let S = null;              // state from the main process
let page = 'game';
let sel = null;            // selected game id
let tab = 'setup';
const picked = {};         // game id -> {file, kind, game, error, warning}
const jobs = {};           // game id | 'tools' -> {steps, sub, progress, detail, log, result}
const settingsCache = {};
let showAdvanced = false;
let settingsShown = null;  // the game whose settings are on screen (re-rendered only on change)

const game = (id = sel) => S.games.find((g) => g.id === id);
const jobFor = (id) => (jobs[id] ||= { steps: {}, sub: {}, progress: null, detail: '', log: [], result: null });

function toast(text, kind = '') {
  const t = h('div', { class: `toast ${kind}` }, text);
  $('toasts').append(t);
  setTimeout(() => t.remove(), kind === 'error' ? 8000 : 4500);
}
async function tryDo(fn) {
  try { return await fn(); } catch (e) { toast(e.message, 'error'); return undefined; }
}

// ---- Status ----

function gameStatus(g) {
  const st = g.status;
  if (S.busy === g.id) return { cls: 'run', text: 'Building…' };
  if (g.running) return { cls: 'ok', text: 'Running' };
  if (!st.source) return { cls: 'bad', text: `${g.tree} missing` };
  if (st.installed) return { cls: 'ok', text: 'Ready to play' };
  const j = jobs[g.id];
  if (j && j.result && j.result.error) return { cls: 'bad', text: 'Build failed' };
  if (st.dataOk || picked[g.id]) return { cls: 'warn', text: 'Not built' };
  return { cls: '', text: 'Needs game files' };
}

// ---- Library ----

function renderLibrary() {
  const lib = $('library');
  lib.textContent = '';
  for (const g of S.games) {
    const s = gameStatus(g);
    lib.append(h('button', { class: `game-item ${page === 'game' && sel === g.id ? 'on' : ''}`, onclick: () => go('game', g.id) },
      h('div', { class: 'thumb', style: `background-image:url(art/${g.id}.jpg)` }),
      h('div', { class: 'gi-text' },
        h('div', { class: 'gi-title' }, g.title.replace(/^Battlefield:\s*/, '')),
        h('div', { class: 'gi-sub' }, h('i', { class: `dot ${s.cls}` }), s.text))));
  }
  for (const b of document.querySelectorAll('.nav-item')) b.classList.toggle('on', page === b.dataset.page);
  const missing = S.tools.filter((t) => !t.installed).length;
  $('tools-dot').className = `dot ${S.busy === 'tools' ? 'run' : missing ? 'warn' : 'ok'}`;
}

function go(p, id) {
  page = p;
  if (id && id !== sel) { sel = id; settingsShown = null; tryDo(() => window.bfr.prefs({ selected: id })); }
  for (const s of document.querySelectorAll('.page')) s.classList.toggle('hidden', s.id !== `page-${p}`);
  render();
  $('main').scrollTop = 0;
}

// ---- Game page ----

function renderGame() {
  const g = game();
  if (!g) return;
  const st = g.status;
  const s = gameStatus(g);
  $('hero-art').style.backgroundImage = `url(art/${g.id}.jpg)`;
  $('hero-title').textContent = g.title;
  $('hero-blurb').textContent = g.blurb;
  const tags = $('hero-tags');
  tags.textContent = '';
  tags.append(h('span', { class: 'tag' }, String(g.year)), h('span', { class: 'tag' }, 'Xbox 360 recomp'),
    h('span', { class: `tag ${s.cls}` }, s.text));

  const busy = S.busy === g.id;
  const otherBusy = S.busy && !busy;
  const pri = $('primary'), sec = $('secondary');
  const uncapped = $('bc2-uncapped');
  uncapped.classList.add('hidden');
  pri.className = 'btn primary big';
  pri.disabled = false;
  sec.classList.add('hidden');
  sec.className = 'btn ghost big hidden';
  let meta = '';
  if (busy) {
    pri.className = 'btn danger big';
    pri.textContent = 'Cancel';
    pri.onclick = () => tryDo(() => window.bfr.cancel());
    meta = 'Building. You can leave the launcher open and come back.';
  } else if (g.running) {
    pri.className = 'btn danger big';
    pri.textContent = 'Stop game';
    pri.onclick = () => tryDo(() => window.bfr.stop(g.id));
  } else if (!st.source) {
    pri.textContent = 'Source missing';
    pri.disabled = true;
    meta = `Put the ${g.tree} folder in ${S.root}.`;
  } else if (st.installed && !picked[g.id]) {
    pri.className = 'btn primary play big';
    pri.textContent = 'Play';
    pri.onclick = () => tryDo(async () => { await window.bfr.play(g.id); toast(`Starting ${g.title}…`, 'ok'); refresh(); });
    sec.classList.remove('hidden');
    sec.textContent = 'Rebuild';
    sec.disabled = !!otherBusy;
    sec.onclick = () => install(g.id);
    if (g.id === 'bfbc2') {
      uncapped.classList.remove('hidden');
      uncapped.disabled = !!otherBusy;
      uncapped.onclick = () => tryDo(async () => {
        await window.bfr.bc2Uncapped();
        toast('DX12 with 1× rendering, V-Sync off and no gameplay FPS cap.', 'ok');
        refresh();
      });
    }
    if (st.builtAt) meta = `Built ${new Date(st.builtAt).toLocaleDateString(undefined, { day: 'numeric', month: 'short', year: 'numeric' })}`;
  } else if (!st.dataOk && !picked[g.id]) {
    pri.textContent = 'Choose game files';
    pri.onclick = () => pick(g.id, 'file');
    meta = g.source.help;
  } else {
    pri.textContent = st.installed ? 'Install & rebuild' : 'Install & build';
    pri.disabled = !!otherBusy || !!(picked[g.id] && picked[g.id].error);
    pri.onclick = () => install(g.id);
    meta = otherBusy ? 'Another build is running.' : 'Downloads the build tools and builds the game on this PC.';
  }
  $('hero-meta').textContent = meta;

  $('tab-btn-dlc').classList.toggle('hidden', !g.dlc);
  if (tab === 'dlc' && !g.dlc) tab = 'setup';
  for (const b of document.querySelectorAll('#tabs button')) b.classList.toggle('on', b.dataset.tab === tab);
  for (const t of ['setup', 'settings', 'folders', 'dlc', 'servers']) $(`tab-${t}`).classList.toggle('hidden', t !== tab);
  if (tab === 'setup') { renderFiles(g); renderSteps(g); renderConsole(g.id, 'console'); }
  if (tab === 'dlc') renderDlc(g);
  if (tab === 'settings' && settingsShown !== g.id) { settingsShown = g.id; renderSettings(g); }
  if (tab === 'folders') renderFolders(g);
  if (tab === 'servers') renderServers(g);
}

function renderFiles(g) {
  const p = picked[g.id];
  const st = g.status;
  $('files-help').textContent = g.source.help;
  const path = $('files-path'), note = $('files-note');
  note.className = 'drop-note';
  note.textContent = '';
  const kinds = { iso: 'Disc image', stfs: 'Xbox 360 package', xex: 'default.xex', folder: 'Unpacked folder' };
  if (p) {
    path.textContent = p.file;
    path.classList.add('set');
    $('files-kind').textContent = kinds[p.kind] || '';
    if (p.error) { note.classList.add('bad'); note.textContent = p.error; }
    else if (p.warning) { note.classList.add('warn'); note.textContent = p.warning; }
    else { note.classList.add('ok'); note.textContent = `Recognised: ${g.title}${p.size ? ` (${fmtBytes(p.size)})` : ''}. Press Install & build.`; }
  } else if (st.data) {
    path.textContent = st.data;
    path.classList.add('set');
    $('files-kind').textContent = 'In use';
    if (st.dataOk) { note.classList.add('ok'); note.textContent = 'These are the game files the game is built from and plays.'; }
    else { note.classList.add('bad'); note.textContent = 'This folder is gone. Choose your game files again.'; }
  } else {
    path.textContent = 'Drop your game file or folder here';
    path.classList.remove('set');
    $('files-kind').textContent = '';
  }
  const busy = !!S.busy;
  $('pick-file').disabled = busy;
  $('pick-folder').disabled = busy;
}

function renderSteps(g) {
  const j = jobFor(g.id);
  const ol = $('steps');
  ol.textContent = '';
  const st = g.status;
  for (const [id, label] of g.steps) {
    let state = j.steps[id] || '';
    if (!state && st.installed && !S.busy) state = 'done';
    const ic = { done: ICON.check, skip: ICON.skip, fail: ICON.x, cancel: '!' }[state];
    const li = h('li', { class: state },
      h('span', { class: 'ic', html: ic || (state === 'run' ? '' : String(g.steps.findIndex((s) => s[0] === id) + 1)) }),
      h('span', { class: 'st-name' }, label),
      h('span', { class: 'st-sub' }, state === 'run' ? (j.sub[id] || '') : state === 'skip' ? 'already done' : ''));
    ol.append(li);
  }
  $('steps-note').textContent = st.installed && !S.busy ? 'Installed' : '';
  renderProgress(j, S.busy === g.id, 'progress', 'progress-detail', 'progress-pct', 'progress-bar');
  const a = $('job-alert');
  a.className = 'alert hidden';
  if (j.result && S.busy !== g.id) {
    if (j.result.error) { a.className = 'alert bad'; a.textContent = j.result.error; }
    else if (j.result.cancelled) { a.className = 'alert warn'; a.textContent = 'Cancelled. Press Install & build to carry on where it stopped.'; }
    else if (j.result.ok) { a.className = 'alert ok'; a.textContent = `${g.title} is built and ready to play.`; }
  }
}

function renderProgress(j, active, box, detail, pct, bar) {
  $(box).classList.toggle('hidden', !active);
  if (!active) return;
  $(detail).textContent = j.detail || 'Working…';
  const v = j.progress;
  const ind = v == null || Number.isNaN(v);
  $(bar).parentElement.classList.toggle('indeterminate', ind);
  $(bar).style.width = ind ? '' : `${Math.round(Math.max(0, Math.min(1, v)) * 100)}%`;
  $(pct).textContent = ind ? '' : `${Math.round(v * 100)}%`;
}

function renderConsole(id, el) {
  const c = $(el);
  const j = jobFor(id);
  const atEnd = c.scrollTop + c.clientHeight >= c.scrollHeight - 8;
  c.textContent = '';
  const frag = document.createDocumentFragment();
  for (const line of j.log.slice(-600)) {
    const cls = /error|failed|FAILED:/i.test(line) ? 'err' : /is ready|ready to play|Installing |Building |Applied /.test(line) ? 'hi' : '';
    frag.append(cls ? h('span', { class: cls }, line + '\n') : line + '\n');
  }
  c.append(frag);
  if (!j.log.length) c.textContent = 'Nothing yet.';
  if (atEnd || S.busy === id) c.scrollTop = c.scrollHeight;
}

// ---- Downloadable content ----

const dlcInfo = {};        // game id -> { packs, canEnable, why } (undefined: not loaded yet)
let dlcLoading = null;

function loadDlc(id) {
  if (dlcLoading === id) return;
  dlcLoading = id;
  window.bfr.dlc(id).then((v) => { dlcInfo[id] = v; }, (e) => { dlcInfo[id] = { packs: [], canEnable: false, why: e.message }; })
    .finally(() => { dlcLoading = null; scheduleRender(); });
}

function renderDlc(g) {
  const info = dlcInfo[g.id];
  if (info === undefined) loadDlc(g.id);
  const key = `dlc:${g.id}`;
  const j = jobFor(key);
  const busy = S.busy === key;
  const blocked = !!S.busy || g.running;
  const list = $('dlc-list');
  list.textContent = '';
  const packs = info ? info.packs : [];
  const on = packs.filter((p) => p.enabled).length;
  $('dlc-note').textContent = !info ? '' : packs.length ? `${packs.length} installed${on ? `, ${on} on` : ''}` : 'None yet';
  $('dlc-tool').textContent = info && info.opener ? `Archives open with ${info.opener}` : '';
  if (info && !packs.length) list.append(h('div', { class: 'dlc-empty' }, 'No downloadable content installed yet. Drop your map packs above.'));
  for (const p of packs) {
    const sub = [p.update != null ? `Update ${p.update}` : null, p.size ? fmtBytes(p.size) : null,
      p.installed ? `added ${new Date(p.installed).toLocaleDateString(undefined, { day: 'numeric', month: 'short', year: 'numeric' })}` : null].filter(Boolean).join(' · ');
    const canToggle = !busy && !g.running && (p.enabled || p.canEnable);
    list.append(h('div', { class: 'li' },
      h('div', { class: 'dlc-badge' }, p.update != null ? `#${p.update}` : 'DLC'),
      h('div', { class: 'li-main' },
        h('div', { class: 'li-title' }, p.name),
        p.about ? h('div', { class: 'li-sub' }, p.about) : null,
        h('div', { class: 'li-sub' }, sub),
        p.maps.length ? h('div', { class: 'dlc-maps' }, p.maps.map((m) => h('span', { class: 'chip' }, m))) : null),
      h('span', { class: `dlc-state ${p.enabled ? 'ok' : ''}` }, p.enabled ? 'On' : 'Off'),
      h('button', { class: `toggle ${p.enabled ? 'on' : ''}`, disabled: !canToggle, title: canToggle ? '' : (p.why || ''),
        onclick: () => tryDo(async () => { await window.bfr.dlcEnable(g.id, p.id, !p.enabled); delete dlcInfo[g.id]; render(); }) }),
      h('button', { class: 'btn small', disabled: busy || g.running,
        onclick: () => { if (confirm(`Remove ${p.name}? Its unpacked files are deleted; your package or archive is not touched.`)) tryDo(async () => { await window.bfr.dlcRemove(g.id, p.id); delete dlcInfo[g.id]; render(); }); } }, 'Remove')));
  }
  renderProgress(j, busy, 'dlc-progress', 'dlc-detail', 'dlc-pct', 'dlc-bar');
  const r = $('dlc-result');
  r.className = 'alert hidden';
  r.textContent = '';
  if (j.result && !busy) {
    const skipped = j.result.skipped || [];
    if (j.result.error) { r.className = 'alert bad'; r.textContent = j.result.error; }
    else if (j.result.ok && skipped.length) {
      r.className = 'alert warn';
      r.append(h('div', {}, `Installed ${j.result.count}. Skipped ${skipped.length}:`), h('ul', { class: 'dlc-skipped' }, skipped.map((s) => h('li', {}, s))));
    }
  }
  const a = $('dlc-alert');
  a.className = 'alert hidden';
  a.textContent = '';
  if (info && info.needsBuild) {
    a.className = 'alert warn dlc-build';
    const installed = g.status && g.status.installed;
    a.append(h('div', {}, `${info.newest} brings its own version of the game's program. Build DLC support to translate it`
      + `${installed ? ' (only the new parts are compiled)' : ' along with the game'}; the pack is switched on when it's done.`),
    h('button', { class: 'btn primary small', disabled: blocked || !(g.status && g.status.dataOk),
      title: g.status && g.status.dataOk ? '' : 'Choose your game files on the Setup tab first.',
      onclick: () => { delete dlcInfo[g.id]; install(g.id); } }, 'Build DLC support'));
  }
  $('dlc-drop').classList.toggle('disabled', blocked);
  for (const b of ['dlc-add-folder', 'dlc-add-file']) $(b).disabled = blocked;
  $('dlc-cancel').classList.toggle('hidden', !busy);
  renderConsole(key, 'dlc-console');
}

async function installDlc(id, sources) {
  if (!sources || !sources.length) return;
  const j = jobFor(`dlc:${id}`);
  j.steps = {}; j.sub = {}; j.progress = null; j.detail = ''; j.log = []; j.result = null;
  if (await tryDo(() => window.bfr.dlcInstall(id, sources))) {
    S.busy = `dlc:${id}`;
    toast(`Looking for downloadable content in ${sources.length === 1 ? sources[0].split(/[\\/]/).pop() : `${sources.length} items`}…`);
    render();
  }
}

async function addDlc(kind) {
  const id = sel;
  const paths = await tryDo(() => window.bfr.dlcPick(id, kind));
  if (paths) installDlc(id, paths);
}
// ---- Settings ----

const BF_GROUPS = [
  ['Display', [
    ['display', 'Display mode', 'Play in a window or fill the screen.', [['Window', 'windowed'], ['Fullscreen', 'fullscreen']]],
    ['window', 'Resolution', 'The size of the game\'s window or screen.', [['480p', '854x480'], ['720p', '1280x720'], ['1080p', '1920x1080'], ['1440p', '2560x1440'], ['4K', '3840x2160']]],
    ['resolution', 'Render scale', 'Draws the 3D scene at a multiple of the console\'s resolution.', [['1×', '1'], ['2×', '2'], ['3×', '3']]],
    ['frameRate', 'Frame rate limit', null, [['60', '60'], ['120', '120'], ['144', '144'], ['Max', '0']]],
    ['aspect', 'Aspect ratio', 'How wide screens are filled.', [['16:9 bars', '0'], ['Stretch', '1'], ['Ultrawide', '2']]],
    ['wideHud', 'Ultrawide HUD', null, [['Edges', '1'], ['Centre 16:9', '0']]],
  ]],
  ['Upscaling', [
    ['upscaling', 'Upscaler', 'FSR and DLSS draw fewer pixels and rebuild a sharp picture. CAS only sharpens.', [['FSR', 'fsr'], ['FSR 3', 'fsr3'], ['DLSS', 'dlss'], ['Auto', 'auto'], ['CAS', 'cas'], ['Off', 'off']]],
    ['upscaleQuality', 'Upscale quality', null, [['Off', 'off'], ['Quality', 'quality'], ['Balanced', 'balanced'], ['Performance', 'performance']]],
    ['frameGen', 'Frame generation', 'FSR 3.1 frame generation.', [['Off', 'off'], ['On', 'on']]],
  ]],
  ['Picture', [
    ['preset', 'Look', 'A colour grade over the whole picture.', [['Stock', 'stock'], ['Enhanced', 'enhanced'], ['Vivid', 'vivid'], ['Toon', 'toon'], ['Noir', 'noir'], ['WW2', 'ww2']]],
    ['shadowDetail', 'Shadow detail', 'Used with any look other than Stock.', [['Low', 'low'], ['Medium', 'medium'], ['High', 'high'], ['Ultra', 'ultra']]],
    ['shadowDistance', 'Shadow distance', null, [['Original', 'original'], ['Medium', 'medium'], ['High', 'high'], ['Very high', 'veryhigh']]],
    ['fov', 'Field of view', null, [['Game', '0'], ['90', '90'], ['95', '95'], ['100', '100'], ['105', '105'], ['110', '110']]],
    ['motionBlur', 'Motion blur', 'Game is its own blur (explosions, low health); Low and High smear the view as it moves.', [['Off', '0'], ['Game', '1'], ['Low', 'low'], ['High', 'high']]],
    ['hdr', 'HDR', 'For HDR screens with HDR turned on in Windows.', 'toggle'],
    ['blood', 'Blood', null, 'toggle'],
  ]],
];
const offOn = [['Off', '0'], ['On', '1']];
const FX_ROWS = [
  ['fx_quality', 'Quality preset', [['Low', 'low'], ['Medium', 'medium'], ['High', 'high'], ['Ultra', 'ultra'], ['Custom', 'custom']], 'low'],
  ['fx_governor', 'Adaptive quality', [['Off', '0'], ['60 FPS', '60'], ['30 FPS', '30']], '0'],
  ['fx_leaves', 'Drifting leaves', [['Off', '0'], ['Few', '0.5'], ['Normal', '1'], ['Many', '1.6']], '0'],
  ['fx_motes', 'Dust motes', [['Off', '0'], ['Few', '0.5'], ['Normal', '1'], ['Many', '1.6']], '0'],
  ['fx_rt', 'Ray-traced shadows', offOn, '0'],
  ['fx_rt_foliage', 'Ray-traced foliage', offOn, '0'],
  ['fx_shadows', 'Screen shadows', [['Off', '0'], ['Low', '0.5'], ['Full', '1']], '0'],
  ['fx_gi', 'Bounce light', [['Off', '0'], ['Low', '0.5'], ['Normal', '1'], ['High', '1.5']], '0'],
  ['fx_ao', 'Ambient occlusion', [['Off', '0'], ['Low', '0.5'], ['Normal', '1'], ['High', '1.5']], '0'],
  ['fx_clouds', 'Clouds', [['Off', '0'], ['Few', '0.3'], ['Normal', '0.45'], ['Many', '0.65']], '0.3'],
  ['fx_cloud_shadows', 'Cloud shadows', [['Off', '0'], ['On', '0.55']], '0'],
  ['fx_density', 'Fog', [['Light', '0.0009'], ['Normal', '0.0018'], ['Thick', '0.0036']], '0.0018'],
  ['fx_shafts', 'Light shafts', [['Off', '0'], ['Normal', '0.6'], ['Strong', '0.9']], '0'],
  ['fx_reflect', 'Sea reflections', offOn, '0'],
  ['fx_gloss', 'Surface reflections', offOn, '0'],
  ['fx_water_foam', 'Water foam', offOn, '0'],
  ['fx_water_refract', 'Water refraction', offOn, '0'],
  ['fx_water_shallow', 'Shallow water', offOn, '0'],
  ['fx_detail', 'Surface detail', [['Off', '0'], ['On', '1'], ['Strong', '1.5']], '0'],
  ['fx_particle_quality', 'Particle quality', [['Game', '0'], ['High', '1']], '0'],
  ['fx_soft_particles', 'Soft particles', offOn, '0'],
  ['fx_explosion_smoke', 'Explosion smoke', offOn, '0'],
  ['fx_flash', 'Muzzle flash light', offOn, '1'],
  ['fx_wind', 'Plant wind', [['Off', '0'], ['Light', '0.2'], ['Normal', '0.4'], ['Strong', '0.8']], '0', ['bf1943']],
];
// The game's own quality presets (pc_settings.cpp kPresets: low, medium, high, ultra).
const FX_PRESETS = {
  rt: ['0', '0', '1', '1'], shadows: ['0', '1', '1', '1'], gi: ['0', '0', '1', '1'], ao: ['0', '0.5', '1', '1'],
  clouds: ['0.3', '0.45', '0.45', '0.45'], cloud_shadows: ['0', '0.55', '0.55', '0.55'], shafts: ['0', '0.6', '0.6', '0.6'],
  reflect: ['0', '1', '1', '1'], gloss: ['0', '0', '1', '1'], water_foam: ['0', '0', '1', '1'],
  water_refract: ['0', '1', '1', '1'], water_shallow: ['0', '1', '1', '1'], detail: ['0', '1', '1', '1.5'],
  particle_quality: ['0', '1', '1', '1'], soft_particles: ['0', '1', '1', '1'], explosion_smoke: ['0', '0', '0', '1'],
  wind: ['0', '0.4', '0.4', '0.4'], motes: ['0', '0', '0', '0.5'], leaves: ['0', '0', '0', '0.5'], rt_foliage: ['0', '0', '0', '1'],
};

const seg = (options, isOn, onPick) => h('div', { class: 'seg' },
  options.map(([text, v]) => h('button', { class: isOn(v) ? 'on' : '', onclick: () => onPick(v) }, text)));
const settingRow = (label, help, control) => h('div', { class: 'setting' },
  h('div', {}, h('div', { class: 's-label' }, label), help ? h('div', { class: 's-help' }, help) : null), control);

async function renderSettings(g, reload = false) {
  const body = $('settings-body');
  let data = settingsCache[g.id];
  if (!data || reload) {
    data = await tryDo(() => window.bfr.settings(g.id));
    if (!data) return;
    settingsCache[g.id] = data;
  }
  if (g.id !== sel || tab !== 'settings') return;
  body.textContent = '';
  if (data.kind === 'bf') renderBfSettings(g, data, body);
  else renderManifestSettings(g, data, body);
}

async function saveSettings(g, patch) {
  const v = await tryDo(() => window.bfr.setSettings(g.id, patch));
  if (v && settingsCache[g.id]) { settingsCache[g.id].values = v; renderSettings(g); }
}

function renderBfSettings(g, data, body) {
  const v = data.values;
  body.append(h('p', { class: 'muted small', style: 'margin:0 0 14px' },
    'Battlefield 1943 and Bad Company share these settings. Most can also be changed in the game\'s PC SETTINGS menu.'));
  for (const [title, rows] of BF_GROUPS) {
    const card = h('div', { class: 'card set-group' }, h('div', { class: 'set-group-head' }, h('h4', {}, title)));
    for (const [key, label, help, opts] of rows) {
      const control = opts === 'toggle'
        ? h('button', { class: `toggle ${v[key] ? 'on' : ''}`, onclick: () => saveSettings(g, { [key]: !v[key] }) })
        : seg(opts, (x) => String(v[key]) === x, (x) => saveSettings(g, { [key]: x }));
      card.append(settingRow(label, help, control));
    }
    body.append(card);
  }
  const fx = h('div', { class: 'card set-group' }, h('div', { class: 'set-group-head' }, h('h4', {}, 'Effects'),
    h('span', { class: 'muted small' }, 'The game\'s PC SETTINGS > EFFECTS')));
  const val = (key, def) => (v[key] !== undefined ? String(v[key]) : def);
  for (const [key, label, opts, def, only] of FX_ROWS) {
    if (only && !only.includes(g.id)) continue;
    fx.append(settingRow(label, null, seg(opts, (x) => val(key, def) === x, (x) => {
      if (key === 'fx_quality') {
        if (x === 'custom') return;
        const i = ['low', 'medium', 'high', 'ultra'].indexOf(x);
        const patch = { fx_quality: x };
        for (const [k, vals] of Object.entries(FX_PRESETS)) patch['fx_' + k] = vals[i];
        saveSettings(g, patch);
      } else saveSettings(g, { [key]: x, fx_quality: 'custom' });
    })));
  }
  body.append(fx);
}

// BC2 writes literal strings ('fxaa') and the manifest uses basic strings
// ("fxaa"). Compare scalar values without changing the TOML used for saving.
function manifestScalar(raw) {
  if (typeof raw !== 'string') return raw;
  const token = /^\s*('.*?'|"(?:\\.|[^"\\])*"|[^\s#]+)\s*(?:#.*)?$/.exec(raw)?.[1];
  if (!token) return raw;
  if (token.startsWith("'")) return token.slice(1, -1);
  if (token.startsWith('"')) {
    try { return JSON.parse(token); } catch { return token; }
  }
  if (token === 'true' || token === 'false') return token === 'true';
  return Number.isFinite(Number(token)) ? Number(token) : token;
}

// Bad Company 2: the game's recomplauncher.json describes its settings (TOML values).
function renderManifestSettings(g, data, body) {
  // A visibility condition can depend on another setting whose default
  // has not been written to the user's TOML yet.
  const vals = Object.assign({}, ...data.schema.map((s) => s.defaults), data.values);
  const matches = (fields) => Object.entries(fields).every(([k, x]) =>
    manifestScalar(vals[k]) === manifestScalar(x));
  if (!data.installed) {
    body.append(h('div', { class: 'alert warn', style: 'margin:0 0 14px' },
      'These are saved next to the game once it is built. Build it first, then change them here.'));
  }
  const groups = [];
  for (const s of data.schema) {
    if (!groups.includes(s.group || 'General')) groups.push(s.group || 'General');
  }
  const stockBc2 = g.id === 'bfbc2' && data.schema.some((s) => s.id === 'render_scale') &&
    !data.schema.some((s) => s.id === 'bfbc2_vk_upscaler' || s.id === 'bfbc2_dx_dlss');
  if (stockBc2) groups.splice(1, 0, 'Upscaling and frame generation');
  for (const grp of groups) {
    if (grp === 'Advanced' && !showAdvanced) continue;
    const card = h('div', { class: 'card set-group' }, h('div', { class: 'set-group-head' }, h('h4', {}, grp)));
    if (stockBc2 && grp === 'Upscaling and frame generation') {
      const unavailable = () => h('span', { class: 'custom-value' }, 'Unavailable');
      card.append(
        settingRow('NVIDIA DLSS and AMD FSR', 'BC2 on ReXGlue 0.15 uses render scale under Display. Your earlier upscaler preferences are inactive.', unavailable()),
        settingRow('NVIDIA DLSS and AMD FSR 3 frame generation', 'Both Direct3D 12 and Vulkan currently present game frames only.', unavailable()));
      body.append(card);
      continue;
    }
    if (grp === 'Upscaling' && data.schema.some((s) => s.id === 'bfbc2_vk_upscaler') &&
        manifestScalar(vals.gpu_backend) === 'auto') {
      card.append(h('div', { class: 'alert warn' },
        'Select Direct3D 12 or Vulkan under Display → Graphics API for DLSS and frame generation. FSR 3 requires Vulkan.'));
    }
    let n = 0;
    for (const s of data.schema.filter((x) => (x.group || 'General') === grp)) {
      if (s.advanced && !showAdvanced) continue;
      if (s.when && !matches(s.when)) continue;
      let control;
      if (s.slider) {
        const sl = s.slider;
        const value = Number(manifestScalar(vals[sl.key]));
        const num = Number.isFinite(value) ? value : sl.min;
        const digits = (/%\.(\d)f/.exec(sl.format || '') || [0, 2])[1];
        const out = h('output', {}, num.toFixed(digits));
        const input = h('input', { type: 'range', min: sl.min, max: sl.max, step: sl.step, value: num });
        input.addEventListener('input', () => { out.textContent = Number(input.value).toFixed(digits); });
        input.addEventListener('change', () => saveSettings(g, { [sl.key]: Number(input.value).toFixed(digits) }));
        input.disabled = !data.installed;
        control = h('div', { class: 'slider' }, input, out);
      } else {
        const selected = s.choices.find((c) => matches(c.set));
        control = h('div', { class: 'seg', role: 'group', 'aria-label': s.label }, s.choices.map((c) => h('button', {
          class: c === selected ? 'on accent' : '', 'aria-pressed': String(c === selected),
          disabled: !data.installed, onclick: () => saveSettings(g, c.set),
        }, c.label)));
        if (!selected) {
          // A hand-edited value or a combination outside the presets is valid.
          const keys = [...new Set(s.choices.flatMap((c) => Object.keys(c.set)))];
          const current = keys.map((k) => manifestScalar(vals[k]));
          const label = keys.length === 1 && current[0] != null ? 'Custom (' + current[0] + ')' : 'Custom';
          control.append(h('span', { class: 'custom-value',
            title: keys.map((k, i) => k + ' = ' + (current[i] ?? 'unset')).join('\n') }, label));
        }
      }
      card.append(settingRow(s.label, s.help, control));
      n++;
    }
    if (n) body.append(card);
  }
  body.append(h('button', { class: 'btn small adv-toggle', onclick: () => { showAdvanced = !showAdvanced; renderSettings(g); } },
    showAdvanced ? 'Hide advanced settings' : 'Show advanced settings'));
}

// ---- Folders ----

function renderFolders(g) {
  const list = $('folders');
  list.textContent = '';
  const st = g.status;
  const rows = [
    ['app', 'Installed game', 'The built game and its libraries.', st.app],
    ['data', 'Game files', 'Your unpacked game files.', st.data],
    ['user', 'Saves and data', 'Profile, saves and settings the game writes.', null],
    ['logs', 'Logs', 'Logs to send with a bug report.', null],
    ['source', 'Source tree', `The ${g.tree} recomp project.`, null],
    ['buildlog', 'Build log', 'The full output of the last build.', null],
  ];
  for (const [which, title, help, p] of rows) {
    list.append(h('div', { class: 'li' },
      h('div', { class: 'li-main' }, h('div', { class: 'li-title' }, title), h('div', { class: `li-sub ${p ? 'mono' : ''}` }, p || help)),
      h('button', { class: 'btn small', onclick: () => tryDo(() => window.bfr.open(g.id, which)) }, 'Open')));
  }
  if (g.id === 'bfbc2') {
    list.append(h('div', { class: 'li' },
      h('div', { class: 'li-main' }, h('div', { class: 'li-title' }, 'Shader cache'),
        h('div', { class: 'li-sub' }, 'Clear only if graphics look wrong after an update.')),
      h('button', { class: 'btn small', onclick: () => tryDo(async () => toast(await window.bfr.action(g.id, 'cache'), 'ok')) }, 'Clear')));
  }
}

// ---- Tools ----

const TOOL_USERS = (id) => S.games.filter((g) => g.tools.includes(id)).map((g) => g.short);

function renderTools() {
  const list = $('tools-list');
  list.textContent = '';
  for (const t of S.tools) {
    list.append(h('div', { class: 'li' },
      h('i', { class: `dot ${t.installed ? 'ok' : ''}` }),
      h('div', { class: 'li-main' }, h('div', { class: 'li-title' }, t.title), h('div', { class: 'li-sub mono' }, t.dir)),
      h('div', { class: 'li-for' }, TOOL_USERS(t.id).map((x) => h('span', { class: 'chip' }, x))),
      h('span', { class: 'muted small', style: 'width:110px;text-align:right' }, t.installed ? 'Installed' : `~${fmtBytes(t.size)}`)));
  }
  const busy = S.busy === 'tools';
  const all = S.tools.every((t) => t.installed);
  const b = $('tools-install');
  b.textContent = busy ? 'Cancel' : all ? 'All installed' : 'Install all';
  b.className = busy ? 'btn danger' : 'btn primary';
  b.disabled = !busy && (all || !!S.busy);
  b.onclick = () => tryDo(() => (busy ? window.bfr.cancel() : window.bfr.tools()));
  renderProgress(jobFor('tools'), busy, 'tools-progress', 'tools-detail', 'tools-pct', 'tools-bar');
  renderConsole('tools', 'tools-console');
}

// ---- Preferences ----

function renderPrefs() {
  const p = S.prefs;
  const name = $('pref-name');
  if (document.activeElement !== name) name.value = p.name;
  $('pref-root').textContent = S.root;
  const j = $('pref-jobs');
  j.textContent = '';
  for (const [text, v] of [['Auto', 'auto'], ['2', '2'], ['4', '4'], ['6', '6'], ['8', '8'], ['12', '12'], ['16', '16']]) {
    j.append(h('button', { class: String(p.jobs) === v ? 'on' : '', onclick: async () => { S.prefs = await tryDo(() => window.bfr.prefs({ jobs: v })) || S.prefs; render(); } }, text));
  }
  renderMasterPref();
}

// ---- Actions ----

async function pick(id, kind) {
  const r = await tryDo(() => window.bfr.pick(id, kind));
  if (!r) return;
  setPicked(id, r);
}
function setPicked(id, r) {
  picked[id] = r;
  tab = 'setup';
  render();
}

async function install(id) {
  const p = picked[id];
  if (p && p.error) { toast(p.error, 'error'); return; }
  const j = jobFor(id);
  j.steps = {}; j.sub = {}; j.progress = null; j.detail = ''; j.log = []; j.result = null;
  $('console-toggle').parentElement.classList.add('open');
  const ok = await tryDo(() => window.bfr.install(id, { source: p ? p.file : null }));
  if (ok) { S.busy = id; tab = 'setup'; render(); }
}

let pending = false;
function scheduleRender() {
  if (pending) return;
  pending = true;
  requestAnimationFrame(() => { pending = false; render(); });
}

window.bfr.onJob((m) => {
  const j = jobFor(m.game);
  if (m.log != null) { j.log.push(m.log); if (j.log.length > 3000) j.log.splice(0, j.log.length - 2000); }
  if (m.step && m.state) {
    j.steps[m.step] = m.state;
    if (m.state === 'run') { j.progress = null; j.detail = ''; }
  }
  if (m.sub && m.step) j.sub[m.step] = m.sub;
  if (m.progress !== undefined) j.progress = m.progress;
  if (m.detail) j.detail = m.detail;
  if (m.done) {
    j.result = { ok: m.ok, error: m.error, cancelled: m.cancelled, count: m.count, skipped: m.skipped };
    if (m.game.startsWith('dlc:')) {
      delete dlcInfo[m.game.slice(4)];
      if (m.ok) toast(`Installed ${m.count} downloadable content pack${m.count === 1 ? '' : 's'}.`, 'ok');
    } else if (m.ok && m.game !== 'tools') { delete picked[m.game]; delete dlcInfo[m.game]; toast(`${game(m.game).title} is ready to play.`, 'ok'); }
    if (m.error) toast(m.error, 'error');
  }
  scheduleRender();
});
// F1 can update the TOML while the launcher stays on the Settings tab.
function refreshBc2Settings() {
  if (!S || !settingsCache.bfbc2) return;
  if (page === 'game' && sel === 'bfbc2' && tab === 'settings') {
    renderSettings(game(), true);
  } else {
    delete settingsCache.bfbc2;
    if (settingsShown === 'bfbc2') settingsShown = null;
  }
}
window.addEventListener('focus', refreshBc2Settings);
window.bfr.onState((s) => {
  const wasRunning = S && game('bfbc2')?.running;
  S = s;
  if (wasRunning && !game('bfbc2')?.running) refreshBc2Settings();
  scheduleRender();
});
window.bfr.onToast((t) => toast(t.text, t.kind));

function render() {
  if (!S) return;
  renderLibrary();
  if (page === 'game') renderGame();
  if (page === 'tools') renderTools();
  if (page === 'prefs') renderPrefs();
}

async function refresh() {
  const s = await tryDo(() => window.bfr.state());
  if (s) { S = s; render(); }
}

// ---- Wiring ----

for (const b of document.querySelectorAll('[data-win]')) b.onclick = () => window.bfr.win(b.dataset.win);
for (const b of document.querySelectorAll('.nav-item')) b.onclick = () => go(b.dataset.page);
for (const b of document.querySelectorAll('#tabs button')) b.onclick = () => { tab = b.dataset.tab; delete settingsCache[sel]; settingsShown = null; render(); };
$('pick-file').onclick = () => pick(sel, 'file');
$('pick-folder').onclick = () => pick(sel, 'folder');
$('console-toggle').onclick = (e) => { if (e.target.closest('button')) return; e.currentTarget.parentElement.classList.toggle('open'); render(); };
$('open-log').onclick = () => tryDo(() => window.bfr.open(sel, 'buildlog'));
$('dlc-add-folder').onclick = () => addDlc('folder');
$('dlc-add-file').onclick = () => addDlc('file');
$('dlc-open').onclick = () => tryDo(() => window.bfr.open(sel, 'dlc'));
$('dlc-cancel').onclick = () => tryDo(() => window.bfr.cancel());
$('dlc-open-log').onclick = () => tryDo(() => window.bfr.open(sel, 'dlclog'));
$('dlc-console-toggle').onclick = (e) => { if (e.target.closest('button')) return; e.currentTarget.parentElement.classList.toggle('open'); render(); };
{
  const zone = $('tab-dlc');
  const dz = $('dlc-drop');
  let depth = 0;
  zone.addEventListener('dragenter', (e) => { e.preventDefault(); depth++; dz.classList.add('over'); });
  zone.addEventListener('dragover', (e) => { e.preventDefault(); e.dataTransfer.dropEffect = S.busy ? 'none' : 'copy'; });
  zone.addEventListener('dragleave', () => { if (--depth <= 0) { depth = 0; dz.classList.remove('over'); } });
  zone.addEventListener('drop', (e) => {
    e.preventDefault();
    depth = 0;
    dz.classList.remove('over');
    if (S.busy) { toast('Wait for the current install to finish.', 'error'); return; }
    if (game() && game().running) { toast('Close the game first.', 'error'); return; }
    const paths = [...e.dataTransfer.files].map((f) => window.bfr.pathOf(f)).filter(Boolean);
    installDlc(sel, paths);
  });
  dz.onclick = () => { if (!dz.classList.contains('disabled')) addDlc('file'); };
}
$('tools-open').onclick = () => tryDo(() => window.bfr.open(null, 'tools'));
$('pref-open-root').onclick = () => tryDo(() => window.bfr.open(null, 'root'));
$('pref-name').addEventListener('change', async (e) => {
  const name = e.target.value.trim() || 'Player';
  S.prefs = await tryDo(() => window.bfr.prefs({ name })) || S.prefs;
  toast('Saved.', 'ok');
});

const drop = $('drop');
for (const ev of ['dragenter', 'dragover']) drop.addEventListener(ev, (e) => { e.preventDefault(); drop.classList.add('over'); });
for (const ev of ['dragleave', 'drop']) drop.addEventListener(ev, () => drop.classList.remove('over'));
drop.addEventListener('drop', async (e) => {
  e.preventDefault();
  const f = e.dataTransfer.files[0];
  if (!f || S.busy) return;
  const file = window.bfr.pathOf(f);
  const r = await tryDo(() => window.bfr.identify(sel, file));
  if (r) setPicked(sel, r);
});
document.addEventListener('dragover', (e) => e.preventDefault());
document.addEventListener('drop', (e) => e.preventDefault());

(async () => {
  S = await window.bfr.state();
  sel = (S.games.find((g) => g.id === S.prefs.selected) || S.games[0]).id;
  if (S.busy && S.busy !== 'tools') { sel = S.busy.replace(/^dlc:/, ''); if (S.busy.startsWith('dlc:')) tab = 'dlc'; }
  go('game', sel);
  setInterval(() => { if (!S.busy) refresh(); }, 5000);
})();
