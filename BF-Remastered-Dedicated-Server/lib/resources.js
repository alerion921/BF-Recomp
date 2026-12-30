'use strict';
// Applies per-server RAM and CPU-core limits to a running child process through a small Windows Job Object helper.
const fs = require('fs');
const path = require('path');
const { spawn } = require('child_process');

const HELPER = path.join(__dirname, 'process-limits.ps1');
let helper = null;
let queue = Promise.resolve();

function parseCores(value) {
  let cores = value;
  if (typeof cores === 'string') cores = cores.split(/[,\s]+/);
  if (!Array.isArray(cores)) return [];
  return [...new Set(cores.map((c) => Number(c)).filter((c) => Number.isInteger(c) && c >= 0 && c < 64))]
    .sort((a, b) => a - b);
}

function coreCount() {
  try { return Math.max(1, require('os').cpus().length); } catch { return 1; }
}

function affinityMask(cores, count = coreCount()) {
  let mask = 0n;
  for (const core of parseCores(cores)) {
    if (core < count) mask |= (1n << BigInt(core));
  }
  return mask;
}

function limitText(plan) {
  const parts = [];
  if (plan && plan.memory_mb > 0) parts.push(`${plan.memory_mb} MB RAM`);
  const cores = plan ? parseCores(plan.cpu_cores) : [];
  if (cores.length) parts.push(`cores ${cores.join(', ')}`);
  return parts.join(', ');
}

function startHelper() {
  if (helper && helper.alive) return helper;
  if (!fs.existsSync(HELPER)) return null;
  const child = spawn('powershell.exe', [
    '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', HELPER,
  ], { windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
  const rec = { child, alive: true, buffer: '', pending: [], ready: null, stderr: '' };
  rec.ready = new Promise((resolve, reject) => {
    rec.readyResolve = resolve;
    rec.readyReject = reject;
  });
  const timer = setTimeout(() => {
    if (rec.alive) fail(rec, new Error('The resource-limit helper did not start in time.'));
  }, 20000);
  function fail(r, err) {
    r.alive = false;
    clearTimeout(timer);
    for (const p of r.pending.splice(0)) {
      clearTimeout(p.timer);
      p.reject(err);
    }
    if (r.readyReject) { r.readyReject(err); r.readyReject = null; }
    try { r.child.kill(); } catch {}
    if (helper === r) helper = null;
  }
  rec.fail = fail;
  child.stdout.setEncoding('utf8');
  child.stderr.setEncoding('utf8');
  child.stderr.on('data', (chunk) => {
    rec.stderr = (rec.stderr + chunk).slice(-2000);
  });
  child.stdout.on('data', (chunk) => {
    rec.buffer += chunk;
    let at;
    while ((at = rec.buffer.indexOf('\n')) >= 0) {
      const line = rec.buffer.slice(0, at).replace(/\r$/, '');
      rec.buffer = rec.buffer.slice(at + 1);
      if (line === 'READY') {
        clearTimeout(timer);
        if (rec.readyResolve) { rec.readyResolve(rec); rec.readyResolve = null; }
        continue;
      }
      const p = rec.pending.shift();
      if (!p) continue;
      clearTimeout(p.timer);
      if (line === 'OK') p.resolve(true);
      else p.reject(new Error(line.startsWith('ERR ') ? line.slice(4) : (line || 'Resource limits could not be applied.')));
    }
  });
  child.once('error', (e) => fail(rec, new Error(`The resource-limit helper could not start (${e.code || e.message}).`)));
  child.once('exit', (code) => {
    if (!rec.alive) return;
    const msg = rec.stderr.trim() || `Resource-limit helper stopped (exit ${code}).`;
    fail(rec, new Error(msg));
  });
  helper = rec;
  return rec;
}

async function apply(pid, plan) {
  const memoryMb = Math.max(0, Math.trunc(Number(plan && plan.memory_mb) || 0));
  const cores = parseCores(plan && plan.cpu_cores);
  if (!memoryMb && !cores.length) return { ok: true, limited: false, text: '' };
  if (process.platform !== 'win32') {
    return { ok: false, error: 'RAM and CPU limits are only available on Windows.' };
  }
  const mask = affinityMask(cores);
  if (cores.length && mask === 0n) return { ok: false, error: 'None of the selected CPU cores exist on this PC.' };
  const work = async () => {
    const rec = startHelper();
    if (!rec) return { ok: false, error: 'The resource-limit helper file is missing.' };
    try {
      await rec.ready;
    } catch (e) {
      return { ok: false, error: e.message };
    }
    return new Promise((resolve) => {
      const entry = {
        resolve: (ok) => resolve({ ok: true, limited: true, text: limitText(plan) }),
        reject: (e) => resolve({ ok: false, error: e.message || String(e) }),
        timer: setTimeout(() => {
          const at = rec.pending.indexOf(entry);
          if (at >= 0) rec.pending.splice(at, 1);
          resolve({ ok: false, error: 'Applying the RAM/CPU limits timed out.' });
        }, 15000),
      };
      rec.pending.push(entry);
      try {
        rec.child.stdin.write(`APPLY ${pid} ${memoryMb} ${mask.toString(10)}\n`);
      } catch (e) {
        clearTimeout(entry.timer);
        const at = rec.pending.indexOf(entry);
        if (at >= 0) rec.pending.splice(at, 1);
        resolve({ ok: false, error: e.message || String(e) });
      }
    });
  };
  const next = queue.then(work, work);
  queue = next.catch(() => {});
  return next;
}

function shutdown() {
  if (!helper) return;
  const rec = helper;
  helper = null;
  rec.alive = false;
  try { rec.child.stdin.write('QUIT\n'); } catch {}
  try { rec.child.kill(); } catch {}
}

module.exports = { parseCores, coreCount, affinityMask, limitText, apply, shutdown };
