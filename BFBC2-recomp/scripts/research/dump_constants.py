"""Print selected constants for main-pass draws in a constant dump.

Usage: python -I dump_constants.py <constants-*.bin> <lo-hi[,lo-hi...]> [first|draw:draw...]
"""
import struct
import sys

import numpy as np

path = sys.argv[1]
ranges = [tuple(map(int, r.split('-'))) for r in sys.argv[2].split(',')]
which = sys.argv[3] if len(sys.argv) > 3 else 'first'
data = open(path, 'rb').read()
magic, version, record_words, count = struct.unpack_from('<4I', data, 0)
words = np.frombuffer(data, dtype='<u4', offset=16).reshape(count, record_words)
hdr = words[:, :24]
consts = words[:, 24:].reshape(count, 512, 4).view('<f4')
pitch = hdr[:, 6] & 0x3FFF
main = (pitch == 1280) & (hdr[:, 7] == 0x000C0000) & (hdr[:, 9] == 0x000102D0) & \
    ((hdr[:, 10] & 0xF) != 0) & ((hdr[:, 11] & 0x2) != 0) & (hdr[:, 3] > 64)
draws = np.where(main)[0]
picks = [draws[0]] if which == 'first' else [int(x) for x in which.split(':')]
np.set_printoptions(suppress=True, precision=4, linewidth=160)
for d in picks:
    vs = int(hdr[d, 19]) | (int(hdr[d, 20]) << 32)
    print(f'draw {d} idx={hdr[d,3]} ib={hdr[d,4]:08X} vs={vs:016X}')
    for lo, hi in ranges:
        for c in range(lo, hi + 1):
            print(f'  c{c:3d} {consts[d, c]}')
