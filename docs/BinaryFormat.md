# `.cyprisme` Binary Format Specification (v1.1)

## General Rules

- **Endianness**: strictly little-endian for all multi-byte integers and IEEE-754 floats.
- **Determinism**: all padding bytes are zero-initialized; sections and pages are emitted in canonical sorted order. Re-cooking identical input produces bit-for-bit identical output.
- **Alignment**: the file header is 64 bytes; all sections and streaming page blobs are 16-byte aligned.

## 64-Byte File Header

| Offset | Size | Type | Field |
| --- | --- | --- | --- |
| 0 | 8 | `char[8]` | Magic: `"CYPRISME"` |
| 8 | 2 | `u16` | `formatVersionMajor` (`1`) |
| 10 | 2 | `u16` | `formatVersionMinor` (`1` for current files; `0` for v1.0) |
| 12 | 4 | `u32` | `meshFlags` (`MeshFlags` bitmask) |
| 16 | 8 | `u64` | `contentHash64` (XXH64 over `[64 .. totalFileSize)`) |
| 24 | 4 | `u32` | `sectionCount` |
| 28 | 4 | `u32` | `sectionDirectoryOffset` (`64`) |
| 32 | 8 | `u64` | `totalFileSize` |
| 40 | 24 | `u8[24]` | Reserved (zero) |

## Section Directory (`24 bytes` per entry)

Each entry contains `{ u32 sectionType, u32 flags, u64 offset, u64 size }`:

| ID | SectionType | Description |
| --- | --- | --- |
| 1 | `MeshHeader` | Local AABB, bounding sphere, quantization config, meshlet limits, max LOD, submesh ranges. |
| 2 | `MaterialsAndSurfaceFlags` | Material slot names, `SurfaceFlags`, `alphaCutoff`, user tags. |
| 3 | `DagHierarchy` | `GpuClusterGroup[]` and `GpuDagNode[]` for crack-free cut evaluation. |
| 4 | `StreamingPageTable` | Per-page offsets, compressed/uncompressed sizes, LOD bounds, XXH64 page hashes. |
| 5 | `StreamingPagesBlob` | Independently compressed SoA streaming pages (`meshopt_encodeVertexBufferLevel` v1 + `meshopt_encodeIndexSequence`). |
| 6 | `SkeletalData` | Skeleton bones, inverse bind matrices, per-meshlet bone lists & conservative envelopes. |
| 7 | `MorphTargets` | Sparse morph target position/normal deltas sorted by vertex index. |
| 8 | `RtMetadata` | Fallback LOD, dynamic update flag, spatially coherent `RtClusterGroupRange[]`. |
| 9 | `CollisionProxy` | Optional simplified seam-welded proxy filtered on `SurfaceFlags::BlocksCollision`. |
| 10 | `VisibilityProxy` | Optional simplified proxy filtered on `SurfaceFlags::BlocksVisibility` (with selective `UV0` on `AlphaTested`). |
| 11 | `UserChunks` | Opaque extension chunks identified by `u32 fourCC` + payload bytes. |
| 12 | `OpacityMicromaps` | *(v1.1+, optional)* Compacted OMM state array, `OmmEntryDesc[]`, per-triangle OMM/special indices (`-4..-1`), and submesh ranges. |

## Partial & Streaming Reads

`Reader.h` supports:
- **Header-only inspection** (`inspectCyprismeHeader`).
- **Root-page-only loading** (`ReadOptions::loadRootPageOnly = true`) + on-demand single-page disk/memory decoding (`readCyprismePageFromFile` / `readCyprismePageFromMemory`).
- **Position-only fast path** (`ReadOptions::skipShadingAttributes = true`) skipping attribute stream decompression.
- **Proxies-only dedicated-server mode** (`ReadOptions::loadProxiesOnly = true`) loading only `CollisionProxy` / `VisibilityProxy` / `UserChunks` without touching any render pages.
