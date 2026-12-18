// The build tools every game shares, downloaded into <root>\Tools and <root>\SDK:
// nothing is installed on the PC itself (no Visual Studio, no admin rights).
'use strict';
const fs = require('fs');
const path = require('path');
const os = require('os');
const { run, download, fetchText, extract, rmrf, prune, readJson, writeJson, sha256File } = require('./util');

const manifest = require('../toolchain.json');
const STAMP = '.bfr-tool.json';

function msvcStamp() { return `msvc ${manifest.msvc.version}`; }
function sdkStamp() { return `sdk ${manifest.sdk.package} ${manifest.sdk.msis.length}`; }

// Every component: id, title, folder, and what marks it installed.
function components(root) {
  const list = manifest.tools.map((t) => ({ id: t.id, title: t.title, dir: path.join(root, t.dir), stamp: t.sha256, check: t.check, tool: t, size: t.size }));
  list.push({ id: 'msvc', title: `${manifest.msvc.title} ${manifest.msvc.version}`, dir: path.join(root, manifest.msvc.dir), stamp: msvcStamp(), size: 150e6 });
  list.push({ id: 'winsdk', title: manifest.sdk.title, dir: path.join(root, manifest.sdk.dir), stamp: sdkStamp(), size: 400e6 });
  return list;
}

function installed(c) {
  const s = readJson(path.join(c.dir, STAMP), null);
  if (!s || s.stamp !== c.stamp) return false;
  return !c.check || fs.existsSync(path.join(c.dir, c.check));
}

function status(root) {
  return components(root).map((c) => ({ id: c.id, title: c.title, dir: c.dir, installed: installed(c), size: c.size }));
}

function downloadsDir(root) { return path.join(root, 'Tools', '.downloads'); }

// Installs the listed components that are missing. step(id, text) marks progress.
async function ensure(job, root, ids) {
  const want = components(root).filter((c) => ids.includes(c.id) && !installed(c));
  for (const [i, c] of want.entries()) {
    job.check();
    job.send({ sub: `${c.title} (${i + 1} of ${want.length})` });
    job.log(`Installing ${c.title} into ${c.dir}`);
    if (c.id === 'msvc') await installMsvc(job, root, c);
    else if (c.id === 'winsdk') await installWinSdk(job, root, c);
    else if (c.tool.kind === 'vulkan-installer') await installVulkan(job, root, c);
    else await installArchive(job, root, c);
    writeJson(path.join(c.dir, STAMP), { stamp: c.stamp, installed: new Date().toISOString() });
    job.log(`${c.title} is ready.`);
  }
  if (!want.length) job.log('All build tools are already installed.');
}

async function installArchive(job, root, c) {
  const t = c.tool;
  const file = path.join(downloadsDir(root), decodeURIComponent(t.url.slice(t.url.lastIndexOf('/') + 1)));
  await download(job, t.url, file, { sha256: t.sha256, size: t.size, label: t.title });
  job.progress(null, `Unpacking ${t.title}…`);
  const tmp = c.dir + '.tmp';
  rmrf(tmp);
  await extract(job, file, tmp, t.strip || 0);
  if (t.keep) prune(tmp, t.keep);
  rmrf(c.dir);
  fs.renameSync(tmp, c.dir);
  fs.rmSync(file, { force: true });
}

// The Vulkan SDK's installer, unattended into a staging folder (no admin
// rights needed), cut down to the shader compilers, headers and libraries.
async function installVulkan(job, root, c) {
  const t = c.tool;
  const file = path.join(downloadsDir(root), path.basename(t.url));
  await download(job, t.url, file, { sha256: t.sha256, size: t.size, label: t.title });
  const tmp = c.dir + '.tmp';
  rmrf(tmp);
  job.progress(null, `Installing ${t.title} (about a minute)…`);
  try {
    await run(job, file, ['--root', tmp, '--accept-licenses', '--default-answer', '--confirm-command', 'install', 'copy_only=1'],
      {}, (line) => job.quiet(line));
  } finally {
    await removeUninstallEntry(job, tmp, t.uninstallKey);
  }
  if (!fs.existsSync(path.join(tmp, t.check))) throw new Error(`The ${t.title} installer did not install ${t.check}.`);
  prune(tmp, t.keep);
  rmrf(c.dir);
  fs.renameSync(tmp, c.dir);
  fs.rmSync(file, { force: true });
}

// The installer registers itself in Apps & features; this copy is the launcher's.
async function removeUninstallEntry(job, installDir, name) {
  const ps = [
    "$ErrorActionPreference='SilentlyContinue'",
    "$k='HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall'",
    `$dir='${installDir.replace(/'/g, "''")}'`,
    `$name='${(name || '').replace(/'/g, "''")}'`,
    'Get-ChildItem $k | Where-Object { $p = Get-ItemProperty $_.PSPath; ($p.InstallLocation -and ($p.InstallLocation.TrimEnd("\\") -ieq $dir.TrimEnd("\\"))) -or ($name -and $_.PSChildName -eq $name -and $p.InstallLocation -and $p.InstallLocation.StartsWith($dir, "OrdinalIgnoreCase")) } | Remove-Item -Recurse -Force',
  ].join('; ');
  try { await run(job, 'powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', ps], {}, (l) => job.quiet(l)); } catch { /* best effort */ }
}

// ---- Microsoft's C++ libraries and the Windows SDK (from Visual Studio's own package feed) ----

let vsCache = null;
async function vsPackages(job) {
  if (vsCache) return vsCache;
  job.progress(null, 'Reading Visual Studio\'s package list…');
  const channel = JSON.parse(await fetchText(job, manifest.msvc.channel));
  const item = (channel.channelItems || []).find((x) => x.id === 'Microsoft.VisualStudio.Manifests.VisualStudio');
  const url = item && item.payloads && item.payloads[0] && item.payloads[0].url;
  if (!url) throw new Error('The Visual Studio channel lists no package manifest.');
  const vs = JSON.parse(await fetchText(job, url));
  const map = new Map();
  for (const p of vs.packages || []) {
    const chip = (p.chip || '').toLowerCase(), lang = (p.language || '').toLowerCase();
    if (chip && chip !== 'x64' && chip !== 'neutral') continue;
    if (lang && lang !== 'en-us' && lang !== 'neutral') continue;
    const id = (p.id || '').toLowerCase();
    if (!map.has(id)) map.set(id, p);
  }
  vsCache = map;
  return map;
}

function payloads(p) {
  return (p.payloads || []).map((pl) => ({
    url: pl.url, sha256: (pl.sha256 || '').toLowerCase(), size: pl.size || 0,
    name: (pl.fileName || '').split(/[\\/]/).pop(),
  }));
}

async function installMsvc(job, root, c) {
  const pkgs = await vsPackages(job);
  let version = manifest.msvc.version;
  const idFor = (name, v) => name.replace('{v}', v);
  if (!pkgs.has(idFor(manifest.msvc.packages[0], version).toLowerCase())) {
    // That version left the feed: the newest one there instead.
    const versions = [...pkgs.keys()].map((k) => /^microsoft\.vc\.([\d.]+)\.crt\.headers\.base$/.exec(k)).filter(Boolean).map((m) => m[1]);
    versions.sort((a, b) => b.localeCompare(a, undefined, { numeric: true }));
    if (!versions.length) throw new Error('The Visual Studio feed has no C++ libraries.');
    job.log(`MSVC ${version} is no longer offered; using ${versions[0]}.`);
    version = versions[0];
  }
  const dl = path.join(downloadsDir(root), 'msvc');
  const tmp = c.dir + '.tmp';
  rmrf(tmp);
  fs.mkdirSync(tmp, { recursive: true });
  for (const name of manifest.msvc.packages) {
    const id = idFor(name, version);
    const p = pkgs.get(id.toLowerCase());
    if (!p) throw new Error(`The Visual Studio feed has no ${id}.`);
    for (const [i, f] of payloads(p).entries()) {
      const file = path.join(dl, `${id}${i ? '-' + i : ''}.vsix`);
      await download(job, f.url, file, { sha256: f.sha256, size: f.size, label: id });
      job.progress(null, `Unpacking ${id}…`);
      const x = path.join(dl, 'x');
      rmrf(x);
      await extract(job, file, x);
      // Files under Contents/, their names URL-encoded in the package.
      moveDecoded(path.join(x, 'Contents'), tmp);
      rmrf(x);
    }
  }
  rmrf(c.dir);
  fs.renameSync(tmp, c.dir);
  rmrf(dl);
}

function moveDecoded(from, to) {
  if (!fs.existsSync(from)) return;
  for (const e of fs.readdirSync(from, { withFileTypes: true })) {
    let name = e.name;
    try { name = decodeURIComponent(name); } catch { /* keep */ }
    const src = path.join(from, e.name), dst = path.join(to, name);
    if (e.isDirectory()) {
      fs.mkdirSync(dst, { recursive: true });
      moveDecoded(src, dst);
    } else {
      fs.mkdirSync(path.dirname(dst), { recursive: true });
      fs.renameSync(src, dst);
    }
  }
}

// The .cab files an .msi names (32 lowercase hex digits + ".cab").
function msiCabs(buf) {
  const found = new Set();
  const s = buf.toString('latin1');
  const re = /[0-9a-f]{32}\.cab/g;
  let m;
  while ((m = re.exec(s))) found.add(m[0]);
  return [...found];
}

async function installWinSdk(job, root, c) {
  const pkgs = await vsPackages(job);
  const p = pkgs.get(manifest.sdk.package.toLowerCase());
  if (!p) throw new Error(`The Visual Studio feed has no ${manifest.sdk.package}.`);
  const all = payloads(p);
  const byName = new Map(all.map((f) => [f.name.toLowerCase(), f]));
  const dl = path.join(downloadsDir(root), 'winsdk');
  fs.mkdirSync(dl, { recursive: true });
  const tmp = c.dir + '.tmp';
  rmrf(tmp);
  fs.mkdirSync(tmp, { recursive: true });
  const msis = manifest.sdk.msis.map((n) => {
    const f = byName.get(n.toLowerCase());
    if (!f) throw new Error(`The Windows SDK package lacks ${n}.`);
    return f;
  });
  for (const [i, msi] of msis.entries()) {
    job.send({ sub: `${c.title}: part ${i + 1} of ${msis.length}` });
    const msiFile = path.join(dl, msi.name);
    await download(job, msi.url, msiFile, { sha256: msi.sha256, size: msi.size, label: msi.name });
    for (const cab of msiCabs(fs.readFileSync(msiFile))) {
      const f = byName.get(cab);
      if (!f) continue;
      await download(job, f.url, path.join(dl, f.name), { sha256: f.sha256, size: f.size, label: f.name });
    }
    job.progress(null, `Unpacking ${msi.name}…`);
    const log = path.join(dl, 'msiexec.log');
    const cmd = `/a "${msiFile}" /qn /norestart TARGETDIR="${tmp}" /L*v "${log}"`;
    await run(job, path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'msiexec.exe'), [cmd],
      { verbatim: true, okCodes: [0, 3010] }, (l) => job.quiet(l));
  }
  // The administrative install leaves copies of the .msi files at the top.
  for (const f of fs.readdirSync(tmp)) if (/\.msi$/i.test(f)) fs.rmSync(path.join(tmp, f), { force: true });
  if (!fs.existsSync(path.join(tmp, 'Windows Kits', '10', 'Include'))) throw new Error('The Windows SDK did not unpack.');
  rmrf(c.dir);
  fs.renameSync(tmp, c.dir);
  rmrf(dl);
}

// ---- The environment the builds run in ----

function newestDir(dir, filter = () => true) {
  try {
    const d = fs.readdirSync(dir).filter((n) => fs.statSync(path.join(dir, n)).isDirectory() && filter(n));
    d.sort((a, b) => b.localeCompare(a, undefined, { numeric: true }));
    return d[0] || null;
  } catch { return null; }
}

function paths(root) {
  const T = (p) => path.join(root, 'Tools', p);
  const S = (p) => path.join(root, 'SDK', p);
  const msvcBase = S('msvc\\VC\\Tools\\MSVC');
  const msvcVer = newestDir(msvcBase);
  const kits = S('winsdk\\Windows Kits\\10');
  const sdkVer = newestDir(path.join(kits, 'Include'), (n) => /^10\./.test(n));
  return {
    llvmBin: T('llvm\\bin'), cmake: T('cmake\\bin\\cmake.exe'), cmakeBin: T('cmake\\bin'), ninjaDir: T('ninja'),
    ninja: T('ninja\\ninja.exe'), gitCmd: T('git\\cmd'), git: T('git\\cmd\\git.exe'), pythonDir: T('python'),
    python: T('python\\python.exe'), vulkan: S('vulkan'),
    msvc: msvcVer ? path.join(msvcBase, msvcVer) : null, kits, sdkVer,
    clangCl: T('llvm\\bin\\clang-cl.exe'), clang: T('llvm\\bin\\clang.exe'), clangxx: T('llvm\\bin\\clang++.exe'),
    llvmRc: T('llvm\\bin\\llvm-rc.exe'), llvmMt: T('llvm\\bin\\llvm-mt.exe'), lldLink: T('llvm\\bin\\lld-link.exe'),
    llvmLib: T('llvm\\bin\\llvm-lib.exe'),
  };
}

// The environment of a build: only the launcher's tools come first in PATH,
// INCLUDE/LIB point clang at the downloaded headers and libraries.
function buildEnv(root) {
  const p = paths(root);
  const env = { ...process.env };
  // Whatever an installed Visual Studio prompt set is replaced.
  for (const k of Object.keys(env)) {
    if (/^(INCLUDE|LIB|LIBPATH|VCToolsInstallDir|VCINSTALLDIR|WindowsSdkDir|WindowsSDKVersion|UCRTVersion|UniversalCRTSdkDir|VSINSTALLDIR|EXTERNAL_INCLUDE|VULKAN_SDK|PYTHONHOME|PYTHONPATH)$/i.test(k)) delete env[k];
  }
  const pathKey = Object.keys(env).find((k) => k.toLowerCase() === 'path') || 'Path';
  const inherited = env[pathKey] || '';
  delete env[pathKey];
  const bins = [p.llvmBin, p.cmakeBin, p.ninjaDir, p.gitCmd, p.pythonDir];
  if (p.sdkVer) bins.push(path.join(p.kits, 'bin', p.sdkVer, 'x64'));
  bins.push(path.join(p.vulkan, 'Bin'));
  env.Path = [...bins, inherited].join(';');
  if (p.msvc && p.sdkVer) {
    const inc = path.join(p.kits, 'Include', p.sdkVer), lib = path.join(p.kits, 'Lib', p.sdkVer);
    env.INCLUDE = [path.join(p.msvc, 'include'), ...['ucrt', 'shared', 'um', 'winrt', 'cppwinrt'].map((x) => path.join(inc, x))].join(';');
    env.LIB = [path.join(p.msvc, 'lib', 'x64'), path.join(lib, 'ucrt', 'x64'), path.join(lib, 'um', 'x64')].join(';');
    env.VCToolsInstallDir = p.msvc + '\\';
    env.WindowsSdkDir = p.kits + '\\';
    env.WindowsSDKVersion = p.sdkVer + '\\';
    env.UCRTVersion = p.sdkVer;
    env.UniversalCRTSdkDir = p.kits + '\\';
  }
  env.VULKAN_SDK = p.vulkan;
  env.GIT_CONFIG_COUNT = '1';
  env.GIT_CONFIG_KEY_0 = 'safe.directory';
  env.GIT_CONFIG_VALUE_0 = '*';
  env.GIT_TERMINAL_PROMPT = '0';
  env.PYTHONUTF8 = '1';
  env.PYTHONIOENCODING = 'utf-8';
  env.NINJA_STATUS = '[%f/%t] ';
  env.CLICOLOR_FORCE = '0';
  return env;
}

// CMake options that point it at the launcher's compilers and tools.
function cmakeToolArgs(root, { cl = true } = {}) {
  const p = paths(root);
  const s = (x) => x.replace(/\\/g, '/');
  return [
    '-G', 'Ninja',
    `-DCMAKE_MAKE_PROGRAM=${s(p.ninja)}`,
    `-DCMAKE_C_COMPILER=${s(cl ? p.clangCl : p.clang)}`,
    `-DCMAKE_CXX_COMPILER=${s(cl ? p.clangCl : p.clangxx)}`,
    `-DCMAKE_LINKER=${s(p.lldLink)}`,
    ...(cl ? [`-DCMAKE_AR=${s(p.llvmLib)}`] : []),
    `-DCMAKE_RC_COMPILER=${s(p.llvmRc)}`,
    `-DCMAKE_MT=${s(p.llvmMt)}`,
    '-DCMAKE_LINKER_TYPE=LLD',
    `-DPython3_EXECUTABLE=${s(p.python)}`,
    `-DPython_EXECUTABLE=${s(p.python)}`,
    `-DGIT_EXECUTABLE=${s(p.git)}`,
  ];
}

// Parallel compile jobs: the generated code takes about 1.5 GB per job.
function buildJobs(setting) {
  const n = Number(setting);
  if (n > 0) return n;
  const cpus = os.cpus().length;
  const byRam = Math.max(1, Math.floor(os.totalmem() / (1.5 * 1024 ** 3)));
  return Math.max(1, Math.min(cpus, byRam));
}

module.exports = { status, ensure, paths, buildEnv, cmakeToolArgs, buildJobs, components, downloadsDir, sha256File };
