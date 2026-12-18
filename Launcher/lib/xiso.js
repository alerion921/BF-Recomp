// Unpacks an Xbox 360 disc image (XDVDFS, XGD2/XGD3) to a folder, as
// bf1943-recomp/tools/xiso_extract.py does, with progress. Files already there
// at the right size are kept, so an interrupted unpack carries on.
'use strict';
const fs = require('fs');
const path = require('path');

const SECTOR = 2048;

function readAt(fd, pos, len) {
  const b = Buffer.alloc(len);
  let got = 0;
  while (got < len) {
    const n = fs.readSync(fd, b, got, len - got, pos + got);
    if (!n) break;
    got += n;
  }
  return b.subarray(0, got);
}

function volume(fd) {
  for (const base of [0, 0xFD90000, 0x18300000, 0x2080000]) {
    const vd = readAt(fd, base + 32 * SECTOR, 28);
    if (vd.length === 28 && vd.toString('latin1', 0, 20) === 'MICROSOFT*XBOX*MEDIA') {
      return { base, sector: vd.readUInt32LE(20), size: vd.readUInt32LE(24) };
    }
  }
  return null;
}

// Every file and folder: { rel, dir, start, length }.
function list(fd, base, sector, size, rel, out) {
  const table = readAt(fd, base + sector * SECTOR, size);
  const stack = [0];
  const seen = new Set();
  while (stack.length) {
    const o = stack.pop() * 4;
    if (seen.has(o) || o + 14 > table.length || table.readUInt16LE(o) === 0xFFFF) continue;
    seen.add(o);
    const left = table.readUInt16LE(o), right = table.readUInt16LE(o + 2);
    const start = table.readUInt32LE(o + 4), length = table.readUInt32LE(o + 8);
    const attr = table[o + 12], nlen = table[o + 13];
    const name = table.toString('latin1', o + 14, o + 14 + nlen);
    if (left) stack.push(left);
    if (right) stack.push(right);
    if (!name || name === '.' || name === '..' || /[\\/:*?"<>|]/.test(name)) continue;
    const r = rel ? path.join(rel, name) : name;
    if (attr & 0x10) {
      out.push({ rel: r, dir: true });
      if (length) list(fd, base, start, length, r, out);
    } else {
      out.push({ rel: r, dir: false, start, length });
    }
  }
  return out;
}

async function extractIso(job, iso, dest) {
  const fd = fs.openSync(iso, 'r');
  try {
    const v = volume(fd);
    if (!v) throw new Error('This is not an Xbox 360 disc image (no XDVDFS volume found).');
    const entries = list(fd, v.base, v.sector, v.size, '', []);
    const total = entries.reduce((n, e) => n + (e.dir ? 0 : e.length), 0);
    fs.mkdirSync(dest, { recursive: true });
    let done = 0, last = 0, written = 0;
    const buf = Buffer.alloc(8 << 20);
    for (const e of entries) {
      job.check();
      const dst = path.join(dest, e.rel);
      if (e.dir) { fs.mkdirSync(dst, { recursive: true }); continue; }
      fs.mkdirSync(path.dirname(dst), { recursive: true });
      try {
        if (fs.statSync(dst).size === e.length) { done += e.length; continue; }
      } catch { /* not there yet */ }
      const out = fs.openSync(dst + '.part', 'w');
      try {
        let left = e.length, pos = v.base + e.start * SECTOR;
        while (left) {
          const n = fs.readSync(fd, buf, 0, Math.min(left, buf.length), pos);
          if (!n) throw new Error(`The disc image ends inside ${e.rel}: it is incomplete.`);
          fs.writeSync(out, buf, 0, n);
          left -= n; pos += n; done += n;
          const now = Date.now();
          if (now - last > 250) {
            last = now;
            job.progress(total ? done / total : null, `${e.rel}`);
            await new Promise((r) => setImmediate(r));
            job.check();
          }
        }
      } finally {
        fs.closeSync(out);
      }
      fs.renameSync(dst + '.part', dst);
      written++;
    }
    job.log(`Unpacked ${entries.filter((e) => !e.dir).length} files (${written} written now).`);
  } finally {
    fs.closeSync(fd);
  }
}

// Reads one file from the image without unpacking it (null if it is not there).
function readIsoFile(iso, name) {
  const fd = fs.openSync(iso, 'r');
  try {
    const v = volume(fd);
    if (!v) return null;
    const e = list(fd, v.base, v.sector, v.size, '', []).find((x) => !x.dir && x.rel.toLowerCase() === name.toLowerCase());
    return e ? readAt(fd, v.base + e.start * SECTOR, e.length) : null;
  } finally {
    fs.closeSync(fd);
  }
}

module.exports = { extractIso, readIsoFile };
