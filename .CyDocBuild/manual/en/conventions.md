---
id: conventions
title: Coordinates and surface flags
description: Preserve precision, shared layouts and extraction semantics.
section: Reference
parent: overview
order: 60
revision: 2
---

## Coordinate system {#coordinates}

Use Cyngine's frame, shared by every Cyngine library: +X forward, +Y right,
+Z up, left-handed, and **centimetres**. Front faces satisfy
`cross(b - a, c - a)` pointing out of the surface (clockwise seen from the
front, as in Direct3D). Matrices are `cyskalyr::Mat4` and `cyskalyr::DMat4`,
stored by columns with the translation in the last column.

Every length in the API is in centimetres: positions, bounds, geometric errors,
weld epsilons and quantization extents. Relative tolerances, such as proxy
target errors, have no unit. glTF data are converted once, at import, with
`cyskalyr::kGltfFrame`; a `RawMesh` built by hand must already be in Cyngine's
frame.

## Large worlds {#large-worlds}

Keep mesh-local positions as `cyskalyr::Vec3` floats. World positions and
transforms are f64 (`cyskalyr::DVec3`, `cyskalyr::DMat4`). Use
`cyskalyr::toCameraRelative` to subtract positions in f64 before rounding the
offset once to f32. `cyskalyr::SectorCoord` names sectors of 65,536 cm with
three 64-bit integers, for streaming and spatial maps. The f32 offset still has
a distance-dependent precision: keep the origin near the camera.

## Floating-point and SIMD {#simd}

Do not enable global `-march=native`, `-ffast-math` or `/fp:fast`. The build
uses `/fp:strict` on MSVC and `-ffp-contract=off` on GCC/Clang. Computations
use CySkalyr's exact functions, so results are the same bits on every
supported machine. The dynamic refit runs on CySkalyr's batch kernels, whose
instruction set CySkalyr chooses (`cysokl::setMaxCpuBackend` caps it). Meshlet
culling keeps Cyprisme's kernels, compiled in separate translation units and
selected after CPU/OS capability checks: scalar, SSE2, AVX2, AVX-512, NEON and
optional SVE, depending on the target. Disable them with
`CYPRISME_ENABLE_SIMD=OFF` when needed.

## Shared GPU structures {#layouts}

Headers under `cyprisme/shared/` define the shared C++/Slang layouts. Preserve
their declared alignment, size and offsets; several structures require 16-byte
alignment. Include `cyprisme/CyprismeShared.slang` from the installed shader
directory when integrating Slang. Use the supplied declarations rather than
reconstructing equivalent-looking layouts in host code.

## Surface flags {#flags}

| Flag | Consumer meaning |
| --- | --- |
| `BlocksCollision` | Include in collision extraction unless `RenderOnly` is also set. |
| `BlocksVisibility` | Include in visibility extraction and proxies. |
| `AlphaTested` / `AlphaMasked` | Aliases for alpha-masked geometry; request selective UV0 for visibility opacity evaluation. |
| `RenderOnly` | Exclude decorative geometry from collision. |

Preserve these flags and material IDs when merging or simplifying meshes.
Opaque geometry does not need alpha-test UV output.
