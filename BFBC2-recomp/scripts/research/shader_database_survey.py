"""Survey BFBC2 Xenon shader-database entries: samplers, literals, texture
slots, vertex declarations, and (optionally) microcode disassembly.

Usage:
  python -I shader_database_survey.py <Single.res> <entry-substring>...
      [--disasm <xenos_disasm.exe> --out <dir>] [--all-programs]

Extract Single.res with:
  bfbc2_fbrb_test.exe <overlay.fbrb> --extract-entry
      Levels/SP_02/shaders/Single.res <out>\\Single.res

For each pixel shader used by a matching entry, prints the constant-table
samplers (register = texture fetch constant), the literal float registers
(the last literal vec4 is c251, counting down), and the program's pixel
parameter-block textures by slot (slot = sampler register). Depth-only
programs are skipped unless --all-programs is given. With --disasm, the
pixel shader microcode is written to <dir> and disassembled.
"""
import os
import struct
import subprocess
import sys


class Reader:
    def __init__(self, data):
        self.data = data
        self.cursor = 0

    def u8(self):
        value = self.data[self.cursor]
        self.cursor += 1
        return value

    def u16(self):
        value = struct.unpack_from('>H', self.data, self.cursor)[0]
        self.cursor += 2
        return value

    def u32(self):
        value = struct.unpack_from('>I', self.data, self.cursor)[0]
        self.cursor += 4
        return value

    def take(self, size):
        value = self.data[self.cursor:self.cursor + size]
        self.cursor += size
        return value

    def cstr(self):
        end = self.data.index(0, self.cursor)
        value = self.data[self.cursor:end].decode('latin1')
        self.cursor = end + 1
        return value


def parse_database(path):
    """Mirrors ParseXenonShaderDatabase in src/bfbc2_shader_database.cpp."""
    reader = Reader(open(path, 'rb').read())
    database = {'version': reader.u32()}
    reader.u8()
    blocks = []
    for _ in range(reader.u32()):
        size = reader.u32()
        blocks.append(struct.pack('>I', size) + reader.take(size - 4))
    database['blocks'] = blocks
    for _ in range(reader.u32()):
        reader.take(reader.u16() * 4 + 2)
    for _ in range(reader.u32()):
        reader.take(reader.u32() * 4)

    def shader(vertex):
        reader.take(16)
        code = reader.take(reader.u32())
        block, binding, table = reader.u32(), reader.u32(), reader.u32()
        elements = []
        if vertex:
            count = reader.u32()
            tail = reader.take(count * 12 + 16)
            for index in range(count):
                element = struct.unpack_from('>HHIBBBB', tail, index * 12)
                if element[0] == 0xFF:
                    break
                elements.append(element)
        return {'code': code, 'block': block, 'elements': elements}

    database['vs'] = [shader(True) for _ in range(reader.u32())]
    database['ps'] = [shader(False) for _ in range(reader.u32())]
    programs = []
    for _ in range(reader.u32()):
        reader.take(0x20)
        vs, ps, vertex_block, pixel_block = struct.unpack('>4I', reader.take(16))
        programs.append({'vs': vs, 'ps': ps, 'pixel_block': pixel_block})
    database['programs'] = programs
    reader.take(reader.u32() * 0x58)
    reader.take(reader.u32() * 0x59)
    database['entries'] = [(reader.cstr(), reader.take(16))
                           for _ in range(reader.u32())]
    for _ in range(2):
        for _ in range(reader.u32()):
            reader.cstr()
            reader.take(16)
    groups = {}
    for _ in range(reader.u32()):
        guid = reader.take(16)
        groups[guid] = [reader.u16() for _ in range(reader.u32())]
    database['groups'] = groups
    assert reader.cursor == len(reader.data)
    return database


def split_code(code):
    """Mirrors ParseXenonShaderCode: constants, literals, microcode bytes."""
    words = struct.unpack_from('>7I', code, 0)
    data_offset, table_field, info = words[1], words[4], words[6]
    literal_size, ucode_size = struct.unpack_from('>2I', code, info)
    table = table_field + 4
    _, _, _, count, records = struct.unpack_from('>5I', code, table)
    constants = []
    for index in range(count):
        name, register_set, register, register_count = struct.unpack_from(
            '>IHHH', code, table + records + 20 * index)
        end = code.index(0, table + name)
        constants.append((code[table + name:end].decode(), register_set,
                          register, register_count))
    literals = struct.unpack_from('>%df' % (literal_size // 4), code,
                                  data_offset)
    ucode = code[data_offset + literal_size:
                 data_offset + literal_size + ucode_size]
    return constants, literals, ucode, code[info:data_offset]


def vertex_inputs(code):
    """Decodes the vertex shader input table in the shader info block.

    Observed layout: the input count at +0x1C and one word per input from
    +0x28: bits 0-11 hold the vfetch instruction slot, bits 12-15 the usage
    (5, TEXCOORD), and bits 16-19 the usage index.
    """
    _, _, _, info = split_code(code)
    count = struct.unpack_from('>I', info, 0x1C)[0]
    words = struct.unpack_from('>%dI' % count, info, 0x28)
    return [(word & 0xFFF, (word >> 12) & 0xF, (word >> 16) & 0xF)
            for word in words]


def parameter_textures(block):
    """Mirrors ParseShaderParameterTextures."""
    offset = struct.unpack_from('>I', block, 4)[0]
    count = struct.unpack_from('>H', block, 0x1A)[0]
    textures = {}
    for index in range(count):
        record = offset + index * 140
        path = block[record + 4:record + 132].split(b'\0')[0].decode()
        textures[block[record]] = path
    return textures


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    disasm = out = None
    all_programs = '--all-programs' in argv
    args = [arg for arg in argv[1:] if arg != '--all-programs']
    if '--disasm' in args:
        index = args.index('--disasm')
        disasm = args[index + 1]
        del args[index:index + 2]
    if '--out' in args:
        index = args.index('--out')
        out = args[index + 1]
        del args[index:index + 2]
    database = parse_database(args[0])
    needles = [needle.lower() for needle in args[1:]]

    uses = {}
    for name, guid in database['entries']:
        if not any(needle in name.lower() for needle in needles):
            continue
        for program_index in database['groups'][guid]:
            program = database['programs'][program_index]
            constants, _, _, _ = split_code(database['ps'][program['ps']]['code'])
            samplers = [c for c in constants if c[1] == 3]
            if not all_programs and not samplers:
                continue
            key = (program['ps'], program['vs'], program['pixel_block'])
            uses.setdefault(key, set()).add(name.split('/')[-1])

    for (ps, vs, block), names in sorted(uses.items()):
        constants, literals, ucode, _ = split_code(database['ps'][ps]['code'])
        print('=' * 72)
        print('PS %d  VS %d  pixel block %d  entries %s' %
              (ps, vs, block, sorted(names)))
        print('  samplers', sorted((c[2], c[0]) for c in constants
                                   if c[1] == 3))
        floats = sorted((c[2], c[0]) for c in constants if c[1] == 2)
        print('  float constants', floats)
        registers = len(literals) // 4
        for register in range(registers):
            print('  literal c%d = %s' % (
                252 - registers + register,
                [round(value, 4) for value in
                 literals[register * 4:register * 4 + 4]]))
        print('  textures by slot', parameter_textures(database['blocks'][block]))
        vertex = database['vs'][vs]
        print('  vertex elements (offset, type, usage index)',
              [(e[1], hex(e[2]), e[5]) for e in vertex['elements']])
        print('  vertex inputs (vfetch slot, usage, usage index)',
              vertex_inputs(vertex['code']))
        if disasm and out:
            path = os.path.join(out, 'ps%d.ucode' % ps)
            with open(path, 'wb') as output:
                output.write(ucode)
            result = subprocess.run([disasm, path], capture_output=True,
                                    text=True, timeout=30)
            print(result.stdout)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
