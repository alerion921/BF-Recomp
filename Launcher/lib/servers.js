// Multiplayer for Battlefield 1943 and Bad Company: the server list (the master
// server's and this network's, with pings and countries) and hosting a dedicated server.
'use strict';
const dgram = require('dgram');
const fs = require('fs');
const http = require('http');
const https = require('https');
const os = require('os');
const { spawn } = require('child_process');
const { killTree } = require('./util');

const DEFAULT_MASTER = 'https://masterserver.dankelsoft.dk/api.php';

// lan.cpp: the beacon's tag and UDP port; the game port is 1003 + the game's port offset.
// listen: the server is the game itself (its window, the host plays on it), not a console.
// Bad Company 2's levels (the folder names under levels\ of the disc and the DLC packages). The suffix is the
// mode; without one it is the level's own: Conquest for 001/003/005/007, Rush for the others.
const BC2_LEVELS = {
  MP_001: 'Panama Canal', MP_002: 'Valparaiso', MP_003: 'Laguna Alta', MP_004: 'Isla Inocentes', MP_005: 'Atacama Desert',
  MP_006: 'Arica Harbor', MP_007: 'White Pass', MP_008: 'Nelson Bay', MP_009: 'Laguna Presa', MP_012: 'Port Valdez',
  MP_SP_002: 'Cold War', MP_SP_005: 'Heavy Metal', BC1_HARVEST_DAY: 'Harvest Day', BC1_OASIS: 'Oasis',
  NAM_MP_002: 'Vantage Point', NAM_MP_003: 'Hill 137', NAM_MP_005: 'Cao Son Temple', NAM_MP_006: 'Phu Bai Valley',
  NAM_MP_007: 'Operation Hastings',
};
const BC2_MODES = { CQ: 'Conquest', GR: 'Rush', R: 'Rush', SR: 'Squad Rush', SDM: 'Squad Deathmatch' };
const BC2_CONQUEST = ['MP_001', 'MP_003', 'MP_005', 'MP_007'];
function bc2Map(m) {
  m = String(m || '').toUpperCase();
  if (/^ONS_MP_\d{3}$/.test(m)) { const n = BC2_LEVELS[m.slice(4)]; return n ? [m, `${n} (Onslaught)`, 'Onslaught'] : null; }
  const x = /^(.+?)_?(CQ|GR|SR|SDM|R)?$/.exec(m);
  for (const [base, suffix] of [[m, ''], x ? [x[1], x[2] || ''] : [m, '']]) {
    const name = BC2_LEVELS[base];
    if (!name) continue;
    const mode = BC2_MODES[suffix] || (BC2_CONQUEST.includes(base) ? 'Conquest' : 'Rush');
    return [m, `${name} (${mode})`, mode];
  }
  return null;
}
const BC2_MAPS = ['MP_001', 'MP_001SR', 'MP_001SDM', 'MP_002', 'MP_002SR', 'MP_003', 'MP_003SR', 'MP_004', 'MP_004SDM',
  'MP_005', 'MP_005GR', 'MP_005SR', 'MP_006', 'MP_006CQ', 'MP_006SDM', 'MP_007', 'MP_007GR', 'MP_007SDM', 'MP_008',
  'MP_008CQ', 'MP_008SDM', 'MP_009CQ', 'MP_009GR', 'MP_009SR', 'MP_009SDM', 'MP_012CQ', 'MP_012GR', 'MP_012SR',
  'MP_SP_002GR', 'MP_SP_002SR', 'MP_SP_002SDM', 'MP_SP_005CQ', 'MP_SP_005SDM',
  'BC1_HARVEST_DAY_CQ', 'BC1_HARVEST_DAY_GR', 'BC1_HARVEST_DAY_SR', 'BC1_HARVEST_DAY_SDM',
  'BC1_OASIS_CQ', 'BC1_OASIS_GR', 'BC1_OASIS_SR', 'BC1_OASIS_SDM',
  ...['002', '003', '005', '006', '007'].flatMap((n) => ['CQ', 'R', 'SR', 'SDM'].map((s) => `NAM_MP_${n}${s}`)),
  'ONS_MP_002', 'ONS_MP_004', 'ONS_MP_005', 'ONS_MP_008'].map((m) => bc2Map(m).slice(0, 2));
const MODE_ORDER = ['Rush', 'Conquest', 'Squad Rush', 'Squad Deathmatch', 'Onslaught'];
const GAMES = {
  bf1943: {
    tag: 'BF43', beacon: 19430, port: 1003, master: 'bf1943', title: 'Battlefield 1943',
    maps: [['Wake_island_s', 'Wake Island'], ['Iwo_Jima_s', 'Iwo Jima'], ['Guadal_Canal', 'Guadalcanal'], ['Coral_sea', 'Coral Sea']],
  },
  bfbc1: {
    tag: 'BFBC', beacon: 19431, port: 1503, master: 'bfbc1', title: 'Bad Company',
    maps: [['mp_harbour_day1', 'Valley Run'], ['mp_harbour_day2', 'Deconstruction'], ['mp_ignition_day1', 'Oasis'],
      ['mp_ignition_day2', 'Final Ignition'], ['mp_monastery_day1', 'End of the Line'], ['mp_monastery_day2', 'Ascension'],
      ['mp_beachhead_day1', 'Harvest Day'], ['mp_beachhead_day2', 'Over and Out']],
  },
  bfbc2: { tag: 'BBC2', beacon: 19432, port: 19567, master: 'bfbc2', title: 'Bad Company 2', listen: true, maps: BC2_MAPS },
};
const TICKRATES = [30, 60, 75, 100];
const TIMES = ['dawn', 'day', 'sunset', 'night'];

const now = () => Number(process.hrtime.bigint() / 1000n) / 1000;
const isIp = (s) => /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.test(s) && s.split('.').every((n) => +n <= 255);
function isPrivate(ip) {
  const [a, b] = ip.split('.').map(Number);
  return a === 10 || a === 127 || a === 0 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168) || (a === 169 && b === 254);
}
const clean = (s, max) => String(s == null ? '' : s).replace(/[\x00-\x1f|"]/g, '').trim().slice(0, max);

// The maps the installed game has: for Bad Company 2 the level folders of the disc and the DLC packages
// (dirs: the levels folders), grouped by mode. The others: all.
function installedMaps(id, dirs = []) {
  const G = GAMES[id];
  if (id !== 'bfbc2') return G.maps;
  const have = new Set();
  for (const d of dirs) {
    let names = [];
    try { names = fs.readdirSync(d); } catch { continue; }
    for (const n of names) have.add(n.toUpperCase());
  }
  const maps = have.size ? G.maps.filter(([m]) => have.has(m)) : G.maps;
  const order = (m) => MODE_ORDER.indexOf(bc2Map(m)[2]);
  return maps.map((x, i) => [x, i]).sort((a, b) => order(a[0][0]) - order(b[0][0]) || a[1] - b[1]).map(([x]) => x);
}

// ---- The master server ----

// What the player typed: a full api.php URL, or a server's address (http:// and api.php added).
function masterUrl(raw) {
  let s = String(raw == null ? '' : raw).trim();
  if (!s) return '';
  if (!/^https?:\/\//i.test(s)) s = 'http://' + s;
  let u;
  try { u = new URL(s); } catch { throw new Error('That is not a web address.'); }
  if (u.pathname === '/' || !u.pathname) u.pathname = '/api.php';
  u.search = '';
  u.hash = '';
  return u.toString();
}

const NET_ERRORS = { ENOTFOUND: 'That address was not found.', EAI_AGAIN: 'That address was not found.', ECONNREFUSED: 'Nothing answered at that address.',
  ECONNRESET: 'The connection was dropped.', ETIMEDOUT: 'No answer (timed out).', EHOSTUNREACH: 'That address cannot be reached.' };

function request(url, { method = 'GET', body = null, timeout = 5000, redirects = 3 } = {}) {
  return new Promise((resolve, reject) => {
    const fail = (e) => reject(NET_ERRORS[e.code] ? new Error(NET_ERRORS[e.code]) : e);
    const mod = /^https:/i.test(url) ? https : http;
    const headers = { 'User-Agent': 'BF-Recomp-Launcher' };
    if (body) { headers['Content-Type'] = 'application/json'; headers['Content-Length'] = Buffer.byteLength(body); }
    const req = mod.request(url, { method, headers, timeout }, (res) => {
      if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location && redirects > 0) {
        res.resume();
        resolve(request(new URL(res.headers.location, url).toString(), { method, body, timeout, redirects: redirects - 1 }));
        return;
      }
      let data = '';
      res.setEncoding('utf8');
      res.on('data', (d) => { data += d; if (data.length > 1 << 20) req.destroy(new Error('The answer is too big.')); });
      res.on('end', () => resolve({ status: res.statusCode, body: data }));
      res.on('error', fail);
    });
    req.on('timeout', () => req.destroy(new Error('No answer (timed out).')));
    req.on('error', fail);
    if (body) req.write(body);
    req.end();
  });
}

// lan.cpp MasterList: one server a line, tab-separated: address, port, name, map (with
// spaces), players, max, mode, version, locked, hardcore.
function parseMaster(text) {
  const out = [];
  for (const line of String(text).split(/\r?\n/)) {
    const f = line.split('\t');
    if (f.length < 5 || !isIp(f[0])) continue;
    out.push({
      address: f[0], port: parseInt(f[1], 10) || 0, name: f[2], map: f[3].replace(/ /g, '_'),
      players: parseInt(f[4], 10) || 0, max: parseInt(f[5], 10) || 24, mode: f[6] || '', version: f[7] || '',
      locked: (parseInt(f[8], 10) || 0) !== 0, hardcore: (parseInt(f[9], 10) || 0) !== 0,
    });
  }
  return out;
}

async function fetchMaster(url, game) {
  const r = await request(`${url}?a=list&game=${game}&format=lines`);
  if (r.status !== 200) throw new Error(`The master server answered HTTP ${r.status}.`);
  const body = r.body.trim();
  if (/^\s*</.test(body) || (body && !parseMaster(body).length && !/\t/.test(body))) {
    throw new Error('That address answered, but not like a master server (api.php).');
  }
  return parseMaster(body);
}

async function testMaster(raw) {
  const url = masterUrl(raw);
  if (!url) throw new Error('No master server set: only servers on your network are listed.');
  const counts = [];
  for (const G of Object.values(GAMES)) {
    let list;
    try { list = await fetchMaster(url, G.master); } catch (e) { throw new Error(`${url}: ${e.message}`); }
    counts.push(`${G.title} ${list.length}`);
  }
  return `The master server works (servers listed: ${counts.join(', ')}).`;
}

// ---- The beacon (lan.cpp Beacon): "<tag>?" is answered with
// "<tag>!name|map|port|players|max[|lock][|hardcore]". ----

const encodeQuery = (tag) => Buffer.from(tag + '?');

function parseBeacon(tag, buf) {
  const s = Buffer.isBuffer(buf) ? buf.toString('utf8') : String(buf);
  if (s.length < 5 || s.slice(0, 4) !== tag || s[4] !== '!') return null;
  const parts = s.slice(5).split('|');
  if (parts.length < 3) return null;
  const rest = parts.slice(3);
  const numbers = rest.length >= 2 && /^\d+$/.test(rest[0]) && /^\d+$/.test(rest[1]);
  const bots = tag === 'BBC2' && numbers && rest.slice(2).find((field) => /^bots=\d{1,2}$/.test(field));
  const count = bots ? Number(bots.slice(5)) : -1;
  return {
    name: parts[0], map: parts[1], port: parseInt(parts[2], 10) || 0,
    players: numbers ? +rest[0] : null, max: numbers ? +rest[1] : null,
    ...(count >= 0 && count <= Math.min(64, +rest[1]) ? { bots: count } : {}),
    locked: rest.slice(numbers ? 2 : 0).includes('lock') || (!numbers && rest[0] === '1'),
    hardcore: rest.includes('hardcore'),
    large: tag === 'BBC2' && rest.includes('lg=1'),
  };
}

// Each network's directed broadcast address (255.255.255.255 leaves through one adapter only).
function broadcastAddresses() {
  const out = [];
  for (const list of Object.values(os.networkInterfaces())) {
    for (const a of list || []) {
      if (a.family !== 'IPv4' && a.family !== 4) continue;
      if (a.internal || !a.netmask) continue;
      const ip = a.address.split('.').map(Number), mask = a.netmask.split('.').map(Number);
      if (mask[3] === 255) continue;
      out.push(ip.map((n, i) => (n | (~mask[i] & 255))).join('.'));
    }
  }
  return [...new Set(out)];
}

// Asks the beacons: this network's (broadcast) and the listed addresses. Resolves to
// their answers with the round trip time.
function query(tag, port, addresses, { broadcast = true, timeout = 1200 } = {}) {
  return new Promise((resolve) => {
    const sock = dgram.createSocket('udp4');
    const sentAt = new Map();
    const found = new Map();
    let broadcastAt = now(), done = false;
    const finish = () => {
      if (done) return;
      done = true;
      try { sock.close(); } catch { /* closed */ }
      resolve([...found.values()]);
    };
    sock.on('error', finish);
    sock.on('message', (msg, rinfo) => {
      const r = parseBeacon(tag, msg);
      if (!r) return;
      const key = `${rinfo.address}:${r.port}`;
      if (found.has(key)) return;
      const t = sentAt.has(rinfo.address) ? sentAt.get(rinfo.address) : broadcastAt;
      found.set(key, { ...r, address: rinfo.address, ping: Math.max(0, Math.round(now() - t)) });
    });
    sock.bind(0, () => {
      const q = encodeQuery(tag);
      const nop = () => {};
      try { sock.setBroadcast(true); } catch { /* */ }
      broadcastAt = now();
      if (broadcast) for (const a of ['255.255.255.255', '127.0.0.1', ...broadcastAddresses()]) sock.send(q, port, a, nop);
      for (const a of new Set(addresses)) {
        if (!isIp(a)) continue;
        sentAt.set(a, now());
        sock.send(q, port, a, nop);
      }
      setTimeout(finish, timeout);
    });
  });
}

// ---- Countries (ip-api.com, ipwho.is as a fallback; looked up once a session) ----

const geoCache = new Map();
let geoDownUntil = 0;

async function geo(ips) {
  const want = [...new Set(ips)].filter((ip) => isIp(ip) && !isPrivate(ip) && !geoCache.has(ip));
  if (want.length && Date.now() > geoDownUntil) {
    try {
      const r = await request('http://ip-api.com/batch?fields=status,country,countryCode,query',
        { method: 'POST', body: JSON.stringify(want.slice(0, 100)), timeout: 4000 });
      if (r.status !== 200) throw new Error(`HTTP ${r.status}`);
      for (const x of JSON.parse(r.body)) {
        if (x && x.query) geoCache.set(x.query, x.status === 'success' ? { country: x.country, code: x.countryCode } : null);
      }
    } catch {
      await Promise.all(want.slice(0, 10).map(async (ip) => {
        try {
          const r = await request(`https://ipwho.is/${ip}?fields=success,country,country_code`, { timeout: 4000 });
          const x = JSON.parse(r.body);
          geoCache.set(ip, x.success ? { country: x.country, code: x.country_code } : null);
        } catch { geoDownUntil = Date.now() + 60000; }
      }));
    }
  }
  const out = {};
  for (const ip of ips) out[ip] = isPrivate(ip) ? { lan: true } : geoCache.get(ip) || null;
  return out;
}

// ---- The server list ----

async function browse(id, master, opts = {}) {
  const G = GAMES[id];
  if (!G) throw new Error('This game has no multiplayer in the launcher yet.');
  let listed = [], masterError = null;
  const url = master ? masterUrl(master) : '';
  if (url) {
    try { listed = await fetchMaster(url, G.master); } catch (e) { masterError = e.message; }
  }
  const answers = await query(G.tag, opts.beacon || G.beacon, listed.map((s) => s.address),
    { broadcast: opts.broadcast !== false, timeout: opts.timeout || 1200 });
  const servers = new Map();
  // This PC answers on loopback and its network address: one entry (the network's).
  for (const a of answers.sort((x, y) => (x.address === '127.0.0.1') - (y.address === '127.0.0.1'))) {
    const twin = [...servers.values()].find((s) => s.port === a.port && s.name === a.name && s.map === a.map && isPrivate(s.address));
    if (twin && isPrivate(a.address)) continue;
    servers.set(`${a.address}:${a.port}`, { ...a, max: a.max || 24, lan: isPrivate(a.address), internet: false });
  }
  for (const m of listed) {
    const key = `${m.address}:${m.port}`;
    const a = servers.get(key);
    if (a) servers.set(key, { ...m, ...a, max: a.max || m.max, locked: a.locked || m.locked, hardcore: a.hardcore || m.hardcore, large: a.large || m.large, internet: true });
    else servers.set(key, { ...m, ping: null, lan: false, internet: true });
  }
  const list = [...servers.values()];
  const where = await geo(list.map((s) => s.address));
  for (const s of list) {
    s.players = s.players == null ? null : s.players;
    s.geo = where[s.address] || null;
  }
  list.sort((a, b) => (b.players || 0) - (a.players || 0) || (a.ping == null) - (b.ping == null) || (a.ping || 0) - (b.ping || 0));
  return { servers: list, master: url, masterError, at: Date.now() };
}

// The arguments for joining a server (the game's --join and the map it is on).
function joinArgs(id, s) {
  if (!GAMES[id]) throw new Error('This game has no multiplayer in the launcher yet.');
  const address = String(s.address || '').trim();
  if (!isIp(address)) throw new Error('That is not a server address.');
  const port = parseInt(s.port, 10) || GAMES[id].port;
  if (GAMES[id].listen) {
    // The master may display ONS_MP_008 as "ONS MP 008". Only forward a
    // recognized map id to the renderer, never arbitrary server text.
    const map = String(s.map || '').trim().toUpperCase().replace(/\s+/g, '_');
    const slots = Number(s.max);
    const large = s.large === true || (Number.isInteger(slots) && slots > 24 && slots <= 64);
    return [`--online_join=${address}:${port}`,
      ...(large && !/^ONS_/.test(map)
        ? [`--online_max_players=${Number.isInteger(slots) && slots > 24 ? slots : 64}`] : []),
      ...(bc2Map(map) ? [`--online_join_map=${map}`] : []),
      ...(/^ONS_/.test(map) ? ['--online_join_onslaught=true'] : [])];
  }
  const args = ['--join', `${address}:${port}`];
  if (/^[\w-]+$/.test(s.map || '')) args.push('--host-map', s.map);
  if (s.password) args.push('--join-password', String(s.password));
  return args;
}

// ---- Hosting ----

function defaults(id) {
  if (GAMES[id].listen) return { name: 'My Server', maps: [GAMES[id].maps[0][0]], maxPlayers: 24, publish: false };
  return {
    name: 'My Server', maps: GAMES[id].maps.map(([m]) => m), bots: 8, tickrate: 75, weather: 'clear', time: 'day',
    password: '', adminPassword: '', hardcore: false, publish: false,
  };
}

function cleanForm(id, f = {}) {
  const G = GAMES[id], d = defaults(id);
  const known = G.maps.map(([m]) => m);
  const maps = [...new Set((Array.isArray(f.maps) ? f.maps : d.maps).filter((m) => known.includes(m)))];
  // A listen server plays one map (the game's own menu picks the next); Onslaught is for 4.
  if (G.listen) {
    const n = Math.round(Number(f.maxPlayers));
    const cap = /^ONS_/.test(maps[0] || '') ? 4 : 64;
    return { name: clean(f.name, 48) || d.name, maps: maps.slice(0, 1),
      maxPlayers: Math.min(cap, n >= 2 && n <= 64 ? n : d.maxPlayers), publish: !!f.publish };
  }
  const bots = Math.round(Number(f.bots));
  return {
    name: clean(f.name, 48) || d.name,
    maps,
    bots: Number.isFinite(bots) ? Math.max(0, Math.min(16, bots)) : d.bots,
    tickrate: TICKRATES.includes(Number(f.tickrate)) ? Number(f.tickrate) : d.tickrate,
    weather: f.weather === 'rain' ? 'rain' : 'clear',
    time: TIMES.includes(f.time) ? f.time : d.time,
    password: clean(f.password, 24),
    adminPassword: clean(f.adminPassword, 24),
    hardcore: !!f.hardcore,
    publish: !!f.publish,
  };
}

// start_server.bat's command line (a listen server: the game's --online_* settings).
function hostArgs(id, form) {
  const f = cleanForm(id, form);
  if (!f.maps.length) throw new Error('Choose at least one map.');
  if (GAMES[id].listen) {
    return [`--online_host_map=${f.maps[0]}`, `--online_server_name=${f.name}`, `--online_max_players=${f.maxPlayers}`];
  }
  const args = ['--dedicated', '--name', f.name, '--servername', f.name, '--maps', f.maps.join(','), '--bots', String(f.bots),
    '--tickrate', String(f.tickrate), '--weather', f.weather, '--time', f.time];
  if (f.password) args.push('--password', f.password);
  if (f.adminPassword) args.push('--admin-password', f.adminPassword);
  if (f.hardcore) args.push('--hardcore');
  if (f.publish) args.push('--publish');
  return args;
}

const hosts = new Map(); // game id -> the running (or last) server
const LOG_LINES = 2000;

function hostState(id) {
  const h = hosts.get(id);
  if (!h) return { running: false, log: [], map: null, players: null, bots: null, listed: null };
  return { running: !!h.child, log: h.log.slice(), map: h.map, players: h.players, bots: h.bots, listed: h.listed, since: h.since };
}

function start(id, spec, emit) {
  const old = hosts.get(id);
  if (old && old.child) throw new Error('The server is running already.');
  fs.mkdirSync(spec.cwd, { recursive: true });
  const h = { id, child: null, log: [], map: null, players: null, bots: null, listed: null, since: Date.now(),
    batch: [], timer: null, auto: false, collecting: null, poll: null };
  hosts.set(id, h);
  const flush = () => {
    clearTimeout(h.timer);
    h.timer = null;
    if (h.batch.length) emit({ game: id, lines: h.batch });
    h.batch = [];
  };
  const add = (line) => {
    h.log.push(line);
    if (h.log.length > LOG_LINES) h.log.splice(0, h.log.length - LOG_LINES);
    h.batch.push(line);
    if (!h.timer) h.timer = setTimeout(flush, 100);
  };
  const info = () => emit({ game: id, ...hostState(id), log: undefined });
  h.say = (text) => add('== ' + text);
  h.onLine = (line) => {
    const msg = line.replace(/^\[[A-Z]\s*\d+\]\s*/, '');
    let hide = false;
    let m;
    if (/^admin: (players|who)$/.test(msg)) hide = h.auto;
    else if ((m = /^admin> #(\d+) (.+?) {2}(\S+?):(\d+) {2}id (\S+)/.exec(msg))) {
      (h.collecting ||= []).push({ n: +m[1], name: m[2], address: m[3], port: +m[4], id: m[5], silent: / \(silent\)$/.test(msg) });
      hide = h.auto;
    } else if ((m = /^admin> (?:no players have said hello; )?(\d+) bots \((\d+) playing\)/.exec(msg))) {
      h.players = h.collecting || [];
      h.bots = +m[2];
      h.collecting = null;
      hide = h.auto;
      h.auto = false;
      info();
    } else if ((m = /\bhosting (\S+?)(?: |$)/.exec(msg))) {
      h.map = m[1];
      info();
    } else if ((m = /master server: (.*)$/.exec(msg))) {
      h.listed = m[1];
      info();
    }
    if (!hide) add(line);
  };
  h.say([spec.exe, ...spec.args].map((a) => (/[\s"]|^$/.test(a) ? `"${a}"` : a)).join(' ')
    .replace(/(--(?:admin-)?password )("[^"]*"|\S+)/g, '$1***'));
  let child;
  try {
    child = spawn(spec.exe, spec.args, { cwd: spec.cwd, env: spec.env, windowsHide: spec.windowsHide !== false, stdio: ['pipe', 'pipe', 'pipe'] });
  } catch (e) {
    throw new Error(`The server did not start: ${e.message}`);
  }
  h.child = child;
  for (const stream of [child.stdout, child.stderr]) {
    let buf = '';
    stream.setEncoding('utf8');
    stream.on('data', (d) => {
      buf += d;
      let i;
      while ((i = buf.search(/\r?\n/)) >= 0) {
        const line = buf.slice(0, i);
        buf = buf.slice(i + (buf[i] === '\r' ? 2 : 1));
        if (line.trim()) h.onLine(line);
      }
    });
    stream.on('end', () => { if (buf.trim()) h.onLine(buf); buf = ''; });
  }
  child.stdin.on('error', () => {});
  // The player list: the console's "players", asked now and then (its lines kept out of the log).
  h.poll = spec.poll === false ? null : setInterval(() => {
    if (!h.child || h.auto) return;
    h.auto = true;
    h.collecting = null;
    try { h.child.stdin.write('players\n'); } catch { h.auto = false; }
  }, 15000);
  let ended = false;
  const end = (text) => {
    if (ended) return;
    ended = true;
    clearInterval(h.poll);
    h.child = null;
    h.players = null;
    h.say(text);
    flush();
    info();
  };
  child.once('error', (e) => end(`The server did not start: ${e.message}`));
  child.once('exit', (code) => end(h.stopping ? 'The server was stopped.' : `The server stopped (exit code ${code}).`));
  info();
  return hostState(id);
}

function stop(id) {
  const h = hosts.get(id);
  if (!h || !h.child) return false;
  h.stopping = true;
  h.say('Stopping…');
  killTree(h.child.pid);
  return true;
}

function command(id, line) {
  const h = hosts.get(id);
  const text = String(line || '').replace(/[\r\n]+/g, ' ').trim();
  if (!h || !h.child) throw new Error('The server is not running.');
  if (!text) return false;
  h.say('> ' + text);
  h.child.stdin.write(text + '\n');
  return true;
}

function stopAll() {
  for (const h of hosts.values()) if (h.child && !h.stopping) { h.stopping = true; killTree(h.child.pid); }
}

const running = (id) => !!(hosts.get(id) && hosts.get(id).child);

module.exports = {
  DEFAULT_MASTER, GAMES, masterUrl, parseMaster, fetchMaster, testMaster, encodeQuery, parseBeacon, query, geo, isPrivate,
  browse, joinArgs, defaults, cleanForm, hostArgs, hostState, start, stop, command, stopAll, running, installedMaps, bc2Map,
};
