"""Compile the BC2 compute passes to DXBC headers on the Windows build host."""
import ctypes as c
from pathlib import Path
import sys

ptr = c.c_void_p
size = c.c_size_t
compile_shader = c.WinDLL("d3dcompiler_47.dll").D3DCompile
compile_shader.restype = c.c_long
compile_shader.argtypes = [c.c_char_p, size, c.c_char_p, ptr, ptr, c.c_char_p,
                            c.c_char_p, c.c_uint, c.c_uint, c.POINTER(ptr), c.POINTER(ptr)]


def read_blob(blob):
    # ID3DBlob derives from IUnknown. Its two accessors follow Release.
    table = c.cast(blob, c.POINTER(c.POINTER(ptr))).contents
    data = c.WINFUNCTYPE(ptr, ptr)(table[3])(blob)
    length = c.WINFUNCTYPE(size, ptr)(table[4])(blob)
    result = c.string_at(data, length)
    c.WINFUNCTYPE(c.c_ulong, ptr)(table[2])(blob)
    return result


source, target = map(Path, sys.argv[1:])
header = ["#pragma once"]
for mode in ("Depth", "DepthMS", "Composite"):
    code = ("#define " + mode + " 1\n").encode() + source.read_bytes()
    output, errors = ptr(), ptr()
    result = compile_shader(code, len(code), source.name.encode(), None, None,
                            b"main", b"cs_5_0", 1 << 15, 0, c.byref(output), c.byref(errors))
    if errors:
        print(read_blob(errors).decode(errors="replace"), file=sys.stderr)
    if result < 0 or not output:
        sys.exit("Failed to compile BC2 DX12 " + mode)
    data = read_blob(output)
    header.append("static constexpr unsigned char kBC2" + mode + "[] = {")
    for offset in range(0, len(data), 32):
        header.append(",".join(map(str, data[offset:offset + 32])) + ",")
    header.append("};")
target.write_text("\n".join(header) + "\n", encoding="ascii")
