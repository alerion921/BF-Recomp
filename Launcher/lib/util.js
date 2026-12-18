// Shared helpers: running programs, downloading and unpacking.
'use strict';
const { spawn, execFileSync } = require('child_process');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');
const { Readable } = require('stream');

class Cancelled extends Error {
  constructor() { super('Cancelled.'); this.cancelled = true; }
}

// One running install/build: its log, progress and the programs it started
// (killed with their children when the player presses Cancel).
class Job {
  constructor(send, logFile) {
    this.send = send;
    this.cancelled = false;
    this.children = new Set();
    this.aborts = new Set();
    this.logStream = logFile ? fs.createWriteStream(logFile, { flags: 'w' }) : null;
    this.logFile = logFile;
    this.tail = [];
  }
  log(line) {
    line = String(line).replace(/\s+$/, '');
    if (this.logStream) this.logStream.write(line + '\r\n');
    this.tail.push(line);
    if (this.tail.length > 400) this.tail.shift();
    this.send({ log: line });
  }
  // Only to the log file (the screen shows a sample of very long outputs).
  quiet(line) {
    if (this.logStream) this.logStream.write(String(line).replace(/\s+$/, '') + '\r\n');
    this.tail.push(line);
    if (this.tail.length > 400) this.tail.shift();
  }
  progress(value, detail) { this.send({ progress: value, detail }); }
  check() { if (this.cancelled) throw new Cancelled(); }
  cancel() {
    this.cancelled = true;
    for (const a of this.aborts) a.abort();
    for (const c of this.children) killTree(c.pid);
  }
  close() { if (this.logStream) this.logStream.end(); }
}

function killTree(pid) {
  if (!pid) return;
  try { execFileSync('taskkill.exe', ['/PID', String(pid), '/T', '/F'], { stdio: 'ignore', windowsHide: true }); } catch { /* already gone */ }
}

// Runs a program; onLine gets every output line (stdout and stderr). Rejects
// with the last lines of output when it fails.
function run(job, exe, args, opts = {}, onLine) {
  job.check();
  return new Promise((resolve, reject) => {
    const child = spawn(exe, args, {
      cwd: opts.cwd, env: opts.env || process.env, windowsHide: true,
      stdio: ['ignore', 'pipe', 'pipe'], windowsVerbatimArguments: !!opts.verbatim,
    });
    job.children.add(child);
    const recent = [];
    const feed = (stream) => {
      let buf = '';
      stream.setEncoding('utf8');
      stream.on('data', (d) => {
        buf += d;
        let i;
        while ((i = buf.search(/\r?\n|\r/)) >= 0) {
          const line = buf.slice(0, i);
          buf = buf.slice(i + (buf[i] === '\r' && buf[i + 1] === '\n' ? 2 : 1));
          if (!line.trim()) continue;
          recent.push(line);
          if (recent.length > 40) recent.shift();
          if (onLine) onLine(line); else job.log(line);
        }
      });
      stream.on('end', () => { if (buf.trim()) { recent.push(buf); if (onLine) onLine(buf); else job.log(buf); } });
    };
    feed(child.stdout);
    feed(child.stderr);
    child.once('error', (e) => { job.children.delete(child); reject(new Error(`Could not start ${path.basename(exe)}: ${e.message}`)); });
    child.once('close', (code) => {
      job.children.delete(child);
      if (job.cancelled) return reject(new Cancelled());
      const ok = opts.okCodes ? opts.okCodes.includes(code) : code === 0;
      if (ok) return resolve(code);
      const err = new Error(`${path.basename(exe)} failed (exit code ${code}).`);
      err.output = recent.slice(-15).join('\n');
      reject(err);
    });
  });
}

function sha256File(file) {
  return new Promise((resolve, reject) => {
    const h = crypto.createHash('sha256');
    fs.createReadStream(file).on('data', (d) => h.update(d)).on('end', () => resolve(h.digest('hex'))).on('error', reject);
  });
}

function fmtBytes(n) {
  if (!n) return '0 B';
  const u = ['B', 'KB', 'MB', 'GB'];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i ? 1 : 0)} ${u[i]}`;
}

// Downloads url to file, checking its SHA-256 (when given). A file already
// there with the right hash is kept.
async function download(job, url, file, { sha256, size, label } = {}) {
  job.check();
  fs.mkdirSync(path.dirname(file), { recursive: true });
  if (sha256 && fs.existsSync(file) && (await sha256File(file)) === sha256.toLowerCase()) return file;
  const part = file + '.part';
  const ac = new AbortController();
  job.aborts.add(ac);
  try {
    let lastErr;
    for (let attempt = 1; attempt <= 3; attempt++) {
      try {
        const res = await fetch(url, { signal: ac.signal, redirect: 'follow', headers: { 'User-Agent': 'BF-Recomp-Launcher' } });
        if (!res.ok) throw new Error(`HTTP ${res.status} for ${url}`);
        const total = Number(res.headers.get('content-length')) || size || 0;
        const out = fs.createWriteStream(part);
        const hash = crypto.createHash('sha256');
        let got = 0, lastSent = 0;
        await new Promise((resolve, reject) => {
          const body = Readable.fromWeb(res.body);
          body.on('data', (d) => {
            hash.update(d);
            got += d.length;
            const now = Date.now();
            if (now - lastSent > 200) {
              lastSent = now;
              job.progress(total ? got / total : null, `${label || path.basename(file)}: ${fmtBytes(got)}${total ? ' of ' + fmtBytes(total) : ''}`);
            }
          });
          body.on('error', reject);
          out.on('error', reject);
          out.on('finish', resolve);
          body.pipe(out);
        });
        const digest = hash.digest('hex');
        if (sha256 && digest !== sha256.toLowerCase()) throw new Error(`${path.basename(file)} did not download correctly (checksum mismatch).`);
        fs.renameSync(part, file);
        return file;
      } catch (e) {
        if (job.cancelled) throw new Cancelled();
        lastErr = e;
        try { fs.rmSync(part, { force: true }); } catch { /* */ }
        if (attempt < 3) job.log(`Download failed (${e.message}), retrying…`);
      }
    }
    throw lastErr;
  } finally {
    job.aborts.delete(ac);
  }
}

async function fetchText(job, url) {
  const ac = new AbortController();
  job.aborts.add(ac);
  try {
    const res = await fetch(url, { signal: ac.signal, redirect: 'follow', headers: { 'User-Agent': 'BF-Recomp-Launcher' } });
    if (!res.ok) throw new Error(`HTTP ${res.status} for ${url}`);
    return await res.text();
  } catch (e) {
    if (job.cancelled) throw new Cancelled();
    throw e;
  } finally {
    job.aborts.delete(ac);
  }
}

const tarExe = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'tar.exe');

// Unpacks a .zip / .tar.xz / .tar.gz with Windows' own tar (bsdtar).
async function extract(job, archive, dest, strip = 0) {
  fs.mkdirSync(dest, { recursive: true });
  const args = ['-xf', archive, '-C', dest];
  if (strip) args.push(`--strip-components=${strip}`);
  await run(job, tarExe, args, {}, (line) => job.quiet(line));
}

function rmrf(p) {
  if (fs.existsSync(p)) fs.rmSync(p, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}

// Keeps only the listed paths (relative, '/' separated: a file or a folder) under dir.
function prune(dir, keep) {
  const want = keep.map((k) => k.replace(/\\/g, '/').replace(/\/$/, '').toLowerCase());
  const walk = (rel) => {
    for (const e of fs.readdirSync(path.join(dir, rel), { withFileTypes: true })) {
      const r = (rel ? rel + '/' : '') + e.name;
      const lr = r.toLowerCase();
      if (want.some((k) => lr === k || lr.startsWith(k + '/'))) continue;
      if (e.isDirectory() && want.some((k) => k.startsWith(lr + '/'))) { walk(r); continue; }
      rmrf(path.join(dir, r));
    }
  };
  walk('');
}

function readJson(file, fallback) {
  try { return JSON.parse(fs.readFileSync(file, 'utf8')); } catch { return fallback; }
}

function writeJson(file, value) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  const tmp = file + '.tmp';
  fs.writeFileSync(tmp, JSON.stringify(value, null, 2));
  fs.renameSync(tmp, file);
}

function slash(p) { return p.replace(/\\/g, '/'); }

module.exports = {
  Job, Cancelled, run, download, fetchText, extract, sha256File, rmrf, prune, readJson, writeJson, fmtBytes, slash, killTree,
};
