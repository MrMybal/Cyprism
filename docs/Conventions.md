# Conventions & Large World Coordinates

## Coordinate System & Units

Cyprisme uses Cyngine's frame, the same in every Cyngine library:

- **Axes**: +X forward, +Y right, +Z up, **left-handed** (`cyskalyr::kCyngineFrame`, identical to Unreal Engine's).
- **Units**: centimetres (`1.0 == 1 cm`). Every length in the API is in cm: positions, bounds, geometric errors, weld epsilons, near distances, quantization extents. A triangle is degenerate by its shape (`degenerateRelativeEpsilon`, unit-less: squared ratio of its height to its longest edge), at any size; the optional absolute threshold `degenerateAreaEpsilon` (0 by default) is in cm⁴ (it bounds a squared cross product).
- **Front faces**: `cross(b - a, c - a)` points out of the surface (clockwise seen from the front, as in Direct3D).
- **Matrices**: `cyskalyr::Mat4` / `cyskalyr::DMat4`, stored by columns (`c0..c3`, translation in `c3`); `m.at(row, column)` reads one element.
- **Unit-less tolerances** (proxy target errors, normal deltas, ratios) keep their values.

glTF data are converted once, at import, with `cyskalyr::kGltfFrame` (glTF: right-handed, +Y up, metres): positions are scaled by 100 and remapped, normals go through the inverse transpose, tangent `w` is flipped, triangles are re-wound, morph deltas follow the linear part, bone and node matrices go through `cyskalyr::matrixFromFrame`. The debug GLB exporter converts back to glTF's frame. Anything else that feeds a `RawMesh` must already be in Cyngine's frame (`cyskalyr::pointFromFrame` / `matrixFromFrame` convert from the frames CySkalyr knows).

## Large World Coordinates

Cyprisme does not define its own large-world types: it uses CySkalyr's (`<cyskalyr/lwc/WorldCoords.h>`, `<cyskalyr/lwc/Sectors.h>`).

- **`cyskalyr::Vec3`** (f32): mesh-local geometry, camera-relative positions, normals, tangents. Every `.cyprisme` position is mesh-local.
- **`cyskalyr::DVec3`** / **`cyskalyr::DMat4`** (f64): world positions and transforms (`CollisionExtractOptions::worldTransform`, `ExtractedGeometry::worldPositions`).
- **`cyskalyr::SectorCoord`** (three `i64`): sectors of **65,536 cm** (655.36 m, `cyskalyr::kDefaultSectorSize`), for streaming, replication zones and spatial maps; `sectorOf` and `sectorOrigin` are exact, `localInSector` rounds once to f32 and `worldFromSector` converts back.
- Compute camera-relative offsets in f64 and round once to f32 with `cyskalyr::toCameraRelative(world, origin)`; `DagViewParams::cameraLocalPos` is such an offset, in the mesh's local space.

## Floating-Point & SIMD Rules

- No `-ffast-math` or `/fp:fast`. MSVC uses `/fp:strict`; GCC/Clang use `-ffp-contract=off`. Computations use CySkalyr's exact functions by default; results are the same bits on every supported machine and instruction set.
- No global `-march=native`. The batch kernels Cyprisme still owns (meshlet culling, `Sse2.cpp`, `Avx2.cpp`, `Avx512.cpp`, `Neon.cpp`, optional `Sve.cpp`) are compiled with per-file flags and dispatched at runtime after checking CPUID and the OS register-state support (XSAVE).
- The dynamic refit runs on CySkalyr's `boundsOfPointRanges`; CySkalyr chooses its instruction set, and `cysokl::setMaxCpuBackend` caps it.

## SurfaceFlags Contract

- `BlocksCollision`: included by `extractCollisionSource` and `buildCollisionProxy` (unless `RenderOnly` is also set).
- `BlocksVisibility`: included by `extractVisibilityGeometry` and `buildVisibilityProxy`.
- `AlphaTested` (`AlphaMasked`): causes visibility extraction to emit per-triangle `UV0` + `materialSlotId` exclusively for alpha-tested triangles, keeping zero UV overhead on opaque geometry.
- `RenderOnly`: decorative volumes/effects excluded from collision.
