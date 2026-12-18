// npm run check: loads every module and checks the pieces the launcher relies on
// (no downloads, no builds).
'use strict';
const fs = require('fs');
const path = require('path');
const root = path.resolve(__dirname, '..', '..');
let bad = 0;
const ok = (cond, what) => { console.log(`${cond ? ' ok ' : 'FAIL'}  ${what}`); if (!cond) bad++; };

const toolchain = require('./toolchain');
const games = require('./games');
require('./identify');
require('./xiso');

const m = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'toolchain.json'), 'utf8'));
for (const t of m.tools) ok(/^https:\/\//.test(t.url) && /^[0-9a-f]{64}$/.test(t.sha256), `toolchain.json: ${t.id} has a URL and SHA-256`);
for (const t of toolchain.status(root)) console.log(`      ${t.installed ? 'installed' : 'missing  '}  ${t.title}`);

for (const g of games.list) {
  const st = g.status(root);
  ok(st.source, `${g.title}: ${g.trees.join(', ')} found`);
  ok(g.tools.every((id) => toolchain.components(root).some((c) => c.id === id)), `${g.title}: its tools are in toolchain.json`);
}
const bc2 = games.byId.bfbc2;
const manifest = bc2.manifest(root);
ok(manifest && Array.isArray(manifest.settings), 'Bad Company 2: recomplauncher.json has settings');
const ps = path.join(root, 'BFBC2-recomp', 'scripts', 'Initialize-Sdk.ps1');
if (fs.existsSync(ps)) {
  const n = (fs.readFileSync(ps, 'utf8').match(/patches\\[\w.-]+\.patch/g) || []).length;
  ok(n >= 3, `Bad Company 2: ${n} SDK patches listed in Initialize-Sdk.ps1`);
}
process.exit(bad ? 1 : 0);
