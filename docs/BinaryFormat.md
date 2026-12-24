# `.cyprisme` Binary Format Specification (v2.0)

## General Rules

- **Frame and unit**: every position, bound, error and delta is in Cyngine's frame (+X forward, +Y right, +Z up, left-handed) and in centimetres. Matrices are stored by columns, boxes by their lower then upper corner.
- **Versioning**: a reader reads one major version. Format 2.0 readers refuse files of format 1.x (metres, +Y up, right-handed) with `StatusCode::UnsupportedVersion` and a message asking to re-cook them from their source; there is no compatibility reader.
- **Endianness**: strictly little-endian for all multi-byte integers and IEEE-754 floats.
- **Determinism**: all padding bytes are zero-initialized; sections and pages are emitted in canonical sorted order. Re-cooking identical input produces bit-for-bit identical output.
- **Alignment**: the file header is 64 bytes; all sections and streaming page blobs are 16-byte aligned.

## 64-Byte File Header

| Offset | Size | Type | Field |
| --- | --- | --- | --- |
| 0 | 8 | `char[8]` | Magic: `"CYPRISME"` |
| 8 | 2 | `u16` | `formatVersionMajor` (`2`; any other value is refused) |
| 10 | 2 | `u16` | `formatVersionMinor` (`0`) |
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
| 1 | `MeshHeader` | Local AABB, bounding sphere, quantization config (extents in cm), meshlet limits, max LOD, submesh ranges. |
| 2 | `MaterialsAndSurfaceFlags` | Material slot names, `SurfaceFlags`, `alphaCutoff`, user tags. |
| 3 | `DagHierarchy` | `GpuClusterGroup[]` and `GpuDagNode[]` for crack-free cut evaluation. |
| 4 | `StreamingPageTable` | Per-page offsets, compressed/uncompressed sizes, LOD bounds, XXH64 page hashes. |
| 5 | `StreamingPagesBlob` | Independently compressed SoA streaming pages (`meshopt_encodeVertexBufferLevel` v1 + `meshopt_encodeIndexSequence`). |
| 6 | `SkeletalData` | Skeleton bones, inverse bind matrices, per-meshlet bone lists & conservative envelopes. |
| 7 | `MorphTargets` | Sparse morph target position/normal deltas. With section 14 present, deltas are grouped by page and `vertexIndex` is page-local; otherwise it is a source-mesh index. |
| 8 | `RtMetadata` | Fallback LOD, dynamic update flag, spatially coherent `RtClusterGroupRange[]`. |
| 9 | `CollisionProxy` | Optional simplified seam-welded proxy filtered on `SurfaceFlags::BlocksCollision`. |
| 10 | `VisibilityProxy` | Optional simplified proxy filtered on `SurfaceFlags::BlocksVisibility` (with selective `UV0` on `AlphaTested`). |
| 11 | `UserChunks` | Opaque extension chunks identified by `u32 fourCC` + payload bytes. |
| 12 | `OpacityMicromaps` | *(optional)* Compacted OMM state array, `OmmEntryDesc[]`, per-triangle OMM/special indices (`-4..-1`), and submesh ranges. |
| 13 | `DagTraversal` | *(optional, written with a cluster DAG)* Top-down DAG traversal data, see below. |
| 14 | `MorphTargetPageRanges` | *(optional, written with page-local morph targets)* Per-page delta ranges of page-local morph targets, see below. |

Readers ignore section types they do not know, so a later 2.x minor version can add sections that
2.0 readers skip. Without section 13 the runtime falls back to the flat DAG evaluation.

### `DagTraversal` (13)

`u32 nodeCount, u32 groupCount, u32 rootNodeStart`, then `u32 nodeCreatedByGroup[nodeCount]`
(`0xFFFFFFFF` for LOD 0 clusters), then `float4 groupCullSpheres[groupCount]` (xyz center, w radius).

Layout contract, validated by the reader:
- the children of group `g` (nodes whose `groupIndex == g`) are the contiguous node range
  `[dagGroups[g].clusterStart, + clusterCount)`; a group that could not be simplified has no
  children (its clusters stay roots);
- root nodes (`groupIndex == 0xFFFFFFFF`) are `[rootNodeStart, nodeCount)`;
- `groupCullSpheres[g]` encloses every meshlet bounding sphere reachable by opening `g`.

`GpuClusterGroup.parentError` is the largest creation error among the group's children;
`parentGroupIndex` stays `0xFFFFFFFF` (a group feeds several parent groups).

Traversal: evaluate the root nodes; a node whose own projected error is too high opens the group
that created it (`nodeCreatedByGroup`), whose children are evaluated in turn. Each group is opened at
most once per view. The selected set equals the flat evaluation of every node.

### `MorphTargetPageRanges` (14)

`u32 targetCount` (equal to the `MorphTargets` count), then per target `u32 n` and `u32 offsets[n]`,
with `n == pageCount + 1` (or 0 for a target without page ranges). The deltas of page `p` are
`deltas[offsets[p], offsets[p + 1])`, sorted by page-local vertex index; a source vertex present in
several pages has one delta per page. Apply them with `applyPageMorphTargets`.

### Bones of a page

A page says which optional streams it has in a mask. Value 4: four bones a vertex (`GpuSkinWeights`).
Value 8, only with 4: the fifth to eighth bones, one more `GpuSkinWeights` a vertex, as the last stream
of the page (`u32` encoded size, then the bytes). It is written only when a vertex of the page follows
more than 4 bones. The 8 weights of a vertex sum to 65535.

## Partial & Streaming Reads

`Reader.h` supports:
- **Header-only inspection** (`inspectCyprismeHeader`).
- **Partial file reads**: without every page, `readCyprismeFromFile` reads the header, the directory, the sections and the pages asked for, and nothing else. `contentHash64`, which covers the whole file, is not verified then; each page read is, with its own `pageHash64`.
- **Root-page-only loading** (`ReadOptions::loadRootPageOnly = true`) + on-demand single-page disk/memory decoding (`readCyprismePageFromFile` / `readCyprismePageFromMemory`).
- **Position-only fast path** (`ReadOptions::skipShadingAttributes = true`) skipping attribute stream decompression.
- **Proxies-only dedicated-server mode** (`ReadOptions::loadProxiesOnly = true`) loading only `CollisionProxy` / `VisibilityProxy` / `UserChunks` without touching any render pages.
