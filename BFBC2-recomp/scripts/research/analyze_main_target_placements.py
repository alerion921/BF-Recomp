"""Check placed static meshes drawn on the main color target.

Usage: python -I analyze_main_target_placements.py <constants-*.bin> <instances.csv>

Finds main-target color draws (1280 pitch, color writes, depth test) whose
c0-c2 or c4-c6 world rows put an object at a DBX placement, then compares the
guest's own object-to-clip rows with the native transform: the DBX placement
times the view-projection decoded from the main pass. Agreement in clip x, y,
and w means native geometry lands on the same pixels as the guest's.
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
pitch = hdr[:, 6] & 0x3FFF
main_target = ((pitch == 1280) & (hdr[:, 7] == 0x000C0000) &
               (hdr[:, 9] == 0x000102D0) & ((hdr[:, 10] & 0xF) != 0) &
               ((hdr[:, 11] & 0x2) != 0))
zctl = hdr[:, 11]

rows = list(csv.reader(open(csv_path)))
names = [r[0].split('/')[-2] for r in rows]
mats = np.array([[float(x) for x in r[1:]] for r in rows]).reshape(-1, 4, 4)
placements = mats[:, 3, :3]

AFFINE = np.array([0.0, 0.0, 0.0, 1.0])


def per_object_camera(c):
    w, wvp = c[0:4], c[4:8]
    if not np.allclose(w[3], AFFINE, atol=1e-4) or abs(np.linalg.det(w[:3, :3])) < 1e-4:
        return None
    if abs(np.linalg.norm(wvp[3, :3]) - 1.0) > 0.05:
        return None
    return wvp @ np.linalg.inv(w)


# Reference view-projection: the most common per-object VP on the main target.
vps = [per_object_camera(consts[d]) for d in np.where(main_target)[0]]
vps = [vp for vp in vps if vp is not None]
reference = vps[0]
agree = [vp for vp in vps if np.abs(vp[[0, 1, 3]] - reference[[0, 1, 3]]).max() < 1e-3]
print(f'main-target draws: {main_target.sum()}, per-object camera draws: {len(vps)}, '
      f'agreeing with the first on x/y/w rows: {len(agree)}')

found = []
for d in np.where(main_target)[0]:
    c = consts[d]
    for base in (0, 4):
        t = c[base:base + 3, 3]
        if not np.all(np.isfinite(t)):
            continue
        dist = np.linalg.norm(placements - t, axis=1)
        i = int(dist.argmin())
        if dist[i] < 0.05:
            found.append((d, base, i))
            break
print(f'main-target draws at a DBX placement: {len(found)} '
      f'({len(set(f[2] for f in found))} placements)')
print('  by world base and depth control:',
      sorted(Counter((b, f'{zctl[d]:08X}', per_object_camera(consts[d]) is not None)
                     for d, b, _ in found).items()))
print('  by mesh folder:', sorted(Counter(names[i] for _, _, i in found).items()))

np.set_printoptions(suppress=True, precision=4, linewidth=160)
errors = []
shown = 0
for d, base, i in found:
    c = consts[d]
    # DBX matrices are row-vector; the guest uploads column-vector rows.
    world = mats[i].T
    native = reference @ world
    best = None
    for clip_base in range(0, 508):
        rows4 = c[clip_base:clip_base + 4]
        err = np.abs(rows4[[0, 1, 3]] - native[[0, 1, 3]]).max()
        scale = np.abs(native[[0, 1, 3]]).max()
        if best is None or err < best[0]:
            best = (err / scale, clip_base)
    errors.append(best[0])
    if shown < 6:
        print(f'draw {d} {names[i]} world base c{base}: best clip rows at c{best[1]}, '
              f'relative x/y/w error {best[0]:.2e}, index count {hdr[d, 3]}')
        shown += 1
errors = np.array(errors)
if errors.size:
    print(f'relative clip error: median {np.median(errors):.2e}, max {errors.max():.2e}, '
          f'below 1e-3: {(errors < 1e-3).sum()}/{errors.size}')
