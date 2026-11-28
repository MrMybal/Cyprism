# Conventions & Large World Coordinates (LWC)

## Coordinate System & Units

- **Units**: meters (`1.0 == 1 m`).
- **Handedness / Winding**: right-handed Y-up (matching glTF 2.0), counter-clockwise front-facing triangles.
- **Matrix Storage**: column-major (`m[col * 4 + row]`), translation in column 3 (`m[12..14]`).

## Large World Coordinates (LWC)

- **`WorldPos`** (`double x, y, z`): sub-millimeter precision up to ~4.5 billion km.
- **`SectorCoord`** (`int64_t sx, sy, sz` + `Vec3d local`, default sector size `1,000 km`): galactic scale without precision degradation.
- **`Vec3`** (`float x, y, z`): mesh-local geometry, camera-relative positions, normals, tangents.
- Always compute camera-relative offsets in `double` before casting to `float` via `cyprisme::toCameraRelative(objectPos, cameraPos)`.

## Floating-Point & SIMD Rules

- No `-ffast-math` or `/fp:fast`. MSVC uses `/fp:strict`; GCC/Clang uses `-ffp-contract=off`.
- No global `-march=native`. Architecture-specific SIMD units (`Sse2.cpp`, `Avx2.cpp`, `Avx512.cpp`, `Neon.cpp`) are compiled with per-file flags and dispatched at runtime after verifying both CPUID and OS XSAVE register-state support.

## SurfaceFlags Contract

- `BlocksCollision`: included by `extractCollisionSource` and `buildCollisionProxy` (unless `RenderOnly` is also set).
- `BlocksVisibility`: included by `extractVisibilityGeometry` and `buildVisibilityProxy`.
- `AlphaTested` (`AlphaMasked`): causes visibility extraction to emit per-triangle `UV0` + `materialSlotId` exclusively for alpha-tested triangles, keeping zero UV overhead on opaque geometry.
- `RenderOnly`: decorative volumes/effects excluded from collision.
