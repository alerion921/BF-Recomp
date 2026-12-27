// Build only the native launcher. No disc, generated code or configured game build required.
'use strict';
const fs = require('fs');
const path = require('path');
const { Job, run, sha256File, slash } = require('./lib/util');
const tools = require('./lib/toolchain');
const root = path.resolve(__dirname, '..');
const build = path.join(root, 'out', 'launcher');
const job = new Job(({ log }) => { if (log) console.log(log); });

async function main() {
  fs.mkdirSync(build, { recursive: true });
  await tools.ensure(job, root, ['llvm', 'cmake', 'ninja', 'git', 'msvc', 'winsdk']);
  const { git, cmake } = tools.paths(root);
  const env = tools.buildEnv(root);
  const invoke = (exe, args, cwd = build) => run(job, exe, args, { cwd, env });

  // Keep the launcher's dependency separate from SDK resets during game updates.
  const { imgui } = require('../BFBC2-recomp/patches/rexglue-sdk.json');
  const patch = path.join(root, 'BFBC2-recomp', 'patches', imgui.patch);
  const source = path.join(build, 'imgui-' + imgui.commit + '-' + (await sha256File(patch)).slice(0, 12));
  const ready = path.join(source, '.ready');
  if (!fs.existsSync(ready)) {
    const local = path.join(root, 'SDK', 'rexglue-sdk', 'thirdparty', 'imgui');
    const tmp = fs.mkdtempSync(path.join(build, 'fetch-'));
    await invoke(git, ['init', '-q'], tmp);
    await invoke(git, ['config', 'core.autocrlf', 'false'], tmp);
    const fetch = repo => invoke(git, ['fetch', '--depth=1', repo, imgui.commit], tmp);
    if (fs.existsSync(path.join(local, '.git'))) await fetch(local).catch(() => fetch(imgui.repo));
    else await fetch(imgui.repo);
    await invoke(git, ['checkout', '--detach', imgui.commit], tmp);
    await invoke(git, ['apply', '--ignore-space-change', patch], tmp);
    fs.writeFileSync(path.join(tmp, '.ready'), imgui.commit);
    fs.renameSync(tmp, source);
  }
  await invoke(cmake, ['-S', path.join(__dirname, 'starter'), '-B', build,
    '-DCMAKE_BUILD_TYPE=Release', '-D_bc2_imgui=' + slash(source), ...tools.cmakeToolArgs(root, { cl: false })]);
  await invoke(cmake, ['--build', build, '-j', String(tools.buildJobs('auto')), '--target', 'bfbc2_starter']);
  const exe = 'BFBC2Remastered.exe';
  const built = path.join(build, 'starter', exe), dest = path.join(root, exe);
  if (!fs.existsSync(dest) || (await sha256File(dest)) !== (await sha256File(built))) fs.copyFileSync(built, dest);
  job.log('Launcher ready at ' + dest);
}

main().catch(err => { console.error(err.message); process.exitCode = 1; }).finally(() => job.close());
