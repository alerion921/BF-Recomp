'use strict';
// Games/bfbc2/masters.txt and master address normalization (bfbc2_host.cpp).
const fs = require('fs');
const path = require('path');
const http = require('http');
const https = require('https');
const { trimTrailingCtl, lines, sameText } = require('./util');

const USUAL_MASTER = '127.0.0.1:27787';
const NO_MASTER = 'none';

function mastersFile(root) {
  return path.join(root, 'masters.txt');
}

// host::MasterAddress: raw typed value -> full api.php URL, empty means none.
function masterAddress(typed) {
  if (typed === NO_MASTER) return '';
  let s = '';
  for (const ch of String(typed == null ? '' : typed)) {
    const c = ch.charCodeAt(0);
    if (c <= 32 || c >= 127 || ch === '"' || ch === '|') continue;
    s += ch;
  }
  if (!s) return '';
  if (!s.startsWith('http://') && !s.startsWith('https://')) s = 'http://' + s;
  const from = s.indexOf('//') + 2;
  const slash = s.indexOf('/', from);
  if (slash < 0) s += '/api.php';
  else if (slash + 1 === s.length) s += 'api.php';
  const q = s.indexOf('?'), h = s.indexOf('#');
  let cut = s.length;
  if (q >= 0) cut = Math.min(cut, q);
  if (h >= 0) cut = Math.min(cut, h);
  return s.slice(0, cut);
}

function masterName(url) {
  const s = String(url || '');
  let rest = s.replace(/^https?:\/\//i, '');
  const slash = rest.indexOf('/');
  if (slash >= 0) rest = rest.slice(0, slash);
  return rest || s;
}

function readMasters(root) {
  const file = mastersFile(root);
  let text = null;
  try { text = fs.readFileSync(file, 'utf8'); } catch (e) {
    if (e && e.code === 'ENOENT') return [USUAL_MASTER];
    return [USUAL_MASTER];
  }
  const out = [];
  for (const raw of lines(text)) {
    const m = trimTrailingCtl(raw);
    if (!m || m.length > 120) continue;
    if (out.includes(m)) continue;
    out.push(m);
    if (out.length >= 30) break;
  }
  return out.length ? out : [USUAL_MASTER];
}

function saveMasters(root, masters) {
  const seen = [];
  for (const raw of masters || []) {
    const m = trimTrailingCtl(String(raw == null ? '' : raw));
    if (!m || m.length > 120 || seen.includes(m)) continue;
    seen.push(m);
    if (seen.length >= 30) break;
  }
  const file = mastersFile(root);
  try {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, seen.map((m) => m + '\n').join(''));
    return seen;
  } catch {
    return null;
  }
}

function sameMaster(a, b) { return sameText(a, b); }

const NET_ERRORS = {
  ENOTFOUND: 'That address was not found.',
  EAI_AGAIN: 'That address was not found.',
  ECONNREFUSED: 'Nothing answered at that address.',
  ECONNRESET: 'The connection was dropped.',
  ETIMEDOUT: 'No answer (timed out).',
  EHOSTUNREACH: 'That address cannot be reached.',
  ENETUNREACH: 'That address cannot be reached.',
};

function httpGet(url, timeout = 5000, redirects = 3) {
  return new Promise((resolve, reject) => {
    let parsed;
    try { parsed = new URL(url); } catch { reject(new Error('That is not a valid address.')); return; }
    if (parsed.protocol !== 'http:' && parsed.protocol !== 'https:') {
      reject(new Error('Use an http:// or https:// address.'));
      return;
    }
    const mod = parsed.protocol === 'https:' ? https : http;
    let done = false;
    const finish = (fn, v) => { if (done) return; done = true; fn(v); };
    const req = mod.request(parsed, {
      method: 'GET',
      headers: { 'User-Agent': 'BF-Recomp-Dedicated-Server', Accept: '*/*' },
    }, (res) => {
      const status = res.statusCode || 0;
      if (status >= 300 && status < 400 && res.headers.location && redirects > 0) {
        res.resume();
        let next;
        try { next = new URL(res.headers.location, parsed).toString(); } catch { finish(reject, new Error('The master server redirected to a bad address.')); return; }
        httpGet(next, timeout, redirects - 1).then((v) => finish(resolve, v), (e) => finish(reject, e));
        return;
      }
      let body = '';
      let size = 0;
      res.setEncoding('utf8');
      res.on('data', (chunk) => {
        size += chunk.length;
        if (size > (1 << 20)) { res.destroy(); finish(reject, new Error('The master server sent too much data.')); return; }
        body += chunk;
      });
      res.on('end', () => finish(resolve, { status, body }));
      res.on('error', (e) => finish(reject, new Error(NET_ERRORS[e.code] || e.message)));
    });
    req.setTimeout(timeout, () => { req.destroy(Object.assign(new Error('No answer (timed out).'), { code: 'ETIMEDOUT' })); });
    req.on('error', (e) => finish(reject, new Error(NET_ERRORS[e.code] || e.message)));
    req.end();
  });
}

async function testMaster(typed) {
  const addr = masterAddress(typed);
  if (!addr) throw new Error('No master server address is set.');
  const url = addr + '?a=list&game=bfbc2&format=lines';
  const r = await httpGet(url);
  if (r.status !== 200) throw new Error(`The master server answered HTTP ${r.status}.`);
  const rows = r.body.split(/\r?\n/).filter((l) => l.trim());
  return { url, count: rows.length, sample: rows.slice(0, 3) };
}

module.exports = {
  USUAL_MASTER, NO_MASTER, mastersFile, masterAddress, masterName, readMasters, saveMasters,
  sameMaster, httpGet, testMaster,
};
