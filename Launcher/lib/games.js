// The three games: where their files go, how each one is built and started.
// Battlefield 1943 and Bad Company share bf1943-recomp's XenonRecomp pipeline
// (clang-cl); Bad Company 2 is a ReXGlue project (clang, the SDK from git).
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const { run, rmrf, readJson, writeJson, slash } = require('./util');
const toolchain = require('./toolchain');
const { GAMES, checkSource, checkXex, checkPrograms, readFolder } = require('./identify');
const { extractIso } = require('./xiso');
const dlc = require('./dlc');

// <root>\Games\<id>: files (unpacked game), app (the built game), userdata, logs.
function layout(root, id) {
  const dir = path.join(root, 'Games', id);
  return {
    dir, files: path.join(dir, 'files'), app: path.join(dir, 'app'), user: path.join(dir, 'userdata'),
    logs: path.join(dir, 'logs'), stateFile: path.join(dir, 'state.json'),
  };
}
const loadState = (root, id) => readJson(layout(root, id).stateFile, {});
function saveState(root, id, patch) {
  const s = { ...loadState(root, id), ...patch };
  writeJson(layout(root, id).stateFile, s);
  return s;
}

const exists = (p) => { try { fs.accessSync(p); return true; } catch { return false; } };
const findCi = (dir, name) => {
  try { const n = fs.readdirSync(dir).find((f) => f.toLowerCase() === name.toLowerCase()); return n ? path.join(dir, n) : null; }
  catch { return null; }
};

// ---- Running the build tools ----

function py(job, root, args, opts = {}, onLine) {
  return run(job, toolchain.paths(root).python, args, { env: toolchain.buildEnv(root), ...opts }, onLine);
}

// Ninja's "[n/m] ..." lines become progress; errors go to the screen, the rest to the log.
function buildOutput(job, label) {
  let shown = 0;
  return (line) => {
    const m = /^\[(\d+)\/(\d+)\]\s*(.*)/.exec(line);
    if (m) {
      const n = Number(m[1]), t = Number(m[2]);
      job.progress(t ? n / t : null, `${label}: ${n} of ${t}`);
      job.quiet(line);
      if (++shown % 50 === 0) job.log(line.length > 180 ? line.slice(0, 180) + '…' : line);
      return;
    }
    if (/\berror\b|FAILED:|fatal|CMake Error/i.test(line)) job.log(line);
    else job.quiet(line);
  };
}

function cmake(job, root, args, opts = {}, label = 'Building') {
  return run(job, toolchain.paths(root).cmake, args, { env: toolchain.buildEnv(root), ...opts }, buildOutput(job, label));
}

// ---- The player's game files ----

// Unpacks or points at the game files the player picked; returns the folder with default.xex.
async function prepareFiles(job, root, rec, source) {
  const L = layout(root, rec.id);
  const st = loadState(root, rec.id);
  if (!source) {
    if (st.data && rec.checkData(st.data) === null) { job.log(`Game files: ${st.data}`); return st.data; }
    throw new Error('Choose your game files first.');
  }
  const r = checkSource(rec.id, source);
  if (r.error) throw new Error(r.error);
  if (r.warning) job.log(r.warning);
  let data;
  if (r.kind === 'folder') data = source;
  else if (r.kind === 'xex') data = path.dirname(source);
  else {
    if (st.data === L.files && st.source === source && rec.checkData(L.files) === null) {
      job.log('The game files are already unpacked.');
      return L.files;
    }
    if (r.kind === 'iso') {
      job.log(`Unpacking the disc image ${source} into ${L.files}`);
      await extractIso(job, source, L.files);
    } else {
      job.log(`Unpacking the game package ${source} into ${L.files}`);
      job.progress(null, 'Unpacking the game package…');
      await py(job, root, ['-I', path.join(root, 'BFBC2-recomp', 'tools', 'stfs_extract.py'), source, L.files], {}, (l) => job.quiet(l));
    }
    data = L.files;
  }
  const why = rec.checkData(data);
  if (why) throw new Error(why);
  saveState(root, rec.id, { data, source });
  job.log(`Game files: ${data}`);
  return data;
}

function checkXexIn(id, dir, also = []) {
  const xex = findCi(dir, 'default.xex');
  if (!xex) return `There is no default.xex in ${dir}.`;
  const why = checkXex(id, fs.readFileSync(xex));
  if (why) return why;
  for (const f of also) if (!findCi(dir, f)) return `${f} is missing from the game files in ${dir}.`;
  return checkPrograms(id, readFolder(dir));
}

// ---- Battlefield 1943 and Battlefield: Bad Company (bf1943-recomp's pipeline) ----

function xenonGame(o) {
  const rec = {
    id: o.id,
    title: GAMES[o.id].title,
    short: o.short,
    year: o.year,
    blurb: o.blurb,
    tree: o.tree,
    trees: [...new Set(['bf1943-recomp', o.tree])],
    tools: ['llvm', 'cmake', 'ninja', 'python', 'vulkan', 'msvc', 'winsdk'],
    source: o.source,
    steps: [
      ['tools', 'Build tools'], ['files', 'Game files'], ['recomp', 'Recompiler'], ['shaders', 'GPU shaders'],
      ['code', 'Recompile game code'], ['build', 'Build the game'], ['install', 'Install'],
    ],
    checkData: (dir) => checkXexIn(o.id, dir),
  };
  const src = (root) => path.join(root, 'bf1943-recomp');
  const tree = (root) => path.join(root, o.tree);

  rec.status = (root) => {
    const L = layout(root, o.id);
    const st = loadState(root, o.id);
    const exe = path.join(L.app, o.exe);
    return {
      source: rec.trees.every((t) => exists(path.join(root, t))),
      data: st.data || null,
      dataOk: !!st.data && exists(path.join(st.data, 'default.xex')),
      installed: exists(exe),
      builtAt: st.builtAt || null,
      app: L.app,
    };
  };

  rec.install = async (root, job, step, opts) => {
    const S = src(root), T = tree(root);
    if (!rec.status(root).source) throw new Error(`The ${rec.trees.join(' and ')} folder is missing from ${root}.`);
    await step('tools', () => toolchain.ensure(job, root, rec.tools));
    const data = await step('files', () => prepareFiles(job, root, rec, opts.source));
    const tc = toolchain.cmakeToolArgs(root, { cl: true });
    const jobs = String(toolchain.buildJobs(opts.jobs));

    const RT = path.join(S, 'build', 'recomp-tools');
    const recompExe = path.join(RT, 'XenonRecomp', 'XenonRecomp', 'XenonRecomp.exe');
    const analyseExe = path.join(RT, 'XenonRecomp', 'XenonAnalyse', 'XenonAnalyse.exe');
    const dumpExe = path.join(RT, 'xex_dump.exe');
    await step('recomp', async () => {
      if ([recompExe, analyseExe, dumpExe].every(exists)) return 'skip';
      job.log('Building XenonRecomp, XenonAnalyse and xex_dump…');
      // XenonRecomp sets the static runtime only in its own directory; xex_dump links its libraries, so it must match.
      await cmake(job, root, ['-S', path.join(S, 'tools', 'xex_dump'), '-B', RT, '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded', ...tc], {}, 'Configuring');
      await cmake(job, root, ['--build', RT, '-j', jobs, '--target', 'XenonAnalyse', 'XenonRecomp', 'xex_dump'], {}, 'Recompiler');
      return null;
    });

    const shaders = path.join(S, 'build', 'xenia_shaders');
    await step('shaders', async () => {
      if (exists(path.join(shaders, '.bfr-ok'))) return 'skip';
      job.progress(null, 'Compiling the GPU shaders…');
      await py(job, root, ['-I', path.join(S, 'tools', 'build_xenia_shaders.py'), path.join(S, 'thirdparty', 'xenia', 'src'), shaders], {},
        (l) => job.quiet(l));
      fs.writeFileSync(path.join(shaders, '.bfr-ok'), new Date().toISOString());
      return null;
    });

    const gen = path.join(T, 'generated');
    const cfg = path.join(gen, `${o.cfg}.toml`);
    const ctx = path.join(S, 'thirdparty', 'XenonRecomp', 'XenonUtils', 'ppc_context.h');
    const xex = findCi(data, 'default.xex');
    await step('code', async () => {
      fs.mkdirSync(gen, { recursive: true });
      const st = loadState(root, o.id);
      if (exists(path.join(gen, 'ppc', 'ppc_recomp_shared.h')) && st.codeFor === xex && exists(cfg)) return 'skip';
      if (!exists(cfg)) {
        job.log('Making the recompiler config from your default.xex (a few minutes)…');
        try {
          await py(job, root, ['-I', path.join(S, 'tools', 'make_recomp_config.py'), '--title', o.id, '--xex', xex, '--gen', gen,
            '--analyse', analyseExe, '--recomp', recompExe, '--xex-dump', dumpExe, '--ppc-context', ctx], {}, (l) => {
            const m = /^progress config (\d+) (\d+)/.exec(l);
            if (m) job.progress(Number(m[1]) / Number(m[2]), `Analysing the game code: ${m[1]} of ${m[2]}`);
            else job.quiet(l);
          });
        } catch (e) {
          fs.rmSync(cfg, { force: true });
          throw e;
        }
      } else {
        // The config that is there, with this PC's path to default.xex.
        const local = path.join(gen, `${o.cfg}.local.toml`);
        await py(job, root, ['-I', path.join(S, 'tools', 'server_config.py'), cfg, local, xex], {}, (l) => job.quiet(l));
        fs.mkdirSync(path.join(gen, 'ppc'), { recursive: true });
        job.progress(null, 'Recompiling the game code (a few minutes)…');
        // Relative, '/'-separated: XenonRecomp crashes on an absolute Windows path.
        await run(job, recompExe, [path.basename(local), slash(path.relative(gen, ctx))], { cwd: gen, env: toolchain.buildEnv(root) },
          (l) => job.quiet(l));
      }
      if (!exists(path.join(gen, 'ppc', 'ppc_recomp_shared.h'))) throw new Error('The recompiler made no code (generated/ppc is empty).');
      saveState(root, o.id, { codeFor: xex });
      return null;
    });

    const B = path.join(T, 'build', 'game');
    await step('build', async () => {
      const args = ['-S', path.join(T, 'game'), '-B', B, '-DCMAKE_BUILD_TYPE=Release', '-DBF_LTO=OFF', ...tc];
      if (T !== S) args.push(`-DROOT=${slash(S)}`);
      job.log('Configuring the game build (also fetches the FSR 3 and DLSS libraries)…');
      await cmake(job, root, args, {}, 'Configuring');
      job.log(`Compiling with ${jobs} parallel jobs. The first build takes a while (20-60 minutes).`);
      await cmake(job, root, ['--build', B, '-j', jobs], {}, 'Compiling');
      if (!exists(path.join(B, o.exe))) throw new Error(`The build made no ${o.exe}.`);
      return null;
    });

    await step('install', async () => {
      const L = layout(root, o.id);
      fs.mkdirSync(L.app, { recursive: true });
      for (const f of [o.exe, 'pbr_shaders.txt', 'amd_fidelityfx_loader_vk.dll', 'amd_fidelityfx_upscaler_vk.dll',
        'amd_fidelityfx_framegeneration_vk.dll', 'nvngx_dlss.dll']) {
        if (exists(path.join(B, f))) fs.copyFileSync(path.join(B, f), path.join(L.app, f));
      }
      for (const d of ['fonts', 'bot_knowledge']) {
        if (exists(path.join(B, d))) fs.cpSync(path.join(B, d), path.join(L.app, d), { recursive: true, force: true });
      }
      // The bots' navigation tool: maps' routes are made with it on this PC.
      try {
        const NB = path.join(S, 'build', 'navgen');
        job.progress(null, 'Building the bots\' navigation tool…');
        await cmake(job, root, ['-S', path.join(S, 'tools', 'navgen'), '-B', NB, '-DCMAKE_BUILD_TYPE=Release', ...tc], {}, 'Configuring');
        await cmake(job, root, ['--build', NB, '-j', jobs], {}, 'navgen');
        fs.copyFileSync(path.join(NB, 'navgen.exe'), path.join(L.app, 'navgen.exe'));
      } catch (e) {
        if (e.cancelled) throw e;
        job.log(`The bots' navigation tool did not build (the game still runs, its bots without routes): ${e.message}`);
      }
      saveState(root, o.id, { builtAt: new Date().toISOString() });
      return null;
    });
  };

  // The game reads its settings from %APPDATA%\BF1943Launcher\settings.json too.
  rec.play = async (root, s, ctx) => {
    const L = layout(root, o.id);
    const st = loadState(root, o.id);
    const exe = path.join(L.app, o.exe);
    if (!exists(exe)) throw new Error(`${rec.title} is not built yet.`);
    if (!st.data || !exists(path.join(st.data, 'default.xex'))) throw new Error('The game files are missing: choose them again and rebuild.');
    fs.mkdirSync(L.user, { recursive: true });
    const env = { ...process.env, BF_PYTHON: toolchain.paths(root).python, BF_MAKE_NAVS: path.join(src(root), 'tools', 'make_navs.py') };
    if (o.id === 'bfbc1') {
      const out = path.join(L.user, 'override', 'dist', 'xenon', 'menu', 'main', 'mainmenu-00.fbrb');
      if (!exists(out)) {
        try {
          await run(ctx.job, toolchain.paths(root).python, ['-I', path.join(tree(root), 'tools', 'bc_menu_patch.py'), '--game', st.data, '--user', L.user],
            { env }, () => {});
        } catch (e) { console.warn('bc_menu_patch:', e.message); }
      }
    }
    const args = ['--game', st.data, '--user', L.user, '--gamertag', s.name || 'Player',
      '--res-scale', s.resolution, '--sharpen', s.upscaling, '--preset', s.preset, '--max-fps', s.frameRate,
      '--window', s.window, '--display', s.display || 'windowed', '--upscale-quality', s.upscaleQuality || 'off'];
    if (s.frameGen === 'on') args.push('--frame-gen');
    if (s.fov && s.fov !== '0') args.push('--fov', s.fov);
    if (s.blood) args.push('--blood');
    if (s.hdr) args.push('--hdr');
    const shadows = { low: ['960', '150'], medium: ['1280', '220'], ultra: ['1600', '450'] }[s.shadowDetail];
    if (shadows && s.preset !== 'stock') args.push('--shadowmap', shadows[0], '--shadow-distance', shadows[1]);
    return { exe, args, cwd: L.app, env };
  };
  rec.folders = (root) => {
    const L = layout(root, o.id);
    return { app: L.app, data: loadState(root, o.id).data, user: L.user, logs: L.logs, source: tree(root) };
  };
  return rec;
}

const bf1943 = xenonGame({
  id: 'bf1943', short: 'BF1943', year: 2009, tree: 'bf1943-recomp', cfg: 'bf1943_config', exe: 'bf1943.exe',
  blurb: 'Wake Island, Coral Sea and Iwo Jima: 24-player Pacific war, recompiled for Windows.',
  source: { label: 'Game package', help: 'Your Battlefield 1943 Xbox 360 package (version 1.06), or default.xex in an unpacked folder.',
    filters: [{ name: 'Game package or default.xex', extensions: ['*'] }] },
});
const bfbc1 = xenonGame({
  id: 'bfbc1', short: 'Bad Company', year: 2008, tree: 'bfbc1-recomp', cfg: 'bfbc1_config', exe: 'bfbc1.exe',
  blurb: 'Haggard, Sweetwater, Redford and Marlowe. Destruction, gold and B-Company\'s war.',
  source: { label: 'Disc image', help: 'Your Battlefield: Bad Company disc image (.iso), or default.xex in an unpacked folder.',
    filters: [{ name: 'Disc image or default.xex', extensions: ['iso', 'xex'] }, { name: 'All files', extensions: ['*'] }] },
});

// ---- Battlefield: Bad Company 2 (ReXGlue) ----

// The portable launcher and Initialize-Sdk.ps1 use one ordered patch list.
function sdkSpec(tree) {
  const file = path.join(tree, 'patches', 'rexglue-sdk.json');
  const spec = readJson(file, null);
  if (!spec || !Array.isArray(spec.patches) || !spec.patches.length ||
      !/^[a-f0-9]{40}$/.test(spec.commit) || !/^[a-f0-9]{40}$/.test(spec.imgui?.commit))
    throw new Error('Missing or invalid ReXGlue revision in ' + file);
  const patches = [...spec.patches, spec.imgui.patch, spec.sdlPatch];
  if (new Set(patches).size !== patches.length || patches.some(n => !/^rexglue-[\w.-]+\.patch$/.test(n)))
    throw new Error('Invalid or duplicate SDK patch in ' + file);
  return spec;
}

function patchesHash(tree) {
  const spec = sdkSpec(tree);
  const h = crypto.createHash('sha256');
  h.update(JSON.stringify(spec));
  for (const n of [...spec.patches, spec.imgui.patch, spec.sdlPatch])
    h.update(fs.readFileSync(path.join(tree, 'patches', n)));
  return h.digest('hex').slice(0, 16);
}

const bfbc2 = (() => {
  const id = 'bfbc2';
  const rec = {
    id, title: GAMES.bfbc2.title, short: 'Bad Company 2', year: 2010,
    blurb: 'Arica Harbor, Valparaiso and Port Valdez. Frostbite 1.5 destruction, on the ReXGlue runtime.',
    tree: 'BFBC2-recomp', trees: ['BFBC2-recomp'],
    tools: ['llvm', 'cmake', 'ninja', 'git', 'python', 'vulkan', 'msvc', 'winsdk'],
    source: { label: 'Disc image', help: 'It has to be the European Limited Edition disc (.iso, or default.xex in an unpacked folder). The USA and Korea discs do not work.',
      filters: [{ name: 'Disc image or default.xex', extensions: ['iso', 'xex'] }, { name: 'All files', extensions: ['*'] }] },
    steps: [
      ['tools', 'Build tools'], ['files', 'Game files'], ['sdk', 'ReXGlue SDK'],
      ['dlc', 'DLC support'], ['code', 'Generate game code'],
      ['build', 'Build the game'], ['install', 'Install'],
    ],
    checkData: (dir) => checkXexIn(id, dir, ['Game.xex', 'Splash.xex']),
  };
  const tree = (root) => path.join(root, 'BFBC2-recomp');
  const sdk = (root) => path.join(root, 'SDK', 'rexglue-sdk');
  const outDir = (root) => path.join(tree(root), 'out', 'build', 'win-amd64-release');
  const configFile = (root) => path.join(layout(root, id).app, 'bfbc2_recomp.toml');

  rec.status = (root) => {
    const L = layout(root, id);
    const st = loadState(root, id);
    return {
      source: exists(tree(root)),
      data: st.data || null,
      dataOk: !!st.data && exists(path.join(st.data, 'default.xex')),
      installed: exists(path.join(L.app, 'bfbc2_recomp.exe')),
      builtAt: st.builtAt || null,
      app: L.app,
    };
  };

  const git = (job, root, args, cwd, okCodes) => run(job, toolchain.paths(root).git, ['-c', 'core.longpaths=true', ...args], { cwd, env: toolchain.buildEnv(root), okCodes },
    (l) => job.quiet(l));
  async function tryGit(job, root, args, cwd) {
    try { await git(job, root, args, cwd); return true; } catch (e) { if (e.cancelled) throw e; return false; }
  }

  // Applies a patch unless it is already in (as Initialize-Sdk.ps1).
  async function applyPatch(job, root, repo, patch) {
    if (await tryGit(job, root, ['apply', '--check', '--ignore-space-change', patch], repo)) {
      await git(job, root, ['apply', '--ignore-space-change', patch], repo);
      job.log(`Applied ${path.basename(patch)}`);
    } else if (await tryGit(job, root, ['apply', '--check', '--reverse', '--ignore-space-change', patch], repo)) {
      job.quiet(`Already applied: ${path.basename(patch)}`);
    } else {
      throw new Error('Cannot apply ' + path.basename(patch) + '. Check the SDK revision and patch order in the build log.');
    }
  }

  // The stamp can outlive the patched SDK files after a manual checkout.
  async function checkNativeSdk(job, root, spec) {
    const name = 'rexglue-v015-native-x-renderer-sdk.patch';
    if (!spec.patches.includes(name))
      throw new Error('BC2 requires ' + name + ' in patches/rexglue-sdk.json.');
    const patch = path.join(tree(root), 'patches', name);
    const dir = sdk(root);
    if (await tryGit(job, root, ['apply', '--check', '--reverse', '--ignore-space-change', patch], dir))
      return;
    // Repair a missing patch only when Git verifies every hunk.
    await applyPatch(job, root, dir, patch);
  }

  // A concurrent CMake restat can fail when replacing an open .ninja_log on Windows.
  async function waitForNinja(job, dir) {
    const lock = path.join(dir, '.ninja_lock');
    if (!exists(lock)) return;
    job.log('Waiting for Ninja to release the BC2 build folder...');
    for (let i = 0; i < 120 && exists(lock); ++i) {
      job.check();
      await new Promise(resolve => setTimeout(resolve, 1000));
    }
    job.check();
    if (exists(lock))
      throw new Error('BC2 build folder still locked. Let the other build finish before retrying. Lock file ' + lock);
  }

  async function ensureSdk(job, root, jobs) {
    const T = tree(root), D = sdk(root);
    const stampFile = path.join(D, '.bfr-sdk.json');
    const REX = sdkSpec(T);
    const want = patchesHash(T);
    if (readJson(stampFile, {}).hash === want && exists(path.join(D, '.git'))) {
      await checkNativeSdk(job, root, REX);
      return 'skip';
    }
    if (!exists(path.join(D, '.git'))) {
      rmrf(D);
      job.log(`Downloading the ReXGlue SDK (${REX.repo})…`);
      job.progress(null, 'Cloning the ReXGlue SDK…');
      await git(job, root, ['clone', '--no-checkout', REX.repo, D], root);
    }
    if (!(await tryGit(job, root, ['cat-file', '-e', `${REX.commit}^{commit}`], D))) await git(job, root, ['fetch', REX.repo, REX.commit], D);
    // A changed patch set starts from the pinned commit again.
    await git(job, root, ['checkout', '--force', '--detach', REX.commit], D);
    await git(job, root, ['clean', '-fdq', '-e', 'thirdparty/'], D);
    const P = path.join(T, 'patches');
    // Report drift before applying any part of the driver patch series.
    const patches = REX.patches.map(n => path.join(P, n));
    await git(job, root, ['apply', '--check', '--ignore-space-change', ...patches], D);
    for (const n of REX.patches) {
      job.check();
      await applyPatch(job, root, D, path.join(P, n));
    }
    await checkNativeSdk(job, root, REX);
    job.log('Downloading the SDK\'s libraries (git submodules)…');
    job.progress(null, 'Downloading the SDK\'s libraries…');
    let list = '';
    await run(job, toolchain.paths(root).git, ['config', '-f', '.gitmodules', '--get-regexp', '^submodule\\..*\\.path$'],
      { cwd: D, env: toolchain.buildEnv(root) }, (l) => { list += l + '\n'; });
    const subs = list.split('\n').map((l) => {
      const [key, p] = l.trim().split(/\s+/);
      return { name: key && key.replace(/^submodule\./, '').replace(/\.path$/, ''), path: p };
    }).filter((s) => s.path && s.path !== 'thirdparty/imgui');
    let n = 0;
    for (const s of subs) {
      job.progress(n++ / subs.length, `Library ${n} of ${subs.length}: ${s.path}`);
      const update = ['submodule', 'update', '--init', '--recursive', '--jobs', String(jobs), '--', s.path];
      if (await tryGit(job, root, update, D)) continue;
      // An interrupted clone leaves a stub that every later update fails on; start that library over.
      job.log(`Re-downloading ${s.path} (the previous download was incomplete)…`);
      rmrf(path.join(D, ...s.path.split('/')));
      rmrf(path.join(D, '.git', 'modules', ...s.name.split('/')));
      await git(job, root, update, D);
    }
    const sdl = path.join(D, 'thirdparty', 'sdl3');
    if (exists(path.join(P, REX.sdlPatch)) && exists(sdl)) await applyPatch(job, root, sdl, path.join(P, REX.sdlPatch));
    const imgui = path.join(D, 'thirdparty', 'imgui');
    if (!exists(path.join(imgui, '.git'))) {
      rmrf(imgui);
      job.progress(null, 'Downloading Dear ImGui (docking)…');
      await git(job, root, ['clone', '--branch', REX.imgui.branch, REX.imgui.repo, imgui], D);
      await tryGit(job, root, ['submodule', 'absorbgitdirs', 'thirdparty/imgui'], D);
    }
    if (!(await tryGit(job, root, ['cat-file', '-e', `${REX.imgui.commit}^{commit}`], imgui))) await git(job, root, ['fetch', 'origin', REX.imgui.branch], imgui);
    await git(job, root, ['checkout', '--force', '--detach', REX.imgui.commit], imgui);
    if (exists(path.join(P, REX.imgui.patch))) await applyPatch(job, root, imgui, path.join(P, REX.imgui.patch));
    writeJson(stampFile, { hash: want, commit: REX.commit, at: new Date().toISOString() });
    return null;
  }

  // NativeXRenderer's DiligentCore, which Git does not keep with this project. CMake applies NativeXRenderer's
  // changes to it (third_party/native_x_renderer/cmake/apply_diligent_patches.cmake). One that is there is left alone.
  const DILIGENT = { repo: 'https://github.com/DiligentGraphics/DiligentCore.git', commit: '074060cfd1db73064d7a18cf40df86af6531520c' };
  async function ensureDiligent(job, root) {
    const D = path.join(tree(root), 'third_party', 'native_x_renderer', 'thirdparty', 'diligent-core');
    const libs = ['SPIRV-Cross', 'SPIRV-Headers', 'SPIRV-Tools', 'Vulkan-Headers', 'glslang', 'googletest', 'volk', 'xxHash'];
    const filled = (dir) => { try { return fs.readdirSync(dir).some((n) => n !== '.git'); } catch { return false; } };
    const missing = () => libs.filter((n) => !filled(path.join(D, 'ThirdParty', n)));
    if (exists(path.join(D, '.git')) && exists(path.join(D, 'CMakeLists.txt')) && !missing().length) return 'skip';
    job.log(`Downloading DiligentCore for the renderer (${DILIGENT.repo})…`);
    job.progress(null, 'Downloading DiligentCore…');
    if (!exists(path.join(D, '.git')) || !(await tryGit(job, root, ['cat-file', '-e', `${DILIGENT.commit}^{commit}`], D))) {
      rmrf(D);
      fs.mkdirSync(path.dirname(D), { recursive: true });
      // Line ends as in the repository: the changes are applied to them.
      await git(job, root, ['clone', '-c', 'core.autocrlf=false', '-c', 'core.longpaths=true', '--no-checkout', DILIGENT.repo, D], root);
    }
    await git(job, root, ['checkout', '--force', '--detach', DILIGENT.commit], D);
    let n = 0;
    const left = missing();
    for (const name of left) {
      job.check();
      job.progress(n++ / left.length, `DiligentCore's library ${n} of ${left.length}: ${name}`);
      const update = ['submodule', 'update', '--init', '--depth', '1', '--', `ThirdParty/${name}`];
      if (await tryGit(job, root, update, D)) continue;
      // An interrupted download: that library starts over.
      rmrf(path.join(D, 'ThirdParty', name));
      rmrf(path.join(D, '.git', 'modules', 'ThirdParty', name));
      await git(job, root, update, D);
    }
    return null;
  }

  // BFBC2-recomp\game: the manifest reads game/Default.xex etc. A junction to the game files.
  function linkGame(root, data) {
    const link = path.join(tree(root), 'game');
    let st = null;
    try { st = fs.lstatSync(link); } catch { /* none */ }
    if (st) {
      if (st.isSymbolicLink()) {
        let cur = null;
        try { cur = fs.realpathSync(link); } catch { /* broken */ }
        if (cur && path.resolve(cur).toLowerCase() === path.resolve(data).toLowerCase()) return;
        fs.unlinkSync(link);
      } else if (path.resolve(link).toLowerCase() === path.resolve(data).toLowerCase()) {
        return;
      } else if (fs.readdirSync(link).length === 0) {
        fs.rmdirSync(link);
      } else {
        throw new Error(`${link} already has other game files in it. Move it away, or choose that folder as your game files.`);
      }
    }
    fs.symlinkSync(path.resolve(data), link, 'junction');
  }

  // F1 and the hook implementations build even when the generated game code
  // has no calls to them. Check the sources CMake actually compiles, ignoring
  // declarations and leftover chunks from older versions of the game.
  async function missingGameplayHook(T, hasDlc) {
    for (const module of hasDlc ? ['game', 'gamedlc'] : ['game']) {
      const dir = path.join(T, 'generated', module);
      const list = path.join(dir, 'sources.cmake');
      if (!exists(list)) return `generated/${module}/sources.cmake`;
      const sources = await fs.promises.readFile(list, 'utf8');
      const pending = new Set(['Bfbc2FrameTiming', 'Bfbc2MouseLook']);
      for (const [file] of sources.matchAll(/bfbc2_recomp_recomp\.\d+\.cpp/g)) {
        const source = path.join(dir, file);
        if (!exists(source)) return `generated/${module}/${file}`;
        const code = await fs.promises.readFile(source);
        for (const hook of pending) {
          if (code.includes(`${hook}(ctx.`)) pending.delete(hook);
        }
        if (!pending.size) break;
      }
      if (pending.size) return `${module} calls to ${[...pending].join(', ')}`;
    }
    return null;
  }

  function codegenHash(root, data) {
    const T = tree(root);
    const h = crypto.createHash('sha256');
    h.update(patchesHash(T));
    const files = [path.join(T, 'bfbc2_recomp_manifest.toml')];
    for (const d of ['config', path.join('config', 'dlc'), path.join('config', 'plugins')]) {
      try { for (const f of fs.readdirSync(path.join(T, d)).sort()) files.push(path.join(T, d, f)); } catch { /* */ }
    }
    for (const f of files) { try { h.update(fs.readFileSync(f)); } catch { /* */ } }
    for (const x of ['Default.xex', 'Game.xex', 'Splash.xex']) {
      const f = findCi(data, x);
      if (f) h.update(`${x}:${fs.statSync(f).size}`);
    }
    const dx = dlc.xexSha(path.join(T, DLC_XEX));
    if (dx) h.update(`dlc:${dx}`);
    const px = dlc.xexSha(path.join(T, PLUGIN_XEX));
    if (px) h.update(`plugin:${px}`);
    return h.digest('hex').slice(0, 16);
  }

  // Bad Company 2's downloadable content brings its own game.xex, which Default.xex runs in
  // place of the disc's one when the pack is on. "DLC support" translates the newest pack's
  // program as a second game.xex module (told apart by its entry point, game.xex#<entry>),
  // using the function hints in config\dlc\<entry>.toml.
  // The code generator only loads modules from inside the game folder (the "game" junction).
  const DLC_XEX = path.join('game', 'recomp-dlc', 'GameDlc.xex');
  const DLC_BEGIN = '# BEGIN launcher DLC module';
  const DLC_END = '# END launcher DLC module';
  // PS Restored's plugin, translated with Title Update 6's program (game_03.xex, entry 83201AC8),
  // which it patches. The game loads this copy, so the code always fits the file.
  const PLUGIN_XEX = path.join('game', 'plugins', 'PsRestored.xex');
  const PLUGIN_BEGIN = '# BEGIN launcher PS Restored module';
  const PLUGIN_END = '# END launcher PS Restored module';
  const PLUGIN_ENTRY = 0x83201AC8;

  function setPluginModule(root, on) {
    const T = tree(root);
    const mf = path.join(T, 'bfbc2_recomp_manifest.toml');
    let text = fs.readFileSync(mf, 'utf8').replace(/\r\n/g, '\n');
    const a = text.indexOf(PLUGIN_BEGIN), z = text.indexOf(PLUGIN_END);
    if (a >= 0 && z > a) text = text.slice(0, a).replace(/\n+$/, '\n') + text.slice(z + PLUGIN_END.length).replace(/^\n+/, '');
    text = text.replace(/\n+$/, '\n');
    if (on) {
      text += `\n${PLUGIN_BEGIN} (written by BF Recomp Launcher's DLC support step)\n[[modules]]\n`
        + `guest_path = "game:/plugins/psrestored-bfbc2.xex"\nfile_path = "${PLUGIN_XEX.replace(/\\/g, '/')}"\n`
        + `out_directory_path = "generated/psrestored"\nincludes = [\n    "config/plugins/psrestored.toml",\n]\n${PLUGIN_END}\n`;
    }
    fs.writeFileSync(mf, text);
  }

  // Adds the installed plugin to the build when the build runs Title Update 6's program.
  function preparePlugin(job, root, entry) {
    const T = tree(root);
    const src = dlc.pluginXex(root, id);
    if (!src || entry !== PLUGIN_ENTRY) {
      if (src) job.log('PS Restored\'s plugin is installed, but it needs Title Update 6 with Update 3; building without it.');
      setPluginModule(root, false);
      rmrf(path.join(T, PLUGIN_XEX));
      rmrf(path.join(T, 'generated', 'psrestored'));
      return;
    }
    const dest = path.join(T, PLUGIN_XEX);
    if (dlc.xexSha(dest) !== dlc.xexSha(src)) {
      fs.mkdirSync(path.dirname(dest), { recursive: true });
      fs.copyFileSync(src, dest);
    }
    setPluginModule(root, true);
    job.log('Adding PS Restored\'s plugin to the build.');
  }

  function xexEntry(file) {
    const b = fs.readFileSync(file);
    if (b.toString('latin1', 0, 4) !== 'XEX2') throw new Error(`${file} is not an Xbox 360 program.`);
    const n = b.readUInt32BE(0x14);
    for (let i = 0; i < n; i++) {
      const o = 0x18 + i * 8;
      if (b.readUInt32BE(o) === 0x00010100) return b.readUInt32BE(o + 4);
    }
    throw new Error(`${file} has no entry point.`);
  }

  function setDlcModule(root, entry) {
    const T = tree(root);
    const mf = path.join(T, 'bfbc2_recomp_manifest.toml');
    let text = fs.readFileSync(mf, 'utf8').replace(/\r\n/g, '\n');
    const a = text.indexOf(DLC_BEGIN), z = text.indexOf(DLC_END);
    if (a >= 0 && z > a) text = text.slice(0, a).replace(/\n+$/, '\n') + text.slice(z + DLC_END.length).replace(/^\n+/, '');
    text = text.replace(/\n+$/, '\n');
    if (entry != null) {
      const e = entry.toString(16).padStart(8, '0');
      text += `\n${DLC_BEGIN} (written by BF Recomp Launcher's DLC support step)\n[[modules]]\n`
        + `guest_path = "game:/game.xex#${e}"\nfile_path = "${DLC_XEX.replace(/\\/g, '/')}"\n`
        + `out_directory_path = "generated/gamedlc"\nincludes = [\n    "config/dlc/${e}.toml",\n]\n${DLC_END}\n`;
    }
    fs.writeFileSync(mf, text);
  }

  // Returns the SHA-256 of the pack program the build will support, or null for none.
  function prepareDlc(job, root) {
    const T = tree(root);
    const n = dlc.newestXex(root, id);
    rmrf(path.join(T, 'dlc'));
    const off = (why) => {
      if (why) job.log(why);
      setDlcModule(root, null);
      rmrf(path.join(T, DLC_XEX));
      rmrf(path.join(T, 'generated', 'gamedlc'));
      preparePlugin(job, root, null);
      return null;
    };
    if (!n) return off('No downloadable content with its own program is installed; building the disc game only.');
    const entry = xexEntry(n.xex);
    const e = entry.toString(16).padStart(8, '0');
    if (!exists(path.join(T, 'config', 'dlc', `${e}.toml`))) {
      return off(`${n.pack.name}'s program (entry point 0x${e.toUpperCase()}) has no translation hints in BFBC2-recomp\\config\\dlc yet, so the game is built without it and the pack stays off.`);
    }
    const sha = dlc.xexSha(n.xex);
    const dest = path.join(T, DLC_XEX);
    if (dlc.xexSha(dest) !== sha) {
      fs.mkdirSync(path.dirname(dest), { recursive: true });
      fs.copyFileSync(n.xex, dest);
    }
    setDlcModule(root, entry);
    job.log(`Adding ${n.pack.name}${n.titleUpdate ? ' with Title Update 6' : ''} (Update ${n.pack.update}, game.xex#${e}) to the build.`);
    preparePlugin(job, root, entry);
    return sha;
  }

  rec.install = async (root, job, step, opts) => {
    const T = tree(root), B = outDir(root);
    if (!exists(T)) throw new Error(`The BFBC2-recomp folder is missing from ${root}.`);
    const jobs = toolchain.buildJobs(opts.jobs);
    await step('tools', () => toolchain.ensure(job, root, rec.tools));
    const data = await step('files', () => prepareFiles(job, root, rec, opts.source));
    await step('sdk', async () => {
      await waitForNinja(job, B);
      const sdkDone = await ensureSdk(job, root, Math.min(jobs, 8));
      const diligentDone = await ensureDiligent(job, root);
      return sdkDone === 'skip' && diligentDone === 'skip' ? 'skip' : null;
    });
    // The SDK Vulkan renderer's BC2 shaders are compiled by CMake when it needs them
    // (cmake/bc2_graphics.cmake); NativeXRenderer does not use them.
    linkGame(root, data);
    const dlcSha = await step('dlc', () => prepareDlc(job, root));

    const tc = toolchain.cmakeToolArgs(root, { cl: false });
    const configureOnce = (label) => cmake(job, root, ['--preset', 'win-amd64-release', `-DREXSDK_DIR=${slash(sdk(root))}`,
      '-DBFBC2_ENABLE_REGPU=OFF', '-DBFBC2_GRAPHICS_PACK=OFF',
      `-DPython3_EXECUTABLE=${slash(toolchain.paths(root).python)}`,
      ...tc], { cwd: T }, label);
    const configure = async (label) => {
      for (let attempt = 0; ; ++attempt) {
        await waitForNinja(job, B);
        try {
          return await configureOnce(label);
        } catch (err) {
          if (err.cancelled || attempt >= 2 ||
              !/ninja: error: failed recompaction: Permission denied/i.test(err.output || '')) throw err;
          job.log('Ninja could not replace its log. Retrying configuration after a short delay...');
          await new Promise(resolve => setTimeout(resolve, 1500 * (attempt + 1)));
          job.check();
        }
      }
    };

    await step('code', async () => {
      const stamp = path.join(T, 'generated', '.bfr-codegen.json');
      if (readJson(stamp, {}).hash === codegenHash(root, data) &&
          exists(path.join(T, 'generated', 'default', 'sources.cmake'))) {
        const missing = await missingGameplayHook(T, dlcSha);
        if (!missing) return 'skip';
        job.log(`Cached game code is missing ${missing}. Regenerating…`);
      }
      job.log('Configuring the ReXGlue SDK…');
      await configure('Configuring');
      job.log('Building the code generator (rexglue)…');
      await cmake(job, root, ['--build', B, '-j', String(jobs), '--target', 'rexglue'], { cwd: T }, 'Code generator');
      const progs = `Default.xex, Game.xex, Splash.xex${dlcSha ? ' and the DLC\'s game.xex' : ''}`;
      job.log(`Generating the game's code from ${progs} (${dlcSha ? '15-30' : '5-15'} minutes; it shows no progress until it's done)…`);
      // rexglue prints nothing while it works, so show the time spent instead.
      const t0 = Date.now();
      const tick = () => {
        const s = Math.floor((Date.now() - t0) / 1000);
        job.progress(null, `Generating the game code (${progs})… ${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')} elapsed`);
      };
      tick();
      const timer = setInterval(tick, 1000);
      try {
        // Generating all modules takes minutes. Never stamp or compile output
        // from an older hook configuration if the inputs changed meanwhile.
        for (let attempt = 0; ; attempt++) {
          const hash = codegenHash(root, data);
          await cmake(job, root, ['--build', B, '--target', 'bfbc2_recomp_codegen'], { cwd: T }, 'Generating');
          if (!exists(path.join(T, 'generated', 'default', 'sources.cmake'))) throw new Error('Code generation made no generated/default/sources.cmake.');
          const missing = await missingGameplayHook(T, dlcSha);
          if (hash !== codegenHash(root, data)) {
            if (attempt) throw new Error('BC2 inputs changed again during generation. Rebuild once edits are complete.');
            job.log('BC2 inputs changed during generation. Regenerating with the latest settings…');
            continue;
          }
          if (missing) throw new Error(`Generated BC2 code is missing ${missing}. Check the hook addresses for this game version.`);
          job.log(`Found frame timing and mouse calls in ${dlcSha ? 'Game and GameDlc' : 'Game'}.`);
          writeJson(stamp, { hash, at: new Date().toISOString() });
          break;
        }
      } finally {
        clearInterval(timer);
      }
      return null;
    });

    await step('build', async () => {
      job.log('Configuring the game build…');
      await configure('Configuring');
      job.log(`Compiling with ${jobs} parallel jobs. The first build takes a while (30-90 minutes).`);
      await cmake(job, root, ['--build', B, '-j', String(jobs)], { cwd: T }, 'Compiling');
      if (!exists(path.join(B, 'bfbc2_recomp.exe'))) throw new Error('The build made no bfbc2_recomp.exe.');
      return null;
    });

    await step('install', async () => {
      const L = layout(root, id);
      fs.mkdirSync(L.app, { recursive: true });
      for (const f of fs.readdirSync(B)) {
        if (!/\.(exe|dll)$/i.test(f) && f !== 'recomplauncher.json') continue;
        // Windows keeps a program that has just ended for a moment longer.
        for (let tries = 0; ; ++tries) {
          try {
            fs.copyFileSync(path.join(B, f), path.join(L.app, f));
            break;
          } catch (e) {
            if (!['EBUSY', 'EPERM', 'EACCES'].includes(e.code)) throw e;
            if (tries >= 10) throw new Error(`${f} is still running. Close the game, and stop your own server in it (Host game), then press the button again. If neither is open, end ${f} in the Task Manager.`);
            await new Promise((done) => setTimeout(done, 500));
          }
        }
      }
      for (const f of ['recomplauncher.json', 'THIRD_PARTY_NOTICES.txt']) {
        if (exists(path.join(T, f))) fs.copyFileSync(path.join(T, f), path.join(L.app, f));
      }
      writeToml(root, {});
      saveState(root, id, { builtAt: new Date().toISOString(), dlcXex: dlcSha || null });
      // The build now runs the newest pack's program: switch that pack on (and anything it can't run off).
      dlc.enableBuilt(root, id);
      return null;
    });
  };

  // recomplauncher.json: the game's own description of its settings.
  rec.manifest = (root) => readJson(path.join(tree(root), 'recomplauncher.json'), null)
    || readJson(path.join(layout(root, id).app, 'recomplauncher.json'), null);

  // The UI uses the original BC2 option IDs. ReXGlue 0.15 saves nested
  // tables (including F1 edits) and reads a single numeric frame limit.
  const keys = {
    game_data_root: 'title.game_root', fullscreen: 'ui.fullscreen', resolution: 'ui.resolution',
    monitor: 'ui.monitor', vsync: 'gpu.vsync', gpu_backend: 'gpu.driver',
    draw_resolution_scale_x: 'gpu.resolution_scale_x', draw_resolution_scale_y: 'gpu.resolution_scale_y',
    anisotropic_override: 'gpu.anisotropic_override', mnk_mode: 'hid.mnk_mode',
    mnk_sensitivity: 'hid.mnk_sensitivity', audio_mute: 'apu.mute',
    d3d12_submit_on_primary_buffer_end: 'gpu.d3d12.submit_on_primary_buffer_end',
    vulkan_pipeline_creation_threads: 'gpu.vulkan.pipeline_creation_threads',
    show_fps_counter: 'bfbc2.show_fps_counter', bfbc2_realtime_frames: 'bfbc2.bfbc2_realtime_frames',
    skip_splash: 'bfbc2.skip_splash', bfbc2_fov: 'bfbc2.bfbc2_fov', bfbc2_icon_size: 'bfbc2.bfbc2_icon_size',
    bfbc2_camera_shake: 'bfbc2.bfbc2_camera_shake',
    bfbc2_shadows: 'bfbc2.bfbc2_shadows', bfbc2_nice_shadows: 'bfbc2.bfbc2_nice_shadows',
    bfbc2_shadow_distance: 'bfbc2.bfbc2_shadow_distance',
    bfbc2_motion_blur: 'bfbc2.bfbc2_motion_blur',
    bfbc2_foreground_blur: 'bfbc2.bfbc2_foreground_blur',
    bfbc2_plant_wind: 'bfbc2.bfbc2_plant_wind',
    bfbc2_fog: 'bfbc2.bfbc2_fog',
    bfbc2_clouds: 'bfbc2.bfbc2_clouds',
    bfbc2_sky: 'bfbc2.bfbc2_sky',
    bfbc2_sun: 'bfbc2.bfbc2_sun',
    bfbc2_precipitation: 'bfbc2.bfbc2_precipitation',
    bfbc2_menu_fps: 'bfbc2.bfbc2_menu_fps', bfbc2_gpu_system: 'bfbc2.bfbc2_gpu_system',
    bfbc2_brightness: 'native_x_renderer.midtone_brightness',
    bfbc2_native_keys: 'bfbc2.bfbc2_native_keys', bfbc2_vehicle_mnk: 'bfbc2.bfbc2_vehicle_mnk',
    bfbc2_vehicle_mouse_sensitivity: 'bfbc2.bfbc2_vehicle_mouse_sensitivity',
    bfbc2_vehicle_invert_y: 'bfbc2.bfbc2_vehicle_invert_y',
    mnk_capture_mouse: 'bfbc2.mnk_capture_mouse', mnk_raw_aim: 'bfbc2.mnk_raw_aim',
    mnk_ads_sensitivity: 'bfbc2.mnk_ads_sensitivity', mnk_invert_y: 'bfbc2.mnk_invert_y',
  };
  for (const k of ['bfbc2_dx_map_warmup', 'bfbc2_dx_dlss', 'bfbc2_dx_quality', 'bfbc2_dx_sharpness', 'bfbc2_dx_dlssg',
    'bfbc2_dx_adaptive_fg', 'bfbc2_vk_upscaler', 'bfbc2_vk_quality', 'bfbc2_vk_readback', 'bfbc2_vk_sharpness',
    'bfbc2_vk_dlssg', 'bfbc2_vk_fsr3fg']) keys[k] = 'bfbc2.' + k;
  for (const k of ['present_letterbox', 'present_dither', 'swap_post_effect', 'native_2x_msaa',
    'texture_cache_memory_limit_hard', 'texture_cache_memory_limit_soft', 'async_shader_compilation'])
    keys[k] = 'gpu.xenos.' + k;
  keys['native_x_renderer'] = 'native_x_renderer.enabled';
  for (const k of ['native_x_renderer_antialiasing', 'native_x_renderer_dlss_model',
    'native_x_renderer_frame_generation', 'native_x_renderer_scaling', 'native_x_renderer_sharpness',
    'native_x_renderer_resolution_scale', 'native_x_renderer_scene_scale', 'native_x_renderer_ao',
    'native_x_renderer_ao_radius', 'native_x_renderer_ao_strength', 'native_x_renderer_ao_bright',
    'native_x_renderer_ao_resolution', 'native_x_renderer_ao_denoise',
    'native_x_renderer_ao_denoise_blur', 'native_x_renderer_ao_noise_moves',
    'native_x_renderer_ao_spare_translucent',
    'native_x_renderer_look', 'native_x_renderer_picture_gamma', 'native_x_renderer_picture_brightness',
    'native_x_renderer_texture_lod_bias', 'native_x_renderer_upscaler_lod_bias',
    'native_x_renderer_shadow_scale', 'native_x_renderer_shadow_lift', 'native_x_renderer_film_grain',
    'native_x_renderer_present_mode', 'native_x_renderer_window_present_mode'])
    keys[k] = k.replace(/^native_x_renderer_/, 'native_x_renderer.');

  function configLines(root) {
    try { return fs.readFileSync(configFile(root), 'utf8').replace(/^\uFEFF/, '').split(/\r?\n/); }
    catch (e) { if (e.code !== 'ENOENT') throw e; return []; }
  }
  function fields(lines) {
    const found = new Map();
    let table = '';
    lines.forEach((line, index) => {
      const header = /^\s*\[([^\]]+)\]/.exec(line);
      if (header) { table = header[1].trim() + '.'; return; }
      const m = /^\s*([\w.-]+)\s*=\s*("(?:\\.|[^"\\])*"|'[^']*'|[^#]*?)\s*(?:#.*)?$/.exec(line);
      if (m) found.set(table + m[1], { index, value: m[2][0] === "'" ? JSON.stringify(m[2].slice(1,-1)) : m[2] });
    });
    return found;
  }
  function readToml(root) {
    const all = fields(configLines(root)), out = {};
    for (const [key, field] of all) if (!key.includes('.')) out[key] = field.value;
    for (const [k, full] of Object.entries(keys)) if (all.has(full)) out[k] = all.get(full).value;
    if (out.gpu_backend === '"any"') out.gpu_backend = '"auto"';
    if (out.draw_resolution_scale_x) out.resolution_scale = out.draw_resolution_scale_x;
    if (all.has('gpu.frame_limit')) {
      const rate = Number(all.get('gpu.frame_limit').value);
      out.d3d12_present_frame_limiter = String(rate > 0);
      if (rate > 0) out.d3d12_present_frame_limiter_fps = rate.toFixed(1);
    }
    return out;
  }
  function writeToml(root, values) {
    const file = configFile(root), cfg = rec.manifest(root)?.config?.[0] || {};
    let lines = configLines(root);
    const all = fields(lines), set = { ...(!lines.length ? cfg.new || {} : {}), ...values };
    const st = loadState(root, id);
    if (st.data) set.game_data_root = JSON.stringify(path.resolve(st.data));
    // Retire migrated flat keys so they cannot override later F1 saves.
    const remove = new Set(), pending = new Map();
    // NativeXRenderer is the only renderer. A new installation used to start with the SDK's Direct3D 12 one at 720p.
    // What the file does not name is the program's own (bfbc2_standard_settings.cpp).
    const has = (key) => all.get(key) ?? all.get(keys[key]);
    if (has('gpu_backend')?.value === '"d3d12"') {
      set.gpu_backend = '"auto"';
      set.native_x_renderer = 'true';
      if (has('resolution')?.value === '"720p"') remove.add(has('resolution').index);  // the display's own
    }
    const scale = set.resolution_scale ?? all.get('resolution_scale')?.value;
    if (scale != null) {
      for (const axis of ['draw_resolution_scale_x', 'draw_resolution_scale_y']) {
        if (!(axis in set) && ('resolution_scale' in set || (!all.has(axis) && !all.has(keys[axis]))))
          set[axis] = scale;
      }
    }
    for (const [k, full] of Object.entries(keys)) {
      if (all.has(k)) {
        remove.add(all.get(k).index);
        if (!all.has(full) && !(k in set)) set[k] = all.get(k).value;
      }
      if (k in set) pending.set(full, k === 'gpu_backend' && set[k] === '"auto"' ? '"any"' : set[k]);
    }
    const enabled = 'd3d12_present_frame_limiter', rate = enabled + '_fps';
    if (enabled in set || rate in set || (!all.has('gpu.frame_limit') && all.has(enabled))) {
      const old = readToml(root);
      pending.set('gpu.frame_limit', (set[enabled] ?? old[enabled]) === 'true'
        ? (set[rate] ?? old[rate] ?? '120.0') : '0.0');
    }
    for (const k of [enabled, rate, 'resolution_scale']) if (all.has(k)) remove.add(all.get(k).index);
    const additions = new Map();
    for (const [full, value] of pending) {
      const split = full.lastIndexOf('.'), section = full.slice(0, split), name = full.slice(split + 1);
      if (all.has(full)) {
        const i = all.get(full).index;
        lines[i] = lines[i].split('=')[0].trimEnd() + ' = ' + value;
      } else {
        if (!additions.has(section)) additions.set(section, []);
        additions.get(section).push(name + ' = ' + value);
      }
    }
    lines = lines.filter((_, i) => !remove.has(i));
    for (const [section, entries] of additions) {
      const i = lines.findIndex(l => l.trim().split('#')[0].trim() === '[' + section + ']');
      if (i >= 0) lines.splice(i + 1, 0, ...entries);
      else lines.push('', '[' + section + ']', ...entries);
    }
    while (lines.length && !lines[lines.length - 1].trim()) lines.pop();
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, lines.join('\n') + '\n');
  }
  rec.readSettings = (root) => readToml(root);
  rec.writeSettings = (root, values) => writeToml(root, values);

  // Local emulated player name (15 characters, letters,
  // digits and spaces) and a stable online XUID made from it (0x0009 prefix).
  function liveIdentity(name) {
    const tag = String(name || '').replace(/[^A-Za-z0-9 ]/g, '').trim().slice(0, 15) || 'Player';
    const h = crypto.createHash('sha1').update(tag.toLowerCase()).digest('hex').slice(0, 12).toUpperCase();
    return { tag, xuid: `0009${h}` };
  }

  // 0.8 used a fixed offline ID before it derived IDs from launcher names.
  // Keep the package and its header under the same ID that created them.
  const profileId = /^(?:0009[0-9A-F]{12}|B13E07DFF9AB6772|B13EBABEBABEBABE)$/;
  const saveFile = path.join('454108A8', '00000001', 'PROF_SAVE', 'PROF_SAVE');
  const headerFile = path.join('454108A8', 'Headers', '00000001', 'PROF_SAVE.header');
  function saveInfo(dir) {
    const xuid = path.basename(dir).toUpperCase();
    if (!profileId.test(xuid)) return null;
    const file = path.join(dir, saveFile);
    if (!exists(file)) return null;
    const info = fs.lstatSync(file);
    if (!info.isFile() || !info.size) return null;
    return { dir, xuid, date: info.mtime };
  }
  rec.listSaves = (dir) => {
    const one = saveInfo(dir);
    if (one) return [one];
    return fs.readdirSync(dir, { withFileTypes: true })
      .filter(e => e.isDirectory() && profileId.test(e.name.toUpperCase()))
      .map(e => saveInfo(path.join(dir, e.name))).filter(Boolean)
      .sort((a, b) => b.date - a.date);
  };
  rec.chooseSave = (root, name, source) => {
    const key = liveIdentity(name).xuid;
    const bindings = { ...loadState(root, id).saveProfiles };
    if (!source) {
      delete bindings[key];
    } else {
      const info = saveInfo(source);
      if (!info) throw new Error('The selected BC2 save is missing or empty.');
      const dest = path.join(layout(root, id).user, info.xuid);
      const same = exists(dest) && fs.realpathSync(dest) === fs.realpathSync(source);
      if (!same) {
        // Copy just the save and optional content header. Never import the
        // public DLC mount, cache, or any other profile or executable.
        const files = exists(path.join(source, headerFile)) ? [headerFile, saveFile] : [saveFile];
        if (exists(path.join(dest, saveFile)) || exists(path.join(dest, headerFile)))
          throw new Error('That profile already has local data. Select the local userdata folder to use it. No files were replaced.');
        const created = [];
        try {
          for (const file of files) {
            const from = path.join(source, file), to = path.join(dest, file);
            if (!fs.lstatSync(from).isFile()) throw new Error('Unexpected BC2 save file type.');
            fs.mkdirSync(path.dirname(to), { recursive: true });
            fs.copyFileSync(from, to, fs.constants.COPYFILE_EXCL);
            created.push(to);
          }
        } catch (error) {
          for (const file of created) fs.unlinkSync(file);
          throw error;
        }
      }
      bindings[key] = info.xuid;
    }
    saveState(root, id, { saveProfiles: bindings });
    return bindings[key] || key;
  };

  rec.play = async (root, s = {}) => {
    const L = layout(root, id);
    const exe = path.join(L.app, 'bfbc2_recomp.exe');
    if (!exists(exe)) throw new Error('Bad Company 2 is not built yet.');
    const st = loadState(root, id);
    if (!st.data || !exists(path.join(st.data, 'default.xex'))) throw new Error('The game files are missing: choose them again.');
    dlc.checkPlayable(root, id);
    dlc.syncLicenses(root, id);
    writeToml(root, {});
    fs.mkdirSync(L.user, { recursive: true });
    const m = rec.manifest(root) || {};
    const fill = (a) => a.replace(/\{data\}/g, L.user).replace(/\{install\}/g, L.app);
    const args = ((m.start && m.start.args) || ['--bfbc2.normal_frontend_settings=true',
      '--app.user_root={data}', '--gpu.xenos.async_shader_compilation=false']).map(fill);
    // Preserve the portable app, title and profile locations across SDK upgrades.
    const who = liveIdentity(s.name);
    const selected = st.saveProfiles?.[who.xuid];
    if (selected && profileId.test(selected)) {
      if (!saveInfo(path.join(L.user, selected)))
        throw new Error('Selected BC2 save is missing. Choose a save or reset the selection in Folders.');
      who.xuid = selected;
    }
    args.push(`--app.root=${L.app}`, `--app.config_file=${configFile(root)}`,
      `--title.game_root=${st.data}`, '--bfbc2.user_live_signed_in=true',
      `--bfbc2.user_profile_name=${who.tag}`, `--bfbc2.user_profile_xuid=${who.xuid}`);
    return { exe, args, cwd: L.app, env: process.env };
  };
  rec.folders = (root) => {
    const L = layout(root, id);
    return { app: L.app, data: loadState(root, id).data, user: L.user, logs: path.join(L.app, 'logs'), source: tree(root) };
  };
  rec.clearCache = (root) => rmrf(path.join(layout(root, id).user, 'cache'));
  return rec;
})();

const list = [bf1943, bfbc1, bfbc2];
const byId = Object.fromEntries(list.map((g) => [g.id, g]));

module.exports = { list, byId, layout, loadState, saveState };
