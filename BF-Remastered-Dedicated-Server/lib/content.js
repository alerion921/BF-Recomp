'use strict';
// Node port of bfbc2_install.cpp LinkContent / PrepareServerData: the server's game data mounts DLC packs and
// the title update from Games/bfbc2/dlc and Games/bfbc2/title-update into its own userdata folder.
const fs = require('fs');
const path = require('path');
const { atoi, exists, isFile, isDir, isLink, removePath, writeText, readText } = require('./util');
const maps = require('./maps');

const TITLE_ID = 0x454108A8;
const MARKETPLACE = 2;
const UPDATE_ENTRY = 0x83201AC8;
const UPDATE_PROGRAM = 'game_03.xex';
const LICENCE_PACKAGE = '454108A8FFFFFFFF';
const VIP_LEVELS = new Set([
  'mp_001sdm', 'mp_003', 'mp_003sr', 'mp_005gr', 'mp_006cq', 'mp_007gr', 'mp_008',
  'mp_008cq', 'mp_008sdm', 'mp_009gr', 'mp_009sr', 'mp_012cq',
]);

function headerOf(packageText, nameBe, licence) {
  const out = Buffer.alloc(0x148 + (licence ? 4 : 0));
  out.writeUInt32BE(1, 0);
  out.writeUInt32BE(MARKETPLACE, 4);
  Buffer.from(nameBe || []).copy(out, 8, 0, Math.min((nameBe || []).length, 0x100));
  Buffer.from(packageText, 'latin1').copy(out, 0x108, 0, Math.min(packageText.length, 42));
  out.writeUInt32BE(TITLE_ID, 0x140);
  if (licence) {
    let v = Number(licence) >>> 0;
    for (let i = 0; i < 4; i++) out[0x148 + i] = (v >>> (8 * i)) & 0xff;
  }
  return out;
}

function wideName(text) {
  const out = Buffer.alloc(0x80);
  for (let i = 0; i < text.length && i < 63; i++) out[i * 2 + 1] = text.charCodeAt(i) & 0xff;
  return out;
}

function jsonText(json, key) {
  const at = json.indexOf(`"${key}"`);
  if (at < 0) return '';
  let from = json.indexOf(':', at);
  if (from < 0) return '';
  from++;
  while (from < json.length && ' \t\r\n'.includes(json[from])) from++;
  if (from >= json.length) return '';
  if (json[from] !== '"') {
    const ends = ',}\r\n';
    let end = from;
    while (end < json.length && !ends.includes(json[end])) end++;
    return json.slice(from, end);
  }
  let out = '';
  for (let i = from + 1; i < json.length && json[i] !== '"'; i++) {
    if (json[i] === '\\' && i + 1 < json.length) i++;
    out += json[i];
  }
  return out;
}

function licencesOf(packs) {
  const got = new Set();
  for (const pack of packs) {
    let any = false;
    let entries = [];
    try { entries = fs.readdirSync(path.join(pack, 'levels')); } catch {}
    for (const entry of entries) {
      any = true;
      const level = entry.toLowerCase();
      if (level.startsWith('nam_')) got.add('nam');
      if (level.startsWith('ons_')) got.add('ons');
      if (level === 'mp_001sr' || level === 'mp_002sr' || level === 'mp_005sr' || level === 'mp_012sr') got.add('sqr');
      if (level.startsWith('bc1_') || level.startsWith('mp_sp_') || VIP_LEVELS.has(level)) got.add('ciab');
    }
    if (any) for (const kit of ['ka', 'ke', 'km', 'kr']) got.add(kit);
  }
  return [...got].sort();
}

function link(linkPath, target) {
  try {
    fs.mkdirSync(path.dirname(linkPath), { recursive: true });
    removePath(linkPath);
    fs.symlinkSync(path.resolve(target), linkPath, 'junction');
  } catch (e) {
    throw new Error(`Cannot link ${path.basename(linkPath)} to its game folder (${e.code || e.message}). The game's folder has to be on an NTFS drive.`);
  }
}

function contentRoot(user) {
  return path.join(user, '0000000000000000', '454108A8');
}

// Returns { ok, error, linked: [package], licences: [...] }.
function linkContent(root, user) {
  try {
    const p = maps.paths(root);
    const base = contentRoot(user);
    const content = path.join(base, '00000002');
    const headers = path.join(base, 'Headers', '00000002');
    const updates = path.join(base, '000B0000');
    const titleUpdate = maps.findTitleUpdate(root);
    const complete = !!maps.findPack(root, 3) && !!titleUpdate;
    const linked = [];
    fs.mkdirSync(content, { recursive: true });
    fs.mkdirSync(headers, { recursive: true });
    let packNames = [];
    try {
      packNames = fs.readdirSync(p.dlc, { withFileTypes: true })
        .filter((d) => d.isDirectory() && !d.name.startsWith('.'))
        .map((d) => d.name);
    } catch {}
    for (const packageName of packNames) {
      const pack = path.join(p.dlc, packageName);
      const dest = path.join(content, packageName);
      const header = path.join(headers, `${packageName}.header`);
      const version = maps.packVersion(pack);
      if (version && !complete) {
        removePath(dest);
        removePath(header);
        continue;
      }
      if (version) linked.push(pack);
      if (exists(path.join(dest, 'package.mft')) && exists(header)) continue;
      link(dest, pack);
      const json = readText(path.join(p.dlc, `${packageName}.json`), '');
      let nameBe = [];
      const hex = jsonText(json, 'nameBe');
      for (let i = 0; i + 1 < hex.length; i += 2) {
        const v = parseInt(hex.slice(i, i + 2), 16);
        if (!Number.isFinite(v)) break;
        nameBe.push(v & 0xff);
      }
      if (!nameBe.length) nameBe = wideName(packageName);
      const licence = atoi(jsonText(json, 'licenseMask'));
      writeBinary(header, headerOf(packageName, nameBe, licence >>> 0));
    }
    if (complete) {
      const dest = path.join(updates, path.basename(titleUpdate));
      if (maps.xexEntryPoint(path.join(dest, UPDATE_PROGRAM)) !== UPDATE_ENTRY) link(dest, titleUpdate);
    }
    const licences = licencesOf(linked);
    const licence = path.join(content, LICENCE_PACKAGE);
    const licenceHeader = path.join(headers, `${LICENCE_PACKAGE}.header`);
    if (!licences.length) {
      removePath(licence);
      removePath(licenceHeader);
      return { ok: true, error: '', linked: linked.map((x) => path.basename(x)), licences };
    }
    let mft = `Signature ${'0'.repeat(40)}\r\n`;
    for (const l of licences) mft += `ProvideLicense ${l}\r\n`;
    if (isLink(licence)) removePath(licence);
    if (readText(path.join(licence, 'package.mft'), null) !== mft) {
      writeBinary(path.join(licence, 'package.mft'), Buffer.from(mft, 'latin1'));
    }
    writeBinary(licenceHeader, headerOf(LICENCE_PACKAGE, wideName('BF Recomp DLC licenses'), 0));
    return { ok: true, error: '', linked: linked.map((x) => path.basename(x)), licences };
  } catch (e) {
    return { ok: false, error: String(e.message || e), linked: [], licences: [] };
  }
}

function writeBinary(file, buf) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, buf);
}

function prepareServerData(root, user) {
  try {
    fs.mkdirSync(user, { recursive: true });
  } catch (e) {
    return { ok: false, error: `The server's folder could not be written: ${user}` };
  }
  const r = linkContent(root, user);
  if (!r.ok) return { ok: false, error: r.error };
  return r;
}

module.exports = { TITLE_ID, UPDATE_ENTRY, LICENCE_PACKAGE, headerOf, wideName, jsonText, licencesOf, linkContent, prepareServerData, contentRoot };
