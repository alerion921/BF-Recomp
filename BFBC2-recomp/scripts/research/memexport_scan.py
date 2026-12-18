"""Scan BFBC2 Xenon shader databases for memory exports (eA/eM).

Usage:
  python -I memexport_scan.py <Single.res>...

Extract each database with:
  bfbc2_fbrb_test.exe game\\dist --find-entry shaders/single.res
  bfbc2_fbrb_test.exe <level-00.fbrb> --extract-entry
      Levels/SP_02/shaders/Single.res <out>\\SP_02.res

A Xenos shader can write guest memory only after an `alloc export`
(memory) control-flow instruction, through ALU exports to eA (32) and eM0-4
(33-37). For every vertex and pixel shader this reports both signs, using
the same control-flow bound as ReXGlue's shader analysis (the lowest exec
address). As a decoder check, it also counts vertex shaders without a
position alloc and pixel shaders without a colour alloc. Prints one line per
database and one per exporting shader, and exits 1 if any shader exports.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shader_database_survey import parse_database, split_code  # noqa: E402

EXEC_OPCODES = {1, 2, 3, 4, 5, 6, 13, 14}
ALLOC_OPCODE = 12
ALLOC_MEMORY = 3
EXPORT_REGISTERS = range(32, 38)


def control_flow(words):
    """Yields (opcode, word0, word1) for each control-flow instruction."""
    bound = len(words) // 3
    pair = 0
    while pair < bound:
        d0, d1, d2 = words[pair * 3:pair * 3 + 3]
        for word0, word1 in ((d0, d1 & 0xFFFF),
                             (((d1 >> 16) | (d2 << 16)) & 0xFFFFFFFF,
                              d2 >> 16)):
            opcode = (word1 >> 12) & 0xF
            if opcode in EXEC_OPCODES:
                bound = min(bound, word0 & 0xFFF)
            yield opcode, word0, word1
        pair += 1


def scan(ucode):
    """Returns (alloc types, memory alloc count, exported eA/eM registers)."""
    words = struct.unpack('>%dI' % (len(ucode) // 4), ucode)
    alloc_types = set()
    allocs = 0
    exports = set()
    for opcode, word0, word1 in control_flow(words):
        if opcode == ALLOC_OPCODE:
            alloc_types.add((word1 >> 9) & 0x3)
            if ((word1 >> 9) & 0x3) == ALLOC_MEMORY:
                allocs += 1
        if opcode not in EXEC_OPCODES:
            continue
        address = word0 & 0xFFF
        count = (word0 >> 12) & 0x7
        sequence = (word0 >> 16) & 0xFFF
        for index in range(count):
            if (sequence >> (index * 2)) & 1:
                continue  # fetch
            base = (address + index) * 3
            if base >= len(words):
                break
            alu = words[base]
            if not (alu >> 15) & 1:  # export_data
                continue
            vector_dest, scalar_dest = alu & 0x3F, (alu >> 8) & 0x3F
            if (alu >> 16) & 0xF and vector_dest in EXPORT_REGISTERS:
                exports.add(vector_dest)
            if (alu >> 20) & 0xF and scalar_dest in EXPORT_REGISTERS:
                exports.add(scalar_dest)
    return alloc_types, allocs, exports


def main(paths):
    if not paths:
        print(__doc__)
        return 2
    exporting = 0
    for path in paths:
        database = parse_database(path)
        counts = {}
        missing = {}
        for kind, expected_alloc in (('vs', 1), ('ps', 2)):
            counts[kind] = 0
            missing[kind] = 0
            for index, shader in enumerate(database[kind]):
                _, _, ucode, _ = split_code(shader['code'])
                alloc_types, allocs, exports = scan(ucode)
                counts[kind] += 1
                if expected_alloc not in alloc_types:
                    missing[kind] += 1
                if allocs or exports:
                    exporting += 1
                    names = ','.join('eA' if r == 32 else 'eM%d' % (r - 33)
                                     for r in sorted(exports))
                    print('  %s %s[%d]: %d memory alloc(s), exports %s' %
                          (os.path.basename(path), kind, index, allocs,
                           names or 'none'))
        print('%s: %d vertex + %d pixel shaders, %d programs; without the '
              'expected alloc: %d vertex (position), %d pixel (colour)' %
              (os.path.basename(path), counts['vs'], counts['ps'],
               len(database['programs']), missing['vs'], missing['ps']))
    print('exporting shaders: %d' % exporting)
    return 1 if exporting else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
