---
id: binary-format
title: Binary format 2.0
description: Understand the file header, section directory and partial reads.
section: Reference
parent: overview
order: 70
revision: 2
---

## Header and directory {#header}

`.cyprisme` stores multi-byte integers and IEEE-754 floats in little-endian
order. The header is 64 bytes; sections and streaming page blobs are aligned
to 16 bytes. Padding is zeroed and output order is canonical. Positions,
bounds, errors and deltas are in Cyngine's frame (+Z up, left-handed) and in
centimetres.

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 8 | Magic `CYPRISME`. |
| 8 | 2 | Format major, 2. |
| 10 | 2 | Format minor, 0. |
| 12 | 4 | Mesh flags. |
| 16 | 8 | XXH64 of bytes from offset 64 to the file end. |
| 24 | 4 | Section count. |
| 28 | 4 | Section directory offset, 64. |
| 32 | 8 | Total file size. |
| 40 | 24 | Reserved zero bytes. |

Directory entries are 24 bytes: `u32 sectionType`, `u32 flags`, `u64 offset`,
`u64 size`. Prefer the public reader instead of casting file memory to native structs.

## Sections {#sections}

| ID | Section | Purpose |
| --- | --- | --- |
| 1 | `MeshHeader` | Bounds, quantization, meshlet limits and submeshes. |
| 2 | `MaterialsAndSurfaceFlags` | Material names, flags, alpha cutoff and tags. |
| 3 | `DagHierarchy` | Cluster groups and DAG nodes. |
| 4 | `StreamingPageTable` | Page offsets, sizes, LOD bounds and hashes. |
| 5 | `StreamingPagesBlob` | Independently compressed pages. |
| 6 | `SkeletalData` | Bones, inverse bind matrices and envelopes. |
| 7 | `MorphTargets` | Sparse position and normal deltas. |
| 8 | `RtMetadata` | Ray tracing fallback and cluster ranges. |
| 9 | `CollisionProxy` | Optional filtered collision proxy. |
| 10 | `VisibilityProxy` | Optional visibility proxy and selective UV0. |
| 11 | `UserChunks` | Opaque extensions identified by FourCC. |
| 12 | `OpacityMicromaps` | Optional OMM states and triangle indices. |
| 13 | `DagTraversal` | Optional top-down DAG traversal data. |
| 14 | `MorphTargetPageRanges` | Optional per-page ranges of page-local morph deltas. |

Readers skip section types they do not know. Without section 13, DAG selection
falls back to a flat evaluation of every node.

## Versions and partial reads {#partial}

`ReadOptions` supports root-page, position-only and proxies-only paths.
`readCyprismePageFromMemory` and `readCyprismePageFromFile` decode individual
pages. A reader reads one major version: files of format 1.x (metres, +Y up)
are refused with `UnsupportedVersion` and a message asking to cook them again;
there is no compatibility reader. Corruption and checksum errors are also
reported through `Result<T>`; handle them before accessing an asset.
