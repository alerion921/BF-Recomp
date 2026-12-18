#!/usr/bin/env python3
"""Prepare local PC texture replacements using a separately installed BC2 plugin."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import importlib
import pathlib
import struct
import sys
from collections import defaultdict
from dataclasses import dataclass


MANIFEST_NAME = "textures.manifest"
MANIFEST_MAGIC = "rex-texture-overrides-v2"
MAX_MANIFEST_BYTES = 4 << 20
MAX_RESOURCE_BYTES = 64 << 20
MAX_SELECTED_TEXTURES = 16


class ExportError(Exception):
    pass


@dataclass(frozen=True)
class SourceEntry:
    archive_path: pathlib.Path
    info: object
    entry: object


def parse_bundle_targets(text: str, source: str) -> list[str]:
    groups: list[list[str]] = []
    current: list[str] | None = None
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("BundleSource "):
            current = [] if line[len("BundleSource ") :].casefold() == source.casefold() else None
            if current is not None:
                groups.append(current)
        elif line.startswith("BundleTarget ") and current is not None:
            current.append(line[len("BundleTarget ") :].strip())
    if len(groups) != 1 or not groups[0]:
        raise ExportError(f"Expected one nonempty manifest group for {source!r}")
    return groups[0]


def resolve_manifest_path(value: str, roots: dict[str, pathlib.Path]) -> pathlib.Path:
    namespace, separator, relative = value.partition(":")
    root = roots.get(namespace.casefold())
    if not separator or root is None:
        raise ExportError(f"Unsupported manifest path: {value!r}")
    segments = relative.replace("\\", "/").split("/")
    if any(not part or part in {".", ".."} or ":" in part for part in segments):
        raise ExportError(f"Unsafe manifest path: {value!r}")
    candidate = root.joinpath(*segments).resolve()
    if not candidate.is_relative_to(root.resolve()):
        raise ExportError(f"Manifest path escapes its source root: {value!r}")
    return candidate


def load_plugin(plugin_root: pathlib.Path):
    root = plugin_root.resolve(strict=True)
    if not (root / "bc2_frostbite_importer" / "core" / "texture.py").is_file():
        raise ExportError(f"Not a BC2 Blender plugin checkout: {root}")
    sys.path.insert(0, str(root))
    fbrb = importlib.import_module("bc2_frostbite_importer.core.fbrb")
    texture = importlib.import_module("bc2_frostbite_importer.core.texture")
    return fbrb, texture


def read_manifest(path: pathlib.Path, source: str) -> list[str]:
    if path.stat().st_size > MAX_MANIFEST_BYTES:
        raise ExportError(f"Package manifest is too large: {path}")
    return parse_bundle_targets(path.read_text(encoding="utf-8-sig"), source)


def effective_entries(
    targets: list[str], roots: dict[str, pathlib.Path], fbrb
) -> dict[str, SourceEntry]:
    effective: dict[str, SourceEntry] = {}
    for target in reversed(targets):
        archive_path = resolve_manifest_path(target, roots)
        with archive_path.open("rb") as archive:
            info = fbrb.read_fbrb(archive)
        for entry in info.entries:
            key = entry.path.casefold()
            if entry.deleted:
                effective.pop(key, None)
            else:
                effective[key] = SourceEntry(archive_path, info, entry)
    return effective


def read_source(source: SourceEntry, fbrb) -> bytes:
    with source.archive_path.open("rb") as archive:
        return fbrb.read_entry_bytes(archive, source.info, source.entry, MAX_RESOURCE_BYTES)


def xbox_identity(data: bytes, texture) -> tuple[str, int, int, int, str, int]:
    _, endian, values = texture._detect_header(data, "xbox360")
    code, width, height, mip_count, sizes_offset, header_size = values
    if (
        code != 0
        or width < 128
        or height < 128
        or width > 2048
        or height > 2048
        or width % 128
        or height % 128
    ):
        raise ExportError("Only 128-aligned Xbox BC1 color textures are supported in the pilot")
    base_size = width * height // 2
    if (
        base_size > MAX_RESOURCE_BYTES
        or mip_count != max(width, height).bit_length()
        or sizes_offset + mip_count * 4 > header_size
    ):
        raise ExportError("Xbox BC1 texture does not have a supported complete mip chain")
    sizes = struct.unpack_from(endian + f"{mip_count}I", data, sizes_offset)
    if (
        sizes[0] <= base_size
        or sizes[0] > MAX_RESOURCE_BYTES
        or any(sizes[1:])
        or header_size + sizes[0] != len(data)
    ):
        raise ExportError("Xbox BC1 mip data is not one complete grouped allocation")
    decoded = texture.convert_texture(data, platform="xbox360")
    if decoded.format_name != "DXT1" or (decoded.width, decoded.height) != (width, height):
        raise ExportError("Xbox decoder disagrees with the resource header")
    digest = hashlib.sha256(data[header_size : header_size + base_size]).hexdigest()
    mip_data = data[header_size + base_size :]
    return digest, width, height, base_size, hashlib.sha256(mip_data).hexdigest(), len(mip_data)


def checked_pc_dds(data: bytes, xbox_width: int, xbox_height: int, texture) -> bytes:
    _, _, values = texture._detect_header(data, "pc")
    code, width, height, mip_count, _, _ = values
    if (
        code != 0
        or width <= xbox_width
        or height <= xbox_height
        or width * xbox_height != height * xbox_width
        or width % xbox_width
        or (width // xbox_width) & ((width // xbox_width) - 1)
        or width > 2048
        or height > 2048
        or width % 4
        or height % 4
    ):
        raise ExportError("PC texture is not a power-of-two upscale of the Xbox BC1 texture")
    max_mips = max(width, height).bit_length()
    if mip_count != max_mips:
        raise ExportError("PC texture does not contain a complete mip chain")
    expected_size = sum(
        max(1, (width >> mip) + 3 >> 2) * max(1, (height >> mip) + 3 >> 2) * 8
        for mip in range(mip_count)
    )
    if expected_size > MAX_RESOURCE_BYTES:
        raise ExportError("PC texture payload exceeds the size limit")
    converted = texture.convert_texture(data, platform="pc")
    dds = bytearray(converted.dds)
    if (
        converted.format_name != "DXT1"
        or converted.width != width
        or converted.height != height
        or converted.mip_count != mip_count
        or len(dds) != 128 + expected_size
        or dds[:4] != b"DDS "
        or dds[84:88] != b"DXT1"
    ):
        raise ExportError("PC decoder produced an incomplete or unsupported DDS")
    struct.pack_into("<I", dds, 20, ((width + 3) // 4) * ((height + 3) // 4) * 8)
    return bytes(dds)


def skip_exact(stream, count: int) -> None:
    while count:
        block = stream.read(min(count, 4 << 20))
        if not block:
            raise ExportError("Compressed archive payload ended unexpectedly")
        count -= len(block)


def find_duplicate_identities(
    effective: dict[str, SourceEntry], identities: set[tuple[str, int, int, int]], fbrb, texture
) -> dict[tuple[str, int, int, int], set[str]]:
    wanted_dimensions = {(width, height) for _, width, height, _ in identities}
    by_archive: dict[pathlib.Path, list[SourceEntry]] = defaultdict(list)
    for source in effective.values():
        if source.entry.asset_type == "XenonTexture":
            by_archive[source.archive_path].append(source)
    found: dict[tuple[str, int, int, int], set[str]] = defaultdict(set)
    for archive_path, sources in by_archive.items():
        sources.sort(key=lambda source: source.entry.offset)
        with archive_path.open("rb") as archive:
            info = sources[0].info
            archive.seek(info.payload_offset)
            payload = gzip.GzipFile(fileobj=archive) if info.payload_compressed else archive
            position = 0
            for source in sources:
                entry = source.entry
                if entry.size > MAX_RESOURCE_BYTES:
                    raise ExportError(f"Cannot check oversized Xbox texture for ambiguity: {entry.path}")
                if entry.offset < position:
                    data = read_source(source, fbrb)
                else:
                    skip_exact(payload, entry.offset - position)
                    data = payload.read(entry.size)
                    if len(data) != entry.size:
                        raise ExportError(f"Truncated Xbox texture resource: {entry.path}")
                    position = entry.offset + entry.size
                try:
                    _, _, values = texture._detect_header(data, "xbox360")
                except texture.CorruptDataError as error:
                    try:
                        values = texture._header_values(data, ">", data[:3] == b"RES")
                    except texture.CorruptDataError:
                        raise ExportError(
                            f"Cannot rule out an ambiguous Xbox texture: {entry.path}"
                        ) from error
                    if values[0] == 0 and (values[1], values[2]) in wanted_dimensions:
                        raise ExportError(
                            f"Cannot identify a potentially ambiguous Xbox texture: {entry.path}"
                        ) from error
                    continue
                code, width, height, _, _, header_size = values
                if code != 0 or (width, height) not in wanted_dimensions:
                    continue
                base_size = width * height // 2
                if header_size + base_size > len(data):
                    raise ExportError(f"Truncated Xbox base mip: {entry.path}")
                identity = (
                    hashlib.sha256(data[header_size : header_size + base_size]).hexdigest(),
                    width,
                    height,
                    base_size,
                )
                if identity in identities:
                    found[identity].add(entry.path.casefold())
    return found


def validate_output_path(output: pathlib.Path, input_roots: list[pathlib.Path]) -> pathlib.Path:
    resolved = output.resolve()
    for root in input_roots:
        if resolved.is_relative_to(root.resolve()):
            raise ExportError(f"Output must be outside source installation: {root}")
    return resolved


def write_pack(output: pathlib.Path, replacements: list[tuple[tuple, str, bytes]]) -> None:
    if output.exists() and not output.is_dir():
        raise ExportError(f"Output is not a directory: {output}")
    output.mkdir(parents=True, exist_ok=True)
    paths = [output / f"{identity[0]}.dds" for identity, _, _ in replacements]
    paths.append(output / MANIFEST_NAME)
    for path in paths:
        if path.exists():
            raise ExportError(f"Refusing to overwrite existing output: {path}")
    lines = [MANIFEST_MAGIC]
    for identity, name, _ in replacements:
        digest, width, height, base_size, mip_digest, mip_size = identity
        if any(character in name for character in "\t\r\n"):
            raise ExportError(f"Resource path cannot be stored in a manifest: {name!r}")
        lines.append(
            f"{digest}\t{width}\t{height}\t{base_size}\t{mip_digest}\t{mip_size}"
            f"\t{digest}.dds\t{name}"
        )
    created: list[pathlib.Path] = []
    try:
        for path, (_, _, dds) in zip(paths, replacements):
            with path.open("xb") as file:
                created.append(path)
                file.write(dds)
        with paths[-1].open("x", encoding="utf-8", newline="\n") as file:
            created.append(paths[-1])
            file.write("\n".join(lines) + "\n")
    except OSError:
        for path in reversed(created):
            path.unlink()
        raise


def export_with_plugin(args, xbox_root, pc_root, output, fbrb, texture) -> None:
    xbox_targets = read_manifest(xbox_root / "package.mft", args.bundle)
    pc_targets = read_manifest(pc_root / "Dist" / "win32" / "package.mft", args.bundle)
    xbox_entries = effective_entries(xbox_targets, {"game": xbox_root / "dist" / "xenon"}, fbrb)
    pc_entries = effective_entries(
        pc_targets, {"game": pc_root / "Dist" / "win32", "package": pc_root / "Package"}, fbrb
    )
    replacements = []
    identities = set()
    for name in args.asset:
        key = name.casefold()
        xbox = xbox_entries.get(key)
        pc = pc_entries.get(key)
        if xbox is None or xbox.entry.asset_type != "XenonTexture":
            raise ExportError(f"Xbox texture not found in the effective bundle: {name}")
        if pc is None or pc.entry.asset_type != "ITexture":
            raise ExportError(f"PC texture not found in the effective bundle: {name}")
        identity = xbox_identity(read_source(xbox, fbrb), texture)
        if any(existing[0] == identity[0] for existing in identities):
            raise ExportError(f"Selected Xbox textures have an ambiguous identity: {name}")
        identities.add(identity[:4])
        dds = checked_pc_dds(read_source(pc, fbrb), identity[1], identity[2], texture)
        replacements.append((identity, xbox.entry.path, dds))
    duplicates = find_duplicate_identities(xbox_entries, identities, fbrb, texture)
    for identity, name, _ in replacements:
        aliases = duplicates.get(identity[:4], set())
        if aliases != {name.casefold()}:
            raise ExportError(f"Xbox texture identity is ambiguous for {name}: {sorted(aliases)}")
    write_pack(output, replacements)
    for identity, name, dds in replacements:
        pc_height, pc_width = struct.unpack_from("<II", dds, 12)
        print(
            f"Prepared {name}: Xbox {identity[1]}x{identity[2]}, "
            f"PC {pc_width}x{pc_height}, source SHA-256 {identity[0]}"
        )
    print(f"Override pack written to {output}")


def export(args) -> None:
    if not args.asset or len(args.asset) > MAX_SELECTED_TEXTURES:
        raise ExportError(f"Select between 1 and {MAX_SELECTED_TEXTURES} textures with --asset")
    xbox_root = args.xbox_root.resolve(strict=True)
    pc_root = args.pc_root.resolve(strict=True)
    plugin_root = args.plugin_root.resolve(strict=True)
    output = validate_output_path(args.output, [xbox_root, pc_root, plugin_root])
    fbrb, texture = load_plugin(plugin_root)
    try:
        export_with_plugin(args, xbox_root, pc_root, output, fbrb, texture)
    except fbrb.CorruptDataError as error:
        raise ExportError(f"The BC2 plugin could not decode a source: {error}") from error


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pc-root", type=pathlib.Path, required=True)
    parser.add_argument("--xbox-root", type=pathlib.Path, required=True)
    parser.add_argument("--plugin-root", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    parser.add_argument("--bundle", default="game:levels/sp_02/level-00.fbrb")
    parser.add_argument("--asset", action="append", default=[])
    args = parser.parse_args()
    try:
        export(args)
    except (ExportError, OSError, UnicodeError, ImportError, ValueError) as error:
        print(f"Texture export failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
