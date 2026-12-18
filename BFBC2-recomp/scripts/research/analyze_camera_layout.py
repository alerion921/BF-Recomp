"""Find the camera layout in a native-render constant dump.

Usage: python -I analyze_camera_layout.py <constants-*.bin>

Groups geometry draws by render target, tests the per-object layout
(c0-c3 object-to-world, c4-c7 object-to-clip, c8-c11 view, c12 eye), and
clusters the derived view-projections on the main 1280-pitch target.
Dumps come from Start-NativeRenderingTest.ps1 -ConstantDumpFrame.
"""
import struct
import sys
from collections import defaultdict

import numpy as np

path = sys.argv[1]
data = open(path, 'rb').read()
magic, version, record_words, count = struct.unpack_from('<4I', data, 0)
words = np.frombuffer(data, dtype='<u4', offset=16).reshape(count, record_words)
hdr = words[:, :24]
consts = words[:, 24:].reshape(count, 512, 4).view('<f4').astype(np.float64)
pitch = hdr[:, 6] & 0x3FFF
color0 = hdr[:, 7]
depth = hdr[:, 9]
geometry = ((hdr[:, 10] & 0xF) != 0) & ((hdr[:, 11] & 0x2) != 0) & (hdr[:, 3] > 6)
vs = hdr[:, 19].astype(np.uint64) | (hdr[:, 20].astype(np.uint64) << 32)

AFFINE_ROW = np.array([0.0, 0.0, 0.0, 1.0])


def rigid_affine(m):
    # Rows 0-2 rotation(+scale)+translation, row 3 = 0 0 0 1.
    return np.allclose(m[3], AFFINE_ROW, atol=1e-4) and abs(np.linalg.det(m[:3, :3])) > 1e-4


def perspective_rows(m):
    return abs(np.linalg.norm(m[3, :3]) - 1.0) < 0.05 and np.linalg.matrix_rank(m) == 4


eye_ref = None
results = defaultdict(list)
for d in range(count):
    c = consts[d]
    w = c[0:4]
    wvp = c[4:8]
    v = c[8:12]
    layout_ok = rigid_affine(w) and perspective_rows(wvp)
    key = (int(pitch[d]), int(color0[d]), int(depth[d]))
    if not geometry[d]:
        continue
    if layout_ok:
        vp = wvp @ np.linalg.inv(w)
        results[key].append((d, int(vs[d]), vp, v, c[12]))
    else:
        results[key].append((d, int(vs[d]), None, None, None))

np.set_printoptions(suppress=True, precision=5, linewidth=160)
for key, items in sorted(results.items(), key=lambda kv: -len(kv[1])):
    ok = [it for it in items if it[2] is not None]
    print(f'target pitch={key[0]} color0={key[1]:08X} depth={key[2]:08X}: '
          f'{len(items)} geometry draws, {len(ok)} with W/WVP layout, '
          f'{len(set(it[1] for it in items))} VS, {len(set(it[1] for it in ok))} VS with layout')
    if not ok:
        continue
    vps = np.array([it[2] for it in ok])
    ref = np.median(vps, axis=0)
    dev = np.abs(vps - ref).max(axis=(1, 2)) / np.abs(ref).max()
    clusters = defaultdict(int)
    for it, dv in zip(ok, dev):
        clusters[round(float(dv), 3) if dv > 1e-3 else 0.0] += 1
    print(f'  VP agreement (relative max deviation from median): '
          f'{sum(1 for x in dev if x < 1e-3)}/{len(ok)} within 1e-3')
    print('  median VP rows:\n', ref)
    # View check: does c8-c11 look like a view matrix with eye c12?
    v_ok = 0
    for it in ok:
        v, eye = it[3], it[4]
        if rigid_affine(v) and np.abs(v @ np.append(eye[:3], 1.0))[:3].max() < 1e-2:
            v_ok += 1
    print(f'  c8-c11 is a view matrix mapping c12 to the origin: {v_ok}/{len(ok)}')
    # Projection = VP * inverse(V) for the first draw with a valid view.
    for it in ok:
        v = it[3]
        if rigid_affine(v):
            p = it[2] @ np.linalg.inv(v)
            print('  P = VP * inv(V) (first valid draw):\n', p)
            print('  eye c12:', it[4])
            break

print('\n=== VP clusters on the main target ===')
key = (1280, 0x000C0000, 0x000102D0)
ok = [it for it in results[key] if it[2] is not None]
views = [it[3] for it in ok if rigid_affine(it[3])]
view = np.median(np.array(views), axis=0)
clusters = []
for it in ok:
    for cl in clusters:
        if np.abs(it[2] - cl['vp']).max() / np.abs(cl['vp']).max() < 1e-3:
            cl['items'].append(it)
            break
    else:
        clusters.append({'vp': it[2], 'items': [it]})
for cl in sorted(clusters, key=lambda c: -len(c['items'])):
    items = cl['items']
    ds = [it[0] for it in items]
    p = cl['vp'] @ np.linalg.inv(view)
    idx_total = int(sum(int(hdr[d, 3]) for d in ds))
    n = p[2, 3] / p[2, 2] if p[2, 2] != 0 else float('nan')
    print(f'cluster: {len(items)} draws ({min(ds)}-{max(ds)}), idx={idx_total}, '
          f'{len(set(it[1] for it in items))} VS; P diag=({p[0,0]:.4f},{p[1,1]:.4f},{p[2,2]:.5f}) '
          f'P23={p[2,3]:.5f} P32={p[3,2]:.3f} offaxis={np.abs(p[:2,2]).max():.4f}')
print('median view rows:\n', view)
