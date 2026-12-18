"""Match DBX static placements with transforms the game uploads.

Usage: python -I match_static_placements.py <constants-*.bin> <instances.csv>

instances.csv comes from bfbc2_static_scene_test <merged-level-00.fbrb>
<instances.csv>. The script compares placement translations and rotations
with per-object c0-c3 worlds and packed 3x4 rigid rows in every draw, then
reports which matched meshes appear in main-pass draws.
"""
import csv
import struct
import sys
from collections import Counter

import numpy as np

dump_path, csv_path = sys.argv[1], sys.argv[2]
data = open(dump_path, 'rb').read()
magic, version, record_words, count = struct.unpack_from('<4I', data, 0)
words = np.frombuffer(data, dtype='<u4', offset=16).reshape(count, record_words)
hdr = words[:, :24]
consts = words[:, 24:].reshape(count, 512, 4).view('<f4').astype(np.float64)

guest = []
for d in range(count):
    c = consts[d]
    if np.allclose(c[3], [0, 0, 0, 1], atol=1e-4) and np.all(np.isfinite(c[0:3])):
        rot = c[0:3, 0:3]
        if abs(np.linalg.det(rot)) > 1e-4:
            guest.append((d, c[0:3, 3].copy(), rot.copy(), int(hdr[d, 4]), int(hdr[d, 3])))
print('guest draws with c0-c3 world:', len(guest))
gt = np.array([g[1] for g in guest])

rows = list(csv.reader(open(csv_path)))
names = [r[0].split('/')[-2] for r in rows]
mats = np.array([[float(x) for x in r[1:]] for r in rows]).reshape(-1, 4, 4)
dt = mats[:, 3, :3]
eye = np.array([243.37, 175.27, -148.45])
dist = np.linalg.norm(dt - eye, axis=1)
print('DBX instances:', len(dt), 'distance to eye: min %.1f median %.1f max %.1f' %
      (dist.min(), np.median(dist), dist.max()))
print('nearest 10 DBX instances to eye:')
for i in np.argsort(dist)[:10]:
    print('  %-28s %s dist=%.1f' % (names[i], np.round(dt[i], 2), dist[i]))

gdist = np.linalg.norm(gt - eye, axis=1)
print('guest world translations: dist to eye min %.1f median %.1f max %.1f' %
      (gdist.min(), np.median(gdist), gdist.max()))


def match(transform_name, f):
    t = f(dt)
    d = np.linalg.norm(t[:, None, :] - gt[None, :, :], axis=2).min(axis=1)
    print('%-22s matched(<0.05)=%3d  (<0.5)=%3d  median nearest=%.2f' %
          (transform_name, (d < 0.05).sum(), (d < 0.5).sum(), np.median(d)))
    return d


d0 = match('as-is', lambda x: x)
match('negate z', lambda x: x * [1, 1, -1])
match('negate x', lambda x: x * [-1, 1, 1])
match('swap y/z', lambda x: x[:, [0, 2, 1]])

# For matched instances, compare rotations (DBX row-vector vs guest column).
print('\nrotation comparison for exact matches:')
shown = 0
for i in np.where(d0 < 0.05)[0]:
    j = np.argmin(np.linalg.norm(gt - dt[i], axis=1))
    g = guest[j]
    dbx_rot = mats[i, :3, :3]
    err_t = np.abs(dbx_rot.T - g[2]).max()
    err = np.abs(dbx_rot - g[2]).max()
    print('  %-28s draw %d idx=%d |R_dbx^T - R_guest|=%.4f |R_dbx - R_guest|=%.4f' %
          (names[i], g[0], g[4], err_t, err))
    shown += 1
    if shown >= 12:
        break

print('\n=== packed 3x4 instance rows (any register) ===')
inst = []  # (draw, base, translation, rotation rows)
for d in range(count):
    c = consts[d]
    r = c[:, :3]
    n = np.linalg.norm(r, axis=1)
    unit = np.abs(n - 1) < 1e-3
    for base in range(0, 509):
        if not (unit[base] and unit[base + 1] and unit[base + 2]):
            continue
        rot = r[base:base + 3]
        if np.abs(rot @ rot.T - np.eye(3)).max() > 1e-3:
            continue
        inst.append((d, base, c[base:base + 3, 3].copy(), rot.copy()))
it = np.array([x[2] for x in inst])
print('candidate packed transforms:', len(inst))
dd = np.linalg.norm(dt[:, None, :] - it[None, :, :], axis=2)
best = dd.argmin(axis=1)
bd = dd.min(axis=1)
print('DBX matched (<0.05): %d  (<0.5): %d  of %d' % ((bd < 0.05).sum(), (bd < 0.5).sum(), len(dt)))
by_mesh = Counter()
by_mesh_total = Counter(names)
for i in np.where(bd < 0.05)[0]:
    by_mesh[names[i]] += 1
for k in by_mesh_total:
    print('  %-28s %3d/%3d matched' % (k, by_mesh[k], by_mesh_total[k]))
print('rotation agreement for matches (DBX rows vs guest rows, transposed):')
errs, errs_t = [], []
for i in np.where(bd < 0.05)[0]:
    g = inst[best[i]]
    errs.append(np.abs(mats[i, :3, :3] - g[3]).max())
    errs_t.append(np.abs(mats[i, :3, :3].T - g[3]).max())
if errs:
    print('  max |R_dbx - R_guest| median %.4f; |R_dbx^T - R_guest| median %.4f' %
          (np.median(errs), np.median(errs_t)))
    regs = Counter((inst[best[i]][1] - 0) for i in np.where(bd < 0.05)[0])
    print('  register bases (first few):', sorted(regs.items())[:12])
    draws = Counter(inst[best[i]][0] for i in np.where(bd < 0.05)[0])
    print('  draws:', len(draws), 'example draw headers:')
    for dr, k in list(draws.items())[:5]:
        print('   draw %d: %d instances, idx=%d ib=%08X pitch=%d color0=%08X' %
              (dr, k, hdr[dr, 3], hdr[dr, 4], hdr[dr, 6] & 0x3FFF, hdr[dr, 7]))

print('\n=== are matched meshes drawn in the main pass? ===')
pitch = hdr[:, 6] & 0x3FFF
is_main = (pitch == 1280) & (hdr[:, 7] == 0x000C0000) & (hdr[:, 9] == 0x000102D0) & ((hdr[:, 10] & 0xF) != 0)
matched_ib = Counter()
for i in np.where(bd < 0.05)[0]:
    matched_ib[(names[i], int(hdr[inst[best[i]][0], 4]))] += 1
for (name, ib), k in sorted(matched_ib.items()):
    main_draws = np.where(is_main & (hdr[:, 4] == ib))[0]
    shadow_draws = np.where(~is_main & (hdr[:, 4] == ib))[0]
    print(f'  {name:24s} ib={ib:08X}: {k} matched instances; {len(shadow_draws)} non-main draws, {len(main_draws)} main draws')
    for d in main_draws[:2]:
        c = consts[d]
        print('     main draw', d, 'c0..c3 rows w:', np.round(c[0:4, 3], 2), 'c4..c6 w:', np.round(c[4:7, 3], 2))
