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
let bc2Section = 'Graphics';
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
    const badge = p.update != null ? `#${p.update}`
      : p.id.startsWith('tu:') ? 'TU6' : p.id === 'psr:plugin' ? 'PSR' : /^vip\b/i.test(p.name) ? 'VIP' : 'DLC';
    const canToggle = !busy && !g.running && (p.enabled || p.canEnable);
    list.append(h('div', { class: 'li' },
      h('div', { class: 'dlc-badge' }, badge),
      h('div', { class: 'li-main' },
        h('div', { class: 'li-title' }, p.name),
        p.about ? h('div', { class: 'li-sub dlc-about' }, p.about) : null,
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
    // A small install (one file, such as PS Restored's plugin) can finish before this call returns:
    // then its result is here already and the launcher is no longer busy with it.
    if (!j.result) {
      S.busy = `dlc:${id}`;
      toast(`Looking for downloadable content in ${sources.length === 1 ? sources[0].split(/[\\/]/).pop() : `${sources.length} items`}…`);
    }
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
  // Rebuilding dependent rows should keep keyboard focus on the same control.
  const focused = body.contains(document.activeElement)
    ? document.activeElement.closest('[data-bc2-control]')?.dataset.bc2Control : null;
  body.textContent = '';
  if (data.kind === 'bf') renderBfSettings(g, data, body);
  else renderManifestSettings(g, data, body);
  if (focused) {
    const row = body.querySelector('[data-bc2-control="' + CSS.escape(focused) + '"]');
    row?.querySelector('button[aria-pressed=true], select, input')?.focus({ preventScroll: true });
  }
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

// The manifest owns labels, defaults and TOML patches. Keep renderer-specific
// controls next to their prerequisites, including across manifest versions.
const BC2_SECTIONS = {
  Graphics: {
    'Rendering & upscaling': [
      'render_scale', 'native_x_renderer_resolution_scale',
      'bfbc2_dx_dlss', 'bfbc2_dx_quality', 'bfbc2_dx_sharpness',
      'native_x_renderer_antialiasing', 'native_x_renderer_dlss_model', 'native_x_renderer_scene_scale',
      'bfbc2_dx_dlssg', 'bfbc2_dx_adaptive_fg', 'native_x_renderer_frame_generation',
    ],
    'Image quality': ['native_x_renderer_scaling', 'native_x_renderer_sharpness', 'aa', 'filtering', 'present_dither'],
  },
  Picture: {
    View: ['bfbc2_fov', 'bfbc2_motion_blur', 'bfbc2_foreground_blur'],
    Shadows: ['bfbc2_shadows', 'bfbc2_nice_shadows', 'bfbc2_shadow_distance'],
    'Color & tone': ['native_x_renderer_look', 'native_x_renderer_picture_brightness',
      'native_x_renderer_picture_gamma', 'native_x_renderer_film_grain', 'bfbc2_brightness',
      'native_x_renderer_shadow_lift'],
    'Texture detail': ['native_x_renderer_texture_lod_bias', 'native_x_renderer_upscaler_lod_bias'],
  },
  Effects: {
    Camera: ['bfbc2_camera_shake'],
    'Ambient occlusion': [
      'native_x_renderer_ao', 'native_x_renderer_ao_radius', 'native_x_renderer_ao_strength',
      'native_x_renderer_ao_bright', 'native_x_renderer_ao_resolution', 'native_x_renderer_ao_denoise',
      'native_x_renderer_ao_denoise_blur', 'native_x_renderer_ao_noise_moves',
      'native_x_renderer_ao_spare_translucent',
    ],
    Shadows: ['native_x_renderer_shadow_scale'],
    Vegetation: ['bfbc2_plant_wind'],
    Weather: ['bfbc2_fog', 'bfbc2_clouds', 'bfbc2_sky', 'bfbc2_sun', 'bfbc2_precipitation'],
  },
  Display: {
    'Window & monitor': ['window', 'monitor', 'resolution', 'aspect'],
    Presentation: ['vsync', 'native_x_renderer_present_mode', 'native_x_renderer_window_present_mode'],
  },
  'Frame rate': {
    'Frame pacing': ['realtime_frames', 'frame_limit', 'menu_fps'],
    Monitoring: ['fps'],
  },
  Advanced: {
    Startup: ['skip_splash'],
    'Pipeline cache & scheduling': ['bfbc2_dx_map_warmup', 'd3d12_submit_on_primary_buffer_end'],
    'Memory & compatibility': ['texture_budget', 'msaa'],
  },
  Controls: {
    'Mouse & keyboard': ['mouse', 'raw_aim', 'sensitivity', 'ads_sensitivity', 'invert_y'],
  },
};

function bc2Slider(s, raw, disabled, save) {
  const sl = s.slider;
  const digits = Number(/%\.(\d)f/.exec(sl.format || '')?.[1] ?? 2);
  const scene = s.id === 'native_x_renderer_scene_scale';
  const scale = s.id === 'native_x_renderer_resolution_scale';
  const sharp = s.id === 'native_x_renderer_sharpness';
  const shadow = s.id === 'native_x_renderer_shadow_scale';
  const shadowDistance = s.id === 'bfbc2_shadow_distance';
  const fov = s.id === 'bfbc2_fov';
  // Reserve a single stop below the usable range for each automatic value.
  const min = scale ? 0.20 : sharp ? -sl.step : scene ? 0.125 : sl.min;
  let value = raw;
  if (scene) value = raw === 0 ? 1 : Math.max(min, raw);
  if (sharp && raw < 0) value = min;
  if (scale && raw > 0) value = Math.max(0.25, raw);
  const input = h('input', { type: 'range', min, max: sl.max, step: sl.step,
    value: Number.isFinite(value) ? value : min, disabled, 'aria-label': s.label });
  const out = h('output');
  const number = () => {
    const n = Number(input.value);
    if (scale && n < 0.25) return 0;
    if (sharp && n < 0) return -1;
    return n;
  };
  const update = (n) => {
    let text = n.toFixed(digits);
    if (scene) text = Number((n * 100).toFixed(1)) + '%';
    if (scale || shadow) text = n === 0 ? 'Auto' : n + '×';
    if (shadowDistance) text = n === 0 ? 'Game' : n.toFixed(0);
    if (sharp && n < 0) text = 'Auto';
    if (fov) text = n === 0 ? 'Game' : '+' + n + '\u00b0';
    out.textContent = text;
    input.setAttribute('aria-valuetext', text);
  };
  update(Number.isFinite(value) ? value : number());
  input.oninput = () => update(number());
  input.onchange = () => save({ [sl.key]: number().toFixed(digits) });
  return h('div', { class: 'slider' }, input, out);
}

function bc2Choices(s, values, matches, disabled, save) {
  const selected = s.choices.find((c) => matches(c.set));
  const keys = [...new Set(s.choices.flatMap((c) => Object.keys(c.set)))];
  const current = keys.map((k) => values[k]);
  const custom = keys.length === 1 && current[0] != null ? 'Custom (' + current[0] + ')' : 'Custom';
  const details = keys.map((k, i) => k + ' = ' + (current[i] ?? 'unset')).join('\n');
  const renderer = s.id === 'backend';
  const hints = { auto: 'NativeXRenderer', d3d12: 'ReXGlue fallback', native: 'Vulkan' };
  if (!renderer && (s.choices.length > 4 || s.choices.map((c) => c.label).join('').length > 32)) {
    const select = h('select', { disabled, 'aria-label': s.label, title: selected ? null : details,
      onchange: (e) => save(s.choices[Number(e.target.value)].set) });
    if (!selected) select.append(h('option', { disabled: true, selected: true }, custom));
    const groups = new Map();
    s.choices.forEach((c, i) => {
      let parent = select;
      if (s.id === 'native_x_renderer_antialiasing') {
        const mode = manifestScalar(c.set.native_x_renderer_antialiasing);
        const family = mode.startsWith('dl') ? 'NVIDIA' : mode.startsWith('fsr') ? 'AMD' : 'Standard';
        if (!groups.has(family)) {
          groups.set(family, h('optgroup', { label: family }));
          select.append(groups.get(family));
        }
        parent = groups.get(family);
      }
      parent.append(h('option', { value: i, selected: c === selected }, c.label));
    });
    return select;
  }
  const control = h('div', { class: renderer ? 'bc2-renderers' : 'seg', role: 'group',
    'data-bc2-control': renderer ? s.id : null,
    'aria-label': s.label }, s.choices.map((c) => h('button', {
      class: c === selected ? 'on accent' : '', 'aria-pressed': String(c === selected),
      disabled, onclick: () => save(c.set),
    }, c.label, renderer && h('small', {}, hints[manifestScalar(c.set.gpu_backend)]))));
  if (!selected) control.append(h('span', { class: 'custom-value', title: details }, custom));
  return control;
}

function renderManifestSettings(g, data, body) {
  const root = h('div', { class: 'bc2-settings' });
  body.append(root);
  const rows = new Map(data.schema.map((s) => [s.id, s]));
  const backend = rows.get('backend');
  if (!backend) {
    root.append(h('div', { class: 'alert warn' }, 'BC2 settings are unavailable. Check recomplauncher.json.'));
    return;
  }
  const raw = Object.assign({}, ...data.schema.map((s) => s.defaults),
    data.installed ? {} : data.fresh, data.values);
  const v = Object.fromEntries(Object.entries(raw).map(([k, x]) => [k, manifestScalar(x)]));
  // Automatic is NativeXRenderer (the game turns "any" into it at startup), as is an old Vulkan choice.
  const native = v.native_x_renderer || ['native', 'auto', 'vulkan', undefined].includes(v.gpu_backend);
  if (native) v.native_x_renderer = true;
  const driver = native ? 'native' : v.gpu_backend;
  const matches = (fields) => Object.entries(fields).every(([k, x]) => v[k] === manifestScalar(x));
  const method = String(v.native_x_renderer_antialiasing ?? '');
  const nvidia = method === 'dlaa' || method.startsWith('dlss_');
  const temporal = nvidia || method.startsWith('fsr_');
  const nativeFG = native && temporal && v.native_x_renderer_frame_generation;
  const vk = v.bfbc2_vk_upscaler;
  const cap = v.d3d12_present_frame_limiter && v.d3d12_present_frame_limiter_fps;
  const visible = (s) => {
    if (s.when && !Object.entries(s.when).every(([k, x]) =>
      (k === 'gpu_backend' ? driver : v[k]) === manifestScalar(x))) return false;
    switch (s.id) {
      case 'render_scale': case 'vsync': case 'aspect': case 'aa':
      case 'present_dither': case 'texture_budget': case 'msaa': return !native;
      case 'd3d12_submit_on_primary_buffer_end': return driver === 'd3d12';
      case 'bfbc2_dx_adaptive_fg': return cap > 0;
      case 'bfbc2_vk_quality': return vk === 'dlss' || vk === 'fsr3';
      case 'bfbc2_vk_sharpness': case 'bfbc2_vk_dlssg': return vk && vk !== 'off';
      case 'native_x_renderer_dlss_model': return nvidia;
      case 'native_x_renderer_frame_generation': return temporal;
      case 'native_x_renderer_scene_scale':
        return !temporal && (!v.native_x_renderer_resolution_scale || v.native_x_renderer_resolution_scale >= 1);
      case 'native_x_renderer_ao_radius': case 'native_x_renderer_ao_strength':
      case 'native_x_renderer_ao_bright': case 'native_x_renderer_ao_resolution':
      case 'native_x_renderer_ao_denoise': case 'native_x_renderer_ao_denoise_blur':
      case 'native_x_renderer_ao_noise_moves': case 'native_x_renderer_ao_spare_translucent':
        return String(v.native_x_renderer_ao ?? 'off') !== 'off';
      case 'native_x_renderer_window_present_mode': return !nativeFG;
      default: return true;
    }
  };
  const save = (patch) => saveSettings(g, patch);
  const choices = (s) => bc2Choices(s, v, matches, !data.installed, save);
  if (!data.installed) root.append(h('div', { class: 'alert warn' }, 'Build BC2 to edit these settings.'));
  root.append(h('div', { class: 'bc2-heading' }, h('strong', {}, 'Renderer'),
    h('span', {}, 'Launcher changes apply on the next game launch.')), choices(backend));

  const sections = Object.entries(BC2_SECTIONS);
  root.append(h('nav', { class: 'bc2-sections', 'aria-label': 'BC2 settings', 'data-bc2-control': 'section' },
    sections.map(([name]) => h('button', { 'aria-pressed': String(name === bc2Section),
      onclick: () => { bc2Section = name; renderSettings(g); } }, name))));
  const groups = { ...BC2_SECTIONS[bc2Section] };
  // Keep new manifest options accessible even before they have a dedicated section.
  if (bc2Section === 'Advanced') {
    const known = new Set(Object.values(BC2_SECTIONS).flatMap((page) => Object.values(page).flat()));
    groups.Other = [...rows.keys()].filter((id) => id !== 'backend' && !known.has(id));
  }
  for (const [name, ids] of Object.entries(groups)) {
    const settings = ids.map((id) => rows.get(id)).filter((s) => s && visible(s));
    if (!settings.length) continue;
    const card = h('div', { class: 'card set-group' }, h('h4', {}, name));
    for (const s of settings) {
      if (nativeFG && s.id === 'native_x_renderer_present_mode') {
        card.append(settingRow(s.label, 'FSR 3.1 frame generation forces V-Sync while active. Your previous mode is preserved.',
          h('span', { class: 'bc2-forced' }, 'V-Sync')));
        continue;
      }
      let label = s.label, help = s.help;
      if (s.id === 'frame_limit' && native) {
        label = 'SDK frame limit';
        help = 'Limits the SDK overlay and can lower the menu cap. NativeXRenderer presents gameplay separately. Choose its sync mode under Display.';
      }
      if (s.id === 'frame_limit' && driver === 'd3d12' && cap > 0 && v.bfbc2_dx_dlss && v.bfbc2_dx_dlssg)
        help = 'With DLSS 2× active, ' + cap + ' FPS targets ' + cap / 2 + ' rendered frames per second.';
      if (s.id === 'menu_fps' && native)
        help = 'Limits the game menu. Follow gameplay removes the separate menu cap.';
      if (s.id === 'bfbc2_dx_dlssg' && !cap && v.bfbc2_dx_dlssg)
        help = 'Generation runs at fixed 2×. Set a gameplay limit under Frame rate to use adaptive generation.';
      if (s.id === 'menu_fps' && cap && v.bfbc2_menu_fps > cap)
        help = 'The lower gameplay limit also caps the menu at ' + cap + ' FPS.';
      const control = s.slider ? bc2Slider(s, v[s.slider.key], !data.installed, save) : choices(s);
      const row = settingRow(label, help, control);
      row.dataset.bc2Control = s.id;
      card.append(row);
    }
    root.append(card);
  }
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
    const choose = (reset) => tryDo(async () => {
      const id = await window.bfr.bc2Save(reset);
      if (id) toast('BC2 profile ' + id + ' selected.', 'ok');
    });
    list.append(h('div', { class: 'li' },
      h('div', { class: 'li-main' }, h('div', { class: 'li-title' }, 'BC2 save profile'),
        h('div', { class: 'li-sub' }, 'Choose an old userdata folder to copy a save. Default uses your current player name and keeps all files.')),
      h('button', { class: 'btn small', onclick: () => choose(false) }, 'Choose save'),
      h('button', { class: 'btn small', onclick: () => choose(true) }, 'Default')));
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
