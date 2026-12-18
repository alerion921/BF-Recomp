import hashlib
import importlib.util
import pathlib
import struct
import sys
import tempfile
import types
import unittest


SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "Export-PcTextures.py"
SPEC = importlib.util.spec_from_file_location("bfbc2_pc_texture_export", SCRIPT)
exporter = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = exporter
SPEC.loader.exec_module(exporter)


class FakeCorruptDataError(Exception):
    pass


class FakeTexture:
    CorruptDataError = FakeCorruptDataError

    @staticmethod
    def _header_values(data, endian, wrapped):
        if len(data) < 92:
            raise FakeCorruptDataError("short header")
        code, width, height, mips = struct.unpack_from(">4I", data)
        return code, width, height, mips, 32, 92

    @classmethod
    def _detect_header(cls, data, platform):
        values = cls._header_values(data, ">", False)
        if values[0] == 99 or values[3] == 0:
            raise FakeCorruptDataError("unsupported header")
        return False, ">", values

    @classmethod
    def convert_texture(cls, data, platform):
        code, width, height, mips, _, header_size = cls._header_values(data, ">", False)
        header = bytearray(128)
        header[:4] = b"DDS "
        header[84:88] = b"DXT1"
        return types.SimpleNamespace(
            width=width,
            height=height,
            mip_count=mips,
            format_name="DXT1" if code == 0 else "DXT5",
            dds=bytes(header) + data[header_size:],
        )


class FakeFbrb:
    CorruptDataError = FakeCorruptDataError

    @staticmethod
    def read_entry_bytes(archive, info, entry, max_size):
        if entry.size > max_size:
            raise FakeCorruptDataError("oversized")
        archive.seek(info.payload_offset + entry.offset)
        return archive.read(entry.size)


def texture_resource(width, height, mips=1, code=0, payload=None):
    header = bytearray(92)
    struct.pack_into(">4I", header, 0, code, width, height, mips)
    if payload is None:
        payload = b"\x7f" * sum(
            max(1, ((width >> mip) + 3) // 4)
            * max(1, ((height >> mip) + 3) // 4)
            * 8
            for mip in range(mips)
        )
    return bytes(header) + payload


def xbox_resource(width=128, height=128, code=0, base=None, mips=None):
    base_size = width * height // 2
    base = base if base is not None else b"\x7f" * base_size
    mips = mips if mips is not None else b"\x3a" * base_size
    resource = bytearray(texture_resource(width, height, max(width, height).bit_length(),
                                          code, base + mips))
    struct.pack_into(">I", resource, 32, len(base) + len(mips))
    return bytes(resource)


class ManifestTests(unittest.TestCase):
    def test_selects_one_group_and_preserves_precedence(self):
        text = (
            "BundleSource game:other\nBundleTarget game:unused\n"
            "BundleSource game:LEVELS/SP_02/level-00.fbrb\n"
            "BundleTarget package:update.fbrb\n"
            "BundleTarget game:level.fbrb\n"
            "BundleTarget game:common.fbrb\n"
        )
        self.assertEqual(
            exporter.parse_bundle_targets(text, "game:levels/sp_02/level-00.fbrb"),
            ["package:update.fbrb", "game:level.fbrb", "game:common.fbrb"],
        )

    def test_missing_empty_and_duplicate_groups_are_errors(self):
        for text in (
            "",
            "BundleSource game:a\n",
            "BundleSource game:a\nBundleTarget game:b\n"
            "BundleSource game:a\nBundleTarget game:c\n",
        ):
            with self.subTest(text=text), self.assertRaises(exporter.ExportError):
                exporter.parse_bundle_targets(text, "game:a")

    def test_rejects_escaping_and_unknown_roots(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            self.assertEqual(
                exporter.resolve_manifest_path("game:levels/a.fbrb", {"game": root}),
                root / "levels" / "a.fbrb",
            )
            for value in ("game:../a", "game:/a", "game:a//b", "package:a", "game:a:b"):
                with self.subTest(value=value), self.assertRaises(exporter.ExportError):
                    exporter.resolve_manifest_path(value, {"game": root})

    def test_effective_entries_apply_updates_and_tombstones(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            entries = {
                "common": [
                    types.SimpleNamespace(path="keep", deleted=False),
                    types.SimpleNamespace(path="remove", deleted=False),
                    types.SimpleNamespace(path="replace", deleted=False),
                ],
                "level": [
                    types.SimpleNamespace(path="remove", deleted=True),
                    types.SimpleNamespace(path="replace", deleted=False),
                ],
                "update": [types.SimpleNamespace(path="replace", deleted=False)],
            }
            for name in entries:
                (root / name).touch()
            fbrb = types.SimpleNamespace(
                read_fbrb=lambda file: types.SimpleNamespace(
                    entries=entries[pathlib.Path(file.name).name]
                )
            )
            actual = exporter.effective_entries(
                ["game:update", "game:level", "game:common"], {"game": root}, fbrb
            )
            self.assertEqual(set(actual), {"keep", "replace"})
            self.assertEqual(actual["replace"].archive_path, root / "update")


class TextureTests(unittest.TestCase):
    def test_xbox_identity_hashes_exact_tiled_base_and_grouped_mips(self):
        base = bytes(range(256)) * 32
        mips = b"mip data" * 1024
        data = xbox_resource(base=base, mips=mips)
        identity = exporter.xbox_identity(data, FakeTexture)
        self.assertEqual(
            identity,
            (hashlib.sha256(base).hexdigest(), 128, 128, 8192,
             hashlib.sha256(mips).hexdigest(), 8192),
        )

    def test_xbox_rejects_unsupported_and_short_base(self):
        for data in (
            xbox_resource(code=1),
            xbox_resource(64, 128),
            xbox_resource(base=b"short", mips=b"short"),
            xbox_resource(mips=b""),
            xbox_resource()[:-1],
            xbox_resource(2176, 128),
            texture_resource(128, 128, mips=7),
        ):
            with self.subTest(length=len(data)), self.assertRaises(exporter.ExportError):
                exporter.xbox_identity(data, FakeTexture)

    def test_xbox_rejects_split_or_trailing_mip_allocations(self):
        split = bytearray(xbox_resource())
        struct.pack_into(">I", split, 36, 64)
        for data in (bytes(split), xbox_resource() + b"unexpected"):
            with self.subTest(length=len(data)), self.assertRaisesRegex(
                exporter.ExportError, "grouped allocation"
            ):
                exporter.xbox_identity(data, FakeTexture)

    def test_pc_dds_has_complete_mips_and_correct_linear_size(self):
        data = texture_resource(256, 256, mips=9)
        dds = exporter.checked_pc_dds(data, 128, 128, FakeTexture)
        self.assertEqual(struct.unpack_from("<I", dds, 20)[0], 32768)
        self.assertEqual(len(dds), 128 + len(data) - 92)

    def test_pc_rejects_wrong_size_format_mips_and_payload(self):
        invalid = (
            texture_resource(128, 128),
            texture_resource(256, 128),
            texture_resource(384, 384, mips=9),
            texture_resource(256, 256, code=1),
            texture_resource(256, 256, mips=8),
            texture_resource(256, 256, mips=10),
            texture_resource(256, 256, mips=9, payload=b"short"),
        )
        for data in invalid:
            with self.subTest(length=len(data)), self.assertRaises(exporter.ExportError):
                exporter.checked_pc_dds(data, 128, 128, FakeTexture)

    def test_identical_xbox_sources_are_reported_as_ambiguous(self):
        data = xbox_resource()
        identity = exporter.xbox_identity(data, FakeTexture)[:4]
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "archive"
            path.write_bytes(data)
            info = types.SimpleNamespace(payload_offset=0, payload_compressed=False)
            sources = {}
            for name in ("first", "second"):
                entry = types.SimpleNamespace(
                    path=name, asset_type="XenonTexture", offset=0, size=len(data)
                )
                sources[name] = exporter.SourceEntry(path, info, entry)
            found = exporter.find_duplicate_identities(sources, {identity}, FakeFbrb, FakeTexture)
            self.assertEqual(found[identity], {"first", "second"})

    def test_unidentifiable_matching_dimensions_fail_closed(self):
        data = texture_resource(128, 128, mips=0)
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "archive"
            path.write_bytes(data)
            info = types.SimpleNamespace(payload_offset=0, payload_compressed=False)
            entry = types.SimpleNamespace(
                path="bad", asset_type="XenonTexture", offset=0, size=len(data)
            )
            sources = {"bad": exporter.SourceEntry(path, info, entry)}
            identity = ("a" * 64, 128, 128, 8192)
            with self.assertRaisesRegex(exporter.ExportError, "potentially ambiguous"):
                exporter.find_duplicate_identities(sources, {identity}, FakeFbrb, FakeTexture)


class OutputTests(unittest.TestCase):
    def test_output_must_be_outside_each_source_root(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            source = root / "source"
            source.mkdir()
            with self.assertRaises(exporter.ExportError):
                exporter.validate_output_path(source / "mods", [source])
            self.assertEqual(exporter.validate_output_path(root / "mods", [source]), root / "mods")

    def test_pack_is_written_once_and_never_overwrites(self):
        identity = ("a" * 64, 128, 128, 8192, "c" * 64, 8192)
        replacement = (identity, "textures/a.res", b"synthetic dds")
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            exporter.write_pack(root, [replacement])
            manifest = (root / exporter.MANIFEST_NAME).read_text(encoding="utf-8")
            self.assertIn(exporter.MANIFEST_MAGIC, manifest)
            self.assertIn("textures/a.res", manifest)
            with self.assertRaises(exporter.ExportError):
                exporter.write_pack(root, [replacement])
            self.assertEqual((root / f"{identity[0]}.dds").read_bytes(), b"synthetic dds")

    def test_failed_duplicate_write_removes_only_new_files(self):
        identity = ("a" * 64, 128, 128, 8192, "c" * 64, 8192)
        replacement = (identity, "textures/a.res", b"synthetic dds")
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            existing = root / "unrelated"
            existing.write_bytes(b"keep")
            with self.assertRaises(FileExistsError):
                exporter.write_pack(root, [replacement, replacement])
            self.assertEqual(existing.read_bytes(), b"keep")
            self.assertFalse((root / f"{identity[0]}.dds").exists())


if __name__ == "__main__":
    unittest.main()
