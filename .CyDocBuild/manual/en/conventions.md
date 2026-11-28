---
id: conventions
title: Coordinates and surface flags
description: Preserve precision, shared layouts and extraction semantics.
section: Reference
parent: overview
order: 60
revision: 1
---

## Coordinate system {#coordinates}

Use meters, right-handed Y-up coordinates and counter-clockwise front faces,
matching glTF. Matrices are column-major: `m[col * 4 + row]`, with translation
at `m[12..14]`.

Keep mesh-local positions as `Vec3` floats. `WorldPos` uses three doubles;
`SectorCoord` combines three 64-bit sector indices and a local `Vec3d`, with
a default sector size of 1,000,000 meters. Use `toCameraRelative` to subtract
positions in double precision before converting the offset to floats.
Sector coordinates extend world range, but the float offset still has a
distance-dependent precision limit.

## Floating-point and SIMD {#simd}

Do not enable global `-march=native`, `-ffast-math` or `/fp:fast`. The build
uses `/fp:strict` on MSVC and `-ffp-contract=off` on GCC/Clang. Kernels are
compiled in separate translation units and selected after CPU/OS capability
checks. Scalar, SSE2, AVX2, AVX-512, NEON and optional SVE paths depend on the
target architecture. Disable SIMD through `CYPRISME_ENABLE_SIMD=OFF` when needed.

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
