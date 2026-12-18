# File formats

Last verified: 2026-11-02

This document records the current Frostbite 1.5 file-format findings for the
Xbox 360 release of Battlefield: Bad Company 2 and relates them to public PC
tooling. Its main purpose is to guide a future standalone format library and
Blender importer.

Related documents:

- [Architecture](./Architecture.md)
- [Networking](./Networking.md)
- [Rendering](./Rendering.md)

## Evidence labels

Statements in this document use the following confidence levels:

- **Verified locally**: observed directly in the supported Xbox 360 extraction.
- **Verified in public tooling**: implemented or documented by the referenced
  PC tools.
- **Candidate**: strongly suggested by matching layouts, but still needs
  broader corpus tests.
- **Unknown**: insufficient evidence; preserve bytes and avoid assumptions.

## Compatibility objective

The importer should share as much structure as possible with the PC version:

1. Use one `FbRB` archive reader and DBX object model.
2. Normalize platform differences through explicit endian and payload codecs.
3. Expose one platform-neutral scene and asset representation to Blender.
4. Keep Xbox-specific texture tiling, shader payloads, and other GPU details
   behind decoder interfaces.

This lets public PC projects remain useful without incorrectly assuming that a
PC GPU payload can be consumed unchanged on Xbox 360 data.

## Extracted Xbox 360 corpus

The supported disc extraction contains 693 files:

| Outer file type | Count | Purpose |
| --- | ---: | --- |
| `.fbrb` | 630 | Frostbite resource bundle archive |
| `.res` | 28 | Loose resource payloads, mostly movies plus one heightmap |
| `.hpd` | 25 | AI path data |
| `.xex` | 3 | Default, Splash, and Game executables |
| `.manifest` | 1 | Xbox system update manifest |
| `.mft` | 1 | Game package/bundle mapping |
| `.zz` | 1 | Compressed/configuration container |
| Extensionless | 4 | Package/update metadata |

The 630 Xbox archives contain 384,241 metadata entries:

- 251,251 entries have a nonzero not-deleted flag.
- 132,990 entries are tombstones/deleted records.
- All 630 metadata headers report version `2`.
- 619 payload sections are gzip-compressed.
- 11 payload sections are stored uncompressed.
- Every archive parsed with the format described below.

Two stored on-demand archives contain a retail metadata inconsistency:
`ondemand_awards-00.fbrb` and `ondemand_sounds-00.fbrb` under-report their
payload size by exactly 64 bytes. In both files the final active entry ends at
the physical end of the stored payload. The reader accepts only this narrow
combination; it does not generally trust entry ranges beyond the declared
size.

Embedded original extensions, including tombstones:

| Extension | Entries |
| --- | ---: |
| `.res` | 251,136 |
| `.dbx` | 133,079 |
| `.bin` | 25 |
| `.dbmanifest` | 1 |

## FbRB archives

Status: **Verified locally** and **verified in public PC tooling**.

Xbox archives use the same outer `FbRB` version 2 envelope documented by
Powback's PC extractor.

### Archive header

All integer fields in the archive metadata are big-endian.

| Offset | Size | Field |
| ---: | ---: | --- |
| `0x00` | 4 | ASCII magic `FbRB` |
| `0x04` | 4 | Compressed metadata size |
| `0x08` | variable | Gzip-compressed metadata, optionally zero-padded |
| after metadata | variable | Payload, optionally gzip-compressed |

### Decompressed metadata

| Field | Size | Meaning |
| --- | ---: | --- |
| Version | 4 | `2` in every inspected Xbox archive |
| String-table size | 4 | Byte length of the string table |
| String table | variable | NUL-terminated paths and resource type names |
| File count | 4 | Number of 24-byte entries |
| File entries | `count * 24` | Six big-endian `u32` values per entry |
| Payload-compressed flag | 1 | `1` for gzip, `0` for stored |
| Uncompressed payload size | 4 | Expected payload size after decompression |

Each 24-byte file entry contains:

1. Path offset relative to the string table.
2. Not-deleted flag (`0x00000000` or normally `0x00010000`).
3. Offset into the uncompressed payload.
4. Payload size.
5. Alternate payload size.
6. Resource-type offset relative to the string table.

The alternate size normally matches the payload size. Tools must preserve it
because public tooling reports at least one exception.

### Extraction names

Original archive entries generally use `.res`, `.dbx`, `.bin`, or
`.dbmanifest`. The `.res` extension alone does not identify the resource
schema. The metadata's resource-type string does.

A lossless extractor should therefore map:

```text
Objects/.../Model_Mesh_lod0_data.res + type MeshData
    -> Objects/.../Model_Mesh_lod0_data.meshdata
```

Deleted entries and `<non-resource>` entries also need explicit representation
so repacking does not lose metadata.

### Reader requirements

- Index archives without decompressing every payload.
- Decompress payloads lazily.
- Validate every path/type offset against the string table.
- Validate `payload_offset + payload_size`.
- Preserve duplicate paths and tombstones.
- Do not trust the alternate size as an allocation bound.
- Support archives larger than 2 GiB in APIs even though the inspected largest
  archive is about 656 MB.

Metadata decompression accepts zero bytes after the complete gzip member
because retail metadata regions may be padded. Payload decompression is
otherwise strict about CRC, stream termination, and expected output size.
Logical package overlays may concatenate complete gzip members from multiple
physical sources; the payload reader therefore supports concatenated members.
For stored payloads, bytes beyond the declared logical size must be zero
padding unless the exact 64-byte retail correction described above applies.

## DBX object graphs

Status: **Verified in public PC tooling**; the Xbox corpus contains 133,079 DBX
entries in the same archive namespace.

DBX stores Frostbite partitions, instances, fields, arrays, references, and
complex values. It is the primary scene/object graph above raw resource
payloads.

### Container

Powback's converter recognizes:

| Field | Encoding |
| --- | --- |
| Magic | 8 bytes, ASCII `{binary}` |
| Header | Four big-endian `u32` values |
| String offsets | `string_count` big-endian `u32` values |
| Strings | NUL-terminated |
| Payload | Token stream using LEB128 string indices |

The four header values are interpreted as total/payload offset information, a
zero field, a relative string/payload offset, and the number of strings.

### Token stream

The public converter treats the high nibble of the token descriptor as a value
kind and the low nibble as an attribute count:

| Kind | Public-tool interpretation |
| --- | --- |
| `0xA` | Container with nested elements |
| `0x2` | String/reference/empty value |
| `0x7` | Numeric array |
| `0x6` | Boolean or small byte value |
| Prefix `0` | End current container |

Element names, attribute names, and string values are references into the
string table. Numeric arrays store a count, element width, and big-endian
values. Observed widths include 2, 4, and 8 bytes.

### Importer object model

The first Blender-oriented object model should preserve:

- Partition GUID.
- Primary instance and export mode.
- Instance type, GUID, and ID.
- Fields with either scalar text or a GUID/path reference.
- Nested complex values.
- Arrays of items or complexes.
- Raw token/value bytes for unrecognized cases.

Do not flatten GUID references during parsing. Scene assembly needs to resolve
chains such as:

```text
Entity.ReferenceObjectData
  -> blueprint/object reference
  -> static model entity
  -> mesh asset partition
  -> MeshData resource
  -> material/shader-set references
  -> texture resources
```

## Resource inventory

Selected Xbox resource-type counts, including only the exact type named by the
archive metadata:

| Resource type | Entries | Blender/runtime relevance |
| --- | ---: | --- |
| `MeshData` | 5,720 | Vertex/index payloads |
| `RigidMeshSet` | 2,013 | Mesh asset metadata |
| `SkinnedMeshSet` | 601 | Skinned mesh metadata |
| `CompositeMeshSet` | 526 | Multi-part/destructible models |
| `TreeMeshSet` | 123 | Vegetation models |
| `XenonTexture` | 4,671 | Xbox texture payloads |
| `TerrainHeightfield` | 321 | Terrain elevation tiles |
| `Terrain` | 33 | Terrain metadata |
| `VisualTerrain` | 33 | Terrain render data |
| `TerrainMaterialMap` | 33 | Terrain material assignment |
| `WaterMesh` | 33 | Water geometry |
| `VisualWater` | 33 | Water render data |
| `HavokPhysicsData` | 1,971 | Collision/physics data |
| `OccluderMesh` | 539 | Visibility geometry |
| `SootMesh` | 80 | Destruction/scorch geometry |
| `IrradianceVolume` | 53 | Baked lighting |
| `WeatherSystem` | 29 | Weather configuration |
| `XenonPixelShader` | 87 | Xbox shader microcode |
| `XenonVertexShader` | 12 | Xbox shader microcode |
| `Wave` | 117,730 | Audio data |
| `BinkMemory` | 48 | Video data |

The type list is not a schema. Every decoder should key off both resource type
and platform profile.

## MeshData

Status: **Shared layout and big-endian encoding verified across the supported
rigid-static corpus; other mesh families remain incomplete**.

Powback's PC Blender importer reads the following logical structure:

### Mesh header

| Field | Type |
| --- | --- |
| Mesh type | `u32` |
| Unknown | `u16` |
| Subset count | `u8` |

### Per-subset header

| Field | Type |
| --- | --- |
| Name | NUL-terminated string |
| Primitive count | `u32` |
| Vertex count | `u32` |
| Index offset | `u32` |
| Vertex offset | `u32` |
| Vertex stride | `u8` |
| Primitive type | `u8` |
| Bones per vertex | `u8` |
| Bone count | `u8` |
| Secondary/unknown count | `u16` |
| Bone IDs | `bone_count * u16` |

The public importer then expects:

- One extra byte per subset, with a known unresolved optionality issue.
- A 28-byte unknown block.
- Vertex data.
- A 16-bit index-data region.

The PC importer assumes little-endian integers and reads positions as either
half floats or 32-bit floats. It assumes triangle-list indices and lets the
user or caller select UV and bone-weight offsets.

### Xbox validation sample

`AmmoBox_Mesh_lod0_data` begins with:

```text
00 00 00 01 00 00 02
```

Big-endian interpretation gives:

```text
mesh_type = 1
unknown = 0
subset_count = 2
```

The first subset decodes plausibly only as big-endian:

```text
primitive_count = 3130
vertex_count = 3380
index_offset = 0
vertex_offset = 0
vertex_stride = 32
primitive_type = 3
bones_per_vertex = 1
bone_count = 1
secondary_count = 1
```

This is strong evidence that the PC and Xbox logical structures match while
multi-byte Xbox fields are byte-swapped. It is not yet proof that every vertex
declaration, packed attribute, or mesh type is identical.

### Current rigid-static decoder

The runtime parser derives the shared vertex and index regions from all subset
ranges and validates the entire resource before decoding. It recognizes:

- Zero, one, or two extra bytes per subset when exactly one resource-size
  layout is valid.
- The 28-byte block before vertex data.
- Triangle-list (`3`) and triangle-strip (`5`) index-region sizing at the
  container level.
- Up to 15 bytes of zero tail padding.

The native static decoder is deliberately narrower: mesh type and unknown
field must both be zero, subsets must be unskinned triangle lists, positions
are the first three big-endian half floats, texture coordinates are the last
two big-endian half floats when the stride is at least 12 bytes, and indices
are big-endian `u16`. Unsupported layouts are classified rather than guessed.

Observed subset labels encode both LOD/node information and a surface name,
for example:

```text
lod0|BarrierSandbag_1_Sandbags_Top
export|lod0|Log_t01v01_Br_Dy_LogBark
```

Material matching uses the longest `_<SurfaceShaders.Name>` suffix.
`_ZOnly` suffixes identify depth-only duplicates and are not treated as
missing materials.

### Blender decoder strategy

- Parse the shared header using a platform endian policy.
- Derive vertex and index region bounds before reading attributes.
- Treat vertex declarations as data-driven records, not hard-coded UV
  offsets.
- Decode half and float positions only after validating bounds and scale.
- Preserve subset names and material slots.
- Convert coordinate systems in a dedicated scene layer.
- Retain original indices and packed attributes in custom data for debugging.
- Add skinned meshes only after bone-index and weight encodings are verified.

Powback's historical importer uses transforms such as `(x, -z, y)` in one
path, while its Unity loader contains different conversion workarounds.
Coordinate conversion must therefore be calibrated against known in-game
objects rather than copied blindly.

## Textures

Status: **Xbox header, tiled block addressing, packed mip tails, and BC
decoding verified for the supported corpus**.

Powback's PC `.itexture` loader reads eight little-endian `u32` values:

```text
unknown_1
unknown_2
format
unknown_4
width
height
unknown_5
mip_count
```

It then reads `mip_count` 32-bit mip sizes, skips to byte offset 92, and treats
the remaining bytes as texture data.

The historical format mapping in that loader includes:

- `0` and `18`: DXT1/BC1.
- `1`: treated as DXT1, with a note that it should be DXT3/BC2.
- `2`, `19`, and `20`: DXT5/BC3.
- `9` and `10`: RGBA32.

This mapping is useful evidence, not a complete specification.

A representative Xbox `XenonTexture` begins with eight plausible big-endian
words:

```text
[3, 0, 10, 0, 256, 256, 0, 1]
```

The current parser validates version `3`, dimensions, mip count, declared
payload size, texture type, depth, and source format. The decoder supports 2D
and cube resources, 32-block tiling, 4096-byte mip storage alignment, packed
mip tails, and the Xenon byte swap within each 16-bit pair. Supported source
formats map to BC1 (`0`, `18`), BC2 (`1`), BC3 (`2`), and BC5 (`19`, `20`).

The first native opaque renderer accepts only non-array 2D BC1/BC2/BC3
diffuse textures. Cube maps and BC5 decode into neutral resources but are not
bound as diffuse color. Volume textures and uncompressed formats remain
unsupported. The PC and Xbox codecs should continue to share metadata and
output APIs, not raw payload assumptions.

## Terrain

Status: **Archive/object references verified; binary resource schemas are
incomplete**.

Relevant types include:

- `TerrainHeightfield`.
- `Terrain`.
- `VisualTerrain`.
- `TerrainMaterialMap`.
- `WaterMesh`.
- `VisualWater`.

Powback's editor resolves `TerrainEntityData` and
`TerrainHeightfieldData` through DBX and builds Unity terrain from the extracted
resources. FBOneTools also advertises heightfield preview and experimental
console-to-PC conversion for terrain and water resources.

Recommended Blender order:

1. Parse terrain DBX metadata and extents.
2. Decode heightfield tiles to a neutral 16-bit height grid.
3. Validate tile orientation and scale against DBX bounds.
4. Build one mesh or Blender terrain tile per source tile.
5. Decode material maps and layer assignments.
6. Add water and vegetation after base terrain alignment is stable.

Do not infer terrain byte order from the first word alone. A representative
Xbox heightfield has a plausible big-endian floating-point header, but the full
schema still needs differential tests against PC output.

## Materials and shaders

DBX mesh partitions contain `Render.MeshShaderSetAsset` instances and
`SurfaceShaders` arrays. Public tooling follows those references into shader
databases and texture paths.

The SP_02 `shaders/Single.res` file is a big-endian Xbox variant of the
version-120 BFBC2 DX9 shader database documented by the MIT-licensed
BFBC2 Tool Suite. Its validated section order is:

1. Inclusive-size parameter blocks.
2. Binding records (`u16` count, then `4 * count + 2` bytes).
3. Register records (`u32` count, then `4 * count` bytes).
4. Vertex shaders: GUID, code, three table references, element count, and an
   Xbox declaration tail of `12 * element_count + 16` bytes.
5. Pixel shaders with the same core record but no declaration tail.
6. `0x30`-byte program records with four references at offset `0x20`.
7. `0x58`-byte program keys and `0x59`-byte vertex layouts.
8. Named entries, fragments, and parts: NUL-terminated name plus GUID.
9. Groups: GUID, count, and big-endian `u16` program indices.

The bounded parser validates counts, sizes, every cross-table reference,
duplicate group GUIDs, strings, and exact end of file. The 7,675,794-byte
SP_02 database consumes exactly and contains 1,363 entries, 5,598 programs,
and 1,864 parameter blocks. Texture identities are collected from the two
program parameter blocks and referenced vertex/pixel shader parameter blocks;
candidate strings are NUL terminated and limited to `0x80` bytes.

Mesh material resolution:

- Resolves local and external mesh shader-set DBX partitions.
- Chooses external variants by actual shader-database entry coverage instead
  of a level-specific hard-coded name.
- Finds the longest surface-name suffix in each encoded subset label.
- Classifies each texture as a color layer, a layer mask, or another map.
  Layer masks are `Msk_` textures, the `_MASK` directory, names containing
  `mask` or `decal`, and the `_OcRGB`, `_Oc_RGB`, and `_Oc` suffixes.
  Normal, specular, occlusion, height, and alpha maps are other maps.
- Ranks color layers by suffix (`_C`, `_D`, `_Color`, `_Diffuse`,
  `_Albedo`, `_RGB`) and by whether they sit beside the mesh. Shared `Dt_`
  library layers rank below a mesh color map, and `_TRASH` overlays rank
  last.
- Marks a material `layered` when it has a layer mask or more than one color
  layer. The selected texture is then only its base layer.
- Keeps exact-score ties as explicit ambiguity and resolves the selected
  texture through the effective package overlay without arbitrary
  first-match behavior.

BFBC2 prop materials are layered. An `OcRGB` texture holds occlusion and
layer weights rather than color (`BuildingBlocks_OcRGB` averages
(155, 0, 53); the decoded BuildingBlocks shaders read only its red channel). It blends several tiled `Dt_` color layers, often with a
`_TRASH/Snow/Snow_Trash_01_C` overlay gated by `Snow_TrashMask_01`. `Dt_`
textures are real color; `Dt_RazorWire` is the razor wire's only texture.
Shader-database layouts below were validated on every record of the SP_02
database (`bfbc2_shader_database_test <Single.res>` checks them):

- **Parameter-block texture table.** The table offset is the `u32` at
  `0x04` (always `0x20`) and the texture count the `u16` at `0x1A`. Each
  record is 140 bytes: a slot byte (the next byte is sometimes 1), 3 bytes,
  a 128-byte NUL-padded path, and 8 zero bytes. The table ends at the `u32`
  at `0x0C`. Only a program's pixel parameter block has textures. All 1,864
  blocks parse this way.
- **Slot = sampler register = fetch constant.** Of 12,739 program texture
  records, 12,650 name a sampler register of the program's pixel shader
  constant table, and the microcode fetches that register as the texture
  fetch constant of the same index (checked by disassembly for the
  BuildingBlocks, Boulder, and razor-wire shaders). The other 89 are
  textures that a reduced program variant does not sample. Sampler 0 is
  `outdoorLightShadowmapTexture` in lit shaders.
- **Shader code** is an Xbox 360 shader container: magic `0x102A1100`
  (pixel) or `0x102A1101` (vertex), then header words 1 (data offset),
  2 (data size, to end of code), 4 (offset of the constant-table size word;
  the D3DX constant table follows it), and 6 (shader info). The info starts
  with the literal-block size and microcode size; the data section is the
  literal block followed by the big-endian microcode. In pixel shaders the
  literals are the compiler's float constants, ending at `c251`. All 2,767
  shaders parse this way.
- **Vertex declaration tail.** The element count includes the terminating
  element (stream `0xFF`). Elements are D3DVERTEXELEMENT9 records (`u16`
  stream, `u16` offset, `u32` type, method, usage, usage index, pad). Every
  SP_02 element is `TEXCOORD` with a distinct usage index. The vertex
  shader's info block lists its inputs (count at `+0x1C`, words from
  `+0x28`: vfetch slot in bits 0-11, usage in 12-15, usage index in 16-19).
  BuildingBlocks vertices are 32 bytes: position (`FLOAT16_4`, index 0),
  normal and tangent (`0x2A2190`, indices 1-2), and four `FLOAT16_2` sets at
  offsets 16-28 (indices 3-6). The tiling UV is index 6 (offset 28, the set
  the rigid decoder reads); the `OcRGB` occlusion UV is index 4 (offset 20).

The decoded BFBC2 prop materials are in the native rendering plan's
[layered material decode](./Implementation/NativeRenderingPlan.md#layered-material-decode).
The renderer recognizes them by `HashXenonShaderCode` (FNV-1a over the
microcode dwords and literal float bits), so the database indices above
need not be stable.

Across the 45 unique subset definitions currently reached in SP_02, 23 have a
selected color texture (15 of them layered), 15 are `_ZOnly` depth
duplicates, one has no shader database entry, and six are ambiguous (all
layered). All 23 selected textures map to present, unambiguous
`XenonTexture` resources.

For a Blender importer:

- Resolve material and texture identity through DBX first.
- Map known semantic texture slots to Principled BSDF inputs.
- Preserve unknown shader parameters as custom properties.
- Do not attempt to execute or translate Xenon shader microcode.
- Use shader databases as material metadata, not as the first rendering
  implementation target.

Xbox `XenonVertexShader` and `XenonPixelShader` payloads are platform-specific.
PC DX9/DX10/DX11 shader records can still help identify parameter names and
material groupings, but they are not binary-compatible shaders.

## Package manifest and loose files

`package.mft` is readable text containing `BundleSource` and `BundleTarget`
records. Its supported revision contains 330 logical sources and 429 physical
targets.

A source with one target is a file alias. A source with multiple targets is a
logical composite, not a choice between equivalent files. For example:

```text
BundleSource game:levels/sp_01/level-00.fbrb
BundleTarget game:levels/sp_01/level-00.fbrb
BundleTarget game:levels/sp_common/level-00.fbrb
```

The final archive is formed by taking the last target as the common base, then
applying earlier targets in reverse order. Active entries add or replace paths;
zero-flag entries are tombstones that remove inherited paths. The SP_01 level
delta has 6,099 paths that overlap active `sp_common` entries with tombstones.
Opening the delta by itself therefore omits required resources such as
`Weather/Default/States/NoLighting.dbx`.

The runtime materializes the selected level's composites in its cache. It
builds merged metadata while retaining each target's original gzip payload as
a concatenated gzip member, so no resource payload needs to be decoded or
re-encoded. `--package_overlay_level` selects the logical level directory and
defaults to `levels/sp_01`.

A tooling VFS or Blender extractor must apply the same alias, replacement, and
tombstone rules rather than assuming every logical path has one physical
archive.

Loose `.res` files have no surrounding archive entry to supply a resource type.
Type must come from a DBX reference, path convention, or validated magic.

`.hpd` files are AI navigation/path data. They should remain opaque until
terrain and static scene import are stable.

## Proposed tooling architecture

Keep the core format code independent of Blender:

```text
bfbc2_formats
  archive/
    fbrb_index
    fbrb_payload
    package_manifest
  dbx/
    token_reader
    partition_model
    reference_resolver
  resources/
    meshdata
    texture
    terrain
    material
  platform/
    pc
    xenon
  scene/
    neutral_scene
    diagnostics

bfbc2_blender
  import_operator
  mesh_adapter
  material_adapter
  terrain_adapter
  scene_collection_adapter
```

The neutral layer should expose typed arrays and references, not Blender
objects. This enables unit tests, command-line conversion, runtime reuse, and
future exporters.

## Blender importer milestones

### Phase 0: archive browser

- Open one or more FbRB archives.
- Apply package mappings.
- List paths, resource types, sizes, and tombstones.
- Extract selected entries without loading whole archives into memory.

### Phase 1: DBX explorer

- Decode partitions and instances.
- Navigate GUID/path references.
- Export diagnostic JSON without changing numeric representations.

### Phase 2: static meshes

- Import rigid `MeshData`.
- Create subsets/material slots.
- Support half and float positions.
- Validate normals, UVs, winding, and bounds.

### Phase 3: textures and materials

- Decode PC `.itexture`.
- Decode/untile Xbox `.xenontexture`.
- Resolve shader-set texture references.
- Build approximate Blender materials.

### Phase 4: level assembly

- Resolve map partitions.
- Place static objects using DBX transforms.
- Preserve source GUIDs as custom properties.
- Organize collections by Frostbite type and source partition.

### Phase 5: terrain and water

- Heightfield tiles.
- Material maps.
- Water meshes and planes.
- Vegetation placement.

### Phase 6: advanced assets

- Skinned/composite meshes.
- Skeletons and Granny animation resources.
- Destruction parts.
- Collision visualization.
- Irradiance/weather metadata.

Writing archives or game-ready maps should remain out of scope until the
reader is corpus-tested and round-trip metadata preservation is proven.

## Validation strategy

- Use metadata-only fixtures created by the tests, not copied game assets.
- Let users point tests at their legally obtained local extraction.
- Hash local samples and record paths/sizes, but do not commit payloads.
- Test bounds failures and malformed gzip/string/entry data.
- Compare PC and Xbox decoded neutral objects rather than raw bytes.
- Render known meshes in Blender and compare against emulated in-game captures.
- Track unsupported resource types explicitly.
- Keep endian policy visible in every binary reader.

## Public-tool interoperability

### Powback map editor

Inspected revision:
`9dd166eecd937392c43a1f9ef88e959438129ab7` (2020-09-28).

Useful concepts:

- FbRB archive structure and lossless type-to-extension mapping.
- DBX token and object hierarchy.
- MeshData subset layout.
- Historical Blender mesh importer.
- Unity scene traversal and GUID resolution.
- PC texture and shader-database observations.

Limitations:

- Python 2.7 and an old Blender API.
- Several hard-coded UV/float/winding workarounds.
- Incomplete format detection.
- No license file was present in the inspected revision. Treat the source as
  research/reference material unless reuse permission or licensing is
  clarified.

### FBOneTools

FBOneTools is a GPLv3 Frostbite 1 tool suite that advertises FbRB and DBX
editing, PC texture/heightfield preview, partial Xenon texture preview, and
experimental console-to-PC conversion for selected terrain/water resources.
Its platform-porting model supports the same shared-structure/separate-codec
approach proposed here.

## Legal and repository rules

- Users must provide their own legally obtained game files.
- Do not commit extracted archives, decoded resources, generated guest code, or
  converted game assets.
- Do not copy third-party source without compatible licensing.
- Prefer independently written parsers backed by observable format behavior.
- Export only user-authored or user-owned content.

## References

- [Powback/Bad-Company-2-Map-Editor](https://github.com/Powback/Bad-Company-2-Map-Editor)
- [Powback archive.py at the inspected revision](https://github.com/Powback/Bad-Company-2-Map-Editor/blob/9dd166eecd937392c43a1f9ef88e959438129ab7/Extractor/Python%20Extractor/archive.py)
- [Powback DBX converter](https://github.com/Powback/Bad-Company-2-Map-Editor/blob/9dd166eecd937392c43a1f9ef88e959438129ab7/Extractor/Python%20Extractor/dbx.py)
- [Powback Blender MeshData importer](https://github.com/Powback/Bad-Company-2-Map-Editor/tree/9dd166eecd937392c43a1f9ef88e959438129ab7/Extractor/Blender%20plugin/meshdata)
- [mathewsbinny/bfbc2-tool-suite at the inspected MIT revision](https://github.com/mathewsbinny/bfbc2-tool-suite/tree/5bd9c47cdbe5f8cd3e2c36e1a5e0c5c8dd27b29d)
- [BFBC2 Tool Suite shader database format](https://github.com/mathewsbinny/bfbc2-tool-suite/blob/5bd9c47cdbe5f8cd3e2c36e1a5e0c5c8dd27b29d/bfbc2-shader-tools/FORMAT.md)
- [AnirohDev/FBOneTools](https://github.com/AnirohDev/FBOneTools)
