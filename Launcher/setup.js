// Builds Bad Company 2 from the player's own disc image and packages with the launcher's recipe, without the launcher.
// BFBC2Remastered.exe as it is given to others (BFBC2-recomp\src\bfbc2_starter.cpp) runs it behind its Game files page.
//   node setup.js <folder> [--pipe] [--iso <file>] [--dlc <file>...] [--maps <folder>...]
// With --pipe it reports in lines for that page (listed there), otherwise in words.
'use strict';
const fs = require('fs');
const path = require('path');
const { Job, readJson, writeJson } = require('./lib/util');
const toolchain = require('./lib/toolchain');
const games = require('./lib/games');
const dlc = require('./lib/dlc');
const { checkSource } = require('./lib/identify');

const id = 'bfbc2';
const [folder, ...rest] = process.argv.slice(2);
if (!folder) { console.error('usage: node setup.js <folder> [--pipe] [--iso <file>] [--dlc <file>...] [--maps <folder>...]'); process.exit(2); }
const root = path.resolve(folder);
const workspace = path.relative(path.join(root, 'Launcher'), __dirname) === '';
let source = null, into = null, pipe = false;
const packages = [], maps = [];
for (const a of rest) {
  if (a === '--pipe') pipe = true;
  else if (a === '--iso' || a === '--dlc' || a === '--maps') into = a;
  else if (into === '--iso') source = a;
  else if (into === '--dlc') packages.push(a);
  else if (into === '--maps') maps.push(a);
}

const game = games.byId[id];
const L = games.layout(root, id);
fs.mkdirSync(L.logs, { recursive: true });
const logFile = path.join(L.logs, 'build.log');

// ---- What is shown
const live = !pipe && process.stdout.isTTY;
const tell = (...parts) => process.stdout.write(parts.map((p) => String(p).replace(/\s+/g, ' ').trim()).join('\t') + '\n');
let shown = 0, lastLog = 0;
function wipe() {
  if (shown) process.stdout.write('\r' + ' '.repeat(shown) + '\r');
  shown = 0;
}
function status(text) {
  if (!live) return;
  text = text.slice(0, Math.max(20, (process.stdout.columns || 100) - 2));
  wipe();
  process.stdout.write(text);
  shown = text.length;
}
const job = new Job((m) => {
  const known = typeof m.progress === 'number';
  if (pipe) {
    if (m.log && Date.now() - lastLog > 80) { lastLog = Date.now(); tell('L', m.log); }
    if (m.progress !== undefined || m.detail) tell('P', known ? m.progress.toFixed(4) : -1, m.detail || '');
    if (m.sub) tell('P', -1, m.sub);
    return;
  }
  if (m.log !== undefined) { wipe(); console.log('  ' + m.log); }
  const part = known ? `${Math.round(m.progress * 100)}% ` : '';
  if (m.detail || part) status(`  ${part}${m.detail || ''}`);
}, logFile);
process.on('SIGINT', () => { wipe(); console.log('  Stopping...'); job.cancel(); });

const titles = new Map(game.steps);
let count = 0;
async function step(name, fn) {
  const title = titles.get(name) || name;
  wipe();
  ++count;
  if (pipe) tell('S', count, game.steps.length, title);
  else console.log(`\n[${count}/${game.steps.length}] ${title}`);
  const r = await fn();
  wipe();
  if (!pipe) console.log(r === 'skip' ? '  Already done.' : '  Done.');
  return r;
}

// ---- What an earlier run left when it was stopped: locks that Ninja and Git would wait for or fail on
function dropLocks() {
  const drop = (file) => { try { fs.rmSync(file, { force: true }); } catch { /* in use after all */ } };
  drop(path.join(root, 'BFBC2-recomp', 'out', 'build', 'win-amd64-release', '.ninja_lock'));
  const walk = (dir) => {
    let entries = [];
    try { entries = fs.readdirSync(dir, { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      if (e.isDirectory()) { if (e.name !== 'objects') walk(path.join(dir, e.name)); }
      else if (e.name.endsWith('.lock')) drop(path.join(dir, e.name));
    }
  };
  walk(path.join(root, 'SDK', 'rexglue-sdk', '.git'));
  walk(path.join(root, 'BFBC2-recomp', 'third_party', 'native_x_renderer', 'thirdparty', 'diligent-core', '.git'));
}

// ---- The source that came along (Make-Release.bat lists it in files.txt: SHA-256, two spaces, name)
// Files unpacked from a zip have the times of another PC. Ninja builds by the times, so what is new or changed since the
// last run gets the present one; what is no longer in the list goes.
function takeSource() {
  const listed = path.join(__dirname, 'files.txt'), seen = path.join(root, 'Games', id, 'files.txt');
  if (!fs.existsSync(listed)) return;  // the project itself
  const read = (file) => {
    const all = new Map();
    let text = '';
    try { text = fs.readFileSync(file, 'utf8'); } catch { /* the first time */ }
    for (const line of text.split(/\r?\n/)) {
      const m = /^([0-9a-f]{64})  (\S.*)$/.exec(line);
      if (m && !m[2].split('/').includes('..')) all.set(m[2], m[1]);
    }
    return all;
  };
  const now = read(listed), before = read(seen), time = new Date();
  const missing = [...now.keys()].filter((f) => !fs.existsSync(path.join(root, f)));
  if (missing.length) throw new Error(`Files are missing, such as ${missing[0]}. Unpack the whole zip again and start the program from there.`);
  let changed = 0;
  for (const [file, sha] of now) {
    if (before.get(file) === sha || file.startsWith('Setup/')) continue;
    fs.utimesSync(path.join(root, file), time, time);
    ++changed;
  }
  for (const file of before.keys()) {
    if (!now.has(file) && file.startsWith('BFBC2-recomp/')) fs.rmSync(path.join(root, file), { force: true });
  }
  fs.copyFileSync(listed, seen);
  job.log(`Source: ${now.size} files, ${changed} new or changed.`);
}

// The finished game has the version of the source it was made from. The starter compares it.
const unpacked = path.join(root, 'Games', id, 'unpacked.json');
const version = path.join(__dirname, 'version.txt'), made = path.join(L.app, 'version.txt');

(async () => {
  const began = Date.now();
  const pending = path.join(L.dir, 'build.pending');
  const current = workspace ? !fs.existsSync(pending) :
    fs.existsSync(version) && fs.existsSync(made) && fs.readFileSync(version, 'utf8').trim() &&
    fs.readFileSync(version, 'utf8').trim() === fs.readFileSync(made, 'utf8').trim();
  const mapsOnly = maps.length && !source && !packages.length && current && fs.existsSync(path.join(L.app, 'bfbc2_recomp.exe'));
  for (const dir of maps) dlc.mapFolder(dir);
  if (!mapsOnly) {
    dropLocks();
    if (!workspace) takeSource();
  }
  // Before anything is downloaded.
  const wrong = source && checkSource(id, source).error;
  if (wrong) throw new Error(wrong);
  if (!mapsOnly) {
    if (workspace) fs.writeFileSync(pending, 'Building game\n');
    else fs.rmSync(made, { force: true });
  }
  if (packages.length) {
    if (pipe) tell('S', 0, 0, 'Updates and DLC'); else console.log('\nUpdates and DLC');
    // The packages are unpacked with one of the tools.
    await toolchain.ensure(job, root, ['python']);
    // Going on after a stop or a failure: not the ones again that are in already.
    const mark = (file) => { try { const s = fs.statSync(file); return `${file}|${s.size}|${s.mtimeMs}`; } catch { return null; } };
    const done = readJson(unpacked, []);
    for (const file of packages) {
      if (done.includes(mark(file))) { job.log(`Already in: ${file}`); continue; }
      await dlc.install(job, root, id, file);
      done.push(mark(file));
      writeJson(unpacked, done);
    }
  }
  if (maps.length) {
    if (!dlc.list(root, id).some(p => p.update === 3)) throw new Error('Map packs need Multiplayer Update 3. Add it under Updates & DLC and retry.');
    if (pipe) tell('S', 0, 0, 'Installing map packs');
    await dlc.install(job, root, id, maps, { mapsOnly: true });
  }
  if (!mapsOnly) {
    // A copied checkout can still point at another workspace's extracted disc.
    // Preserve explicitly selected external folders and validate before rebinding.
    if (workspace && !source) {
      const old = games.loadState(root, id).data;
      const managed = !old || /[\\/]Games[\\/]bfbc2[\\/]files[\\/]?$/i.test(old);
      if (managed && old !== L.files && fs.existsSync(path.join(L.files, 'default.xex')) &&
          game.checkData(L.files) === null) {
        games.saveState(root, id, { data: L.files });
        job.log('Using workspace game files in ' + L.files);
      }
    }
    await game.install(root, job, step, { source, jobs: 'auto' });
    fs.rmSync(unpacked, { force: true });
    if (workspace) fs.rmSync(pending, { force: true });
    else if (fs.existsSync(version)) fs.copyFileSync(version, made);
  }
  job.log(`Ready after ${Math.round((Date.now() - began) / 60000)} minutes.`);
  job.close();
  if (pipe) tell('D');
})().catch((e) => {
  wipe();
  if (!e.cancelled && e.output) for (const line of String(e.output).split('\n')) job.quiet(line);
  job.log(e.cancelled ? 'Stopped.' : `ERROR: ${e.message}`);
  job.close();
  if (pipe) tell('E', e.cancelled ? 'Stopped.' : e.message);
  else if (!e.cancelled) console.log(`\nThe whole log: ${logFile}`);
  process.exitCode = 1;
});
