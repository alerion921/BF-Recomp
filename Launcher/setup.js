// Builds Bad Company 2 from the player's own disc image and packages with the launcher's recipe, without the launcher.
// BFBC2Remastered.exe as it is given to others (BFBC2-recomp\src\bfbc2_starter.cpp) runs it behind its Game files page.
//   node setup.js <folder> [--pipe] [--iso <file>] [--dlc <file>...] [--maps <folder>...]
// With --pipe it reports in lines for that page (listed there), otherwise in words.
'use strict';
const fs = require('fs');
const crypto = require('crypto');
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
  const shipped = path.dirname(__dirname);
  const listed = path.join(__dirname, 'files.txt'), seen = path.join(L.dir, 'files.txt');
  const problem = file => new Error('Missing or damaged release file: ' + file + '. Extract the whole ZIP again.');
  const digest = data => crypto.createHash('sha256').update(data).digest('hex');
  const parse = text => {
    const entries = new Map();
    for (const line of text.split(/\r?\n/)) {
      if (!line) continue;
      const m = /^([0-9a-f]{64})  ((?:Setup|BFBC2-recomp)\/[^\\:\0]+)$/.exec(line);
      if (!m || m[2].split('/').some(p => !p || p === '.' || p === '..' || /[. ]$/.test(p)) ||
          entries.has(m[2]) || /^BFBC2-recomp\/(?:game|generated|out)\//i.test(m[2])) throw problem('files.txt');
      entries.set(m[2], m[1]);
    }
    return entries;
  };
  if (!fs.existsSync(listed) || !fs.existsSync(version)) throw problem('Setup/files.txt or version.txt');
  const list = fs.readFileSync(listed);
  if (digest(list) !== fs.readFileSync(version, 'utf8').trim()) throw problem('Setup/files.txt');
  const now = parse(list.toString('utf8'));
  for (const required of ['Setup/setup.js', 'Setup/toolchain.json', 'BFBC2-recomp/CMakeLists.txt',
                          'BFBC2-recomp/bfbc2_recomp_manifest.toml']) {
    if (!now.has(required)) throw problem(required);
  }
  let before = new Map();
  try { before = parse(fs.readFileSync(seen, 'utf8')); } catch { /* first install or incomplete record */ }
  const manifest = 'BFBC2-recomp/bfbc2_recomp_manifest.toml';
  function matches(file, name, sha) {
    if (!fs.existsSync(file)) return false;
    const bytes = fs.readFileSync(file);
    if (digest(bytes) === sha) return true;
    // prepareDlc writes the user's module blocks into this one source.
    if (name !== manifest) return false;
    const base = bytes.toString('utf8').replace(/\r\n/g, '\n')
      .replace(/\n?# BEGIN launcher [\s\S]*?# END launcher [^\n]*\n?/g, '\n').trimEnd() + '\n';
    return digest(base) === sha;
  }
  const checked = new Set();
  function sourcePath(base, file) {
    let current = base;
    for (const part of file.split('/')) {
      current = path.join(current, part);
      if (checked.has(current)) continue;
      if (fs.lstatSync(current, { throwIfNoEntry: false })?.isSymbolicLink())
        throw new Error('Cannot update through a linked source path: ' + current);
      checked.add(current);
    }
    return current;
  }
  for (const [file, sha] of now) {
    if (!matches(sourcePath(shipped, file), file, sha)) throw problem(file);
  }
  // Never recurse into the installed game junction, SDK or build output.
  const separate = path.relative(shipped, root) !== '';
  let changed = 0;
  for (const [file, sha] of now) {
    if (file.startsWith('Setup/')) continue;
    const target = sourcePath(root, file);
    const repair = separate && !matches(target, file, sha);
    if (repair) {
      fs.mkdirSync(path.dirname(target), { recursive: true });
      fs.copyFileSync(path.join(shipped, file), target);
    }
    if (repair || before.get(file) !== sha) {
      const time = new Date();
      fs.utimesSync(target, time, time);
      ++changed;
    }
  }
  for (const [file, sha] of before) {
    if (!file.startsWith('BFBC2-recomp/')) continue;
    const target = sourcePath(root, file);
    if (!now.has(file) && matches(target, file, sha))
      fs.rmSync(target, { force: true });
  }
  fs.writeFileSync(seen + '.tmp', list);
  fs.renameSync(seen + '.tmp', seen);
  job.log('Source: ' + now.size + ' files verified, ' + changed + ' new or repaired.');
}

// The finished game has the version of the source it was made from. The starter compares it.
const unpacked = path.join(root, 'Games', id, 'unpacked.json');
const version = path.join(__dirname, 'version.txt'), made = path.join(L.app, 'version.txt');

(async () => {
  const began = Date.now();
  const pending = path.join(L.dir, 'build.pending');
  const runtime = path.join(L.app, 'runtime.txt');
  const binaries = fs.existsSync(runtime) ? fs.readFileSync(runtime, 'utf8').trim().split(/\r?\n/) : [];
  const complete = binaries.includes('bfbc2_recomp.exe') &&
    binaries.every(name => path.basename(name) === name && fs.existsSync(path.join(L.app, name)));
  const current = workspace ? !fs.existsSync(pending) :
    complete && fs.existsSync(version) && fs.existsSync(made) && fs.readFileSync(version, 'utf8').trim() &&
    fs.readFileSync(version, 'utf8').trim() === fs.readFileSync(made, 'utf8').trim();
  const mapsOnly = maps.length && !source && !packages.length && current && fs.existsSync(path.join(L.app, 'bfbc2_recomp.exe'));
  for (const dir of maps) dlc.mapFolder(dir);
  if (!mapsOnly) {
    if (!workspace) takeSource();
    dropLocks();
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
      const identity = mark(file);
      if (!identity) throw new Error('Selected package is unavailable: ' + file);
      if (done.includes(identity)) { job.log(`Already in: ${file}`); continue; }
      await dlc.install(job, root, id, file);
      done.push(identity);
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
    if (!source) {
      const old = games.loadState(root, id).data;
      const managed = old && /[\\/]Games[\\/]bfbc2[\\/]files[\\/]?$/i.test(old);
      if (old !== L.files && (managed || !old || !fs.existsSync(path.join(old, 'default.xex')))) {
        const local = fs.existsSync(path.join(L.files, 'default.xex')) && game.checkData(L.files) === null;
        if (!local && managed) throw new Error('Game files missing in this installation. Select your disc again.');
        if (local) {
          games.saveState(root, id, { data: L.files });
          job.log('Using local game files in ' + L.files);
        }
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
