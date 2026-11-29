# Cyprisme Architecture

## Positioning & Strict Separation

**Cyprisme** is a 100% pure-geometry C++20 standalone library serving as the common geometric backbone of the **Cyngine** ecosystem:

```text
          Cyprisme (C++20 standalone, MIT — Pure Geometry)
         /     |       \          \
    Cyveyl   Cyphys   CyGameSDK   Cy3DView / CLI
  (Rendering)(Physics) (Editor)     (Inspection)
```

Strict boundary rules:
- **Zero GPU API headers**: no Vulkan, DX12, Metal, OpenGL, Unreal, or ImGui headers anywhere in `Cyprisme`.
- **Zero physics simulation**: no collision solver, physics BVH, or convex-hull cooking inside `Cyprisme`. Those belong to `Cyphys` (or external engines such as Jolt/PhysX/Chaos).
- **Minimal Runtime**: `Cyprisme::Runtime` depends only on the lightweight `meshoptimizer` decompression codecs and never links cooking code or `cgltf`.

## Module Breakdown

1. **`core/`** (`Cyprisme::Runtime`): version info, typed handles, `SurfaceFlags`, `MeshFlags`, `Status` / `Result<T>`, deterministic XXH64 `Hasher64`, aligned `LinearArena`, and runtime CPU feature detection / SIMD dispatch (`Cpu.h`).
2. **`math/` & `quantize/`** (`Cyprisme::Runtime`): `Vec2/3/4`, `Vec3d`, `Quat`, `Mat4`/`Mat4d`, LWC `WorldPos`/`SectorCoord`, `Aabb3f`/`Aabb3d`/`BoundingSphere`/`NormalCone`/`FrustumPlanes`, 16-bit & 21-bit position quantization, octahedral SNORM16 normals & tangents, FP16/UNORM16 UVs, sum-preserving skin weight quantization.
3. **`shared/` & `shaders/`**: 16-byte aligned POD GPU structures shared verbatim between C++20 and Slang (`GpuVertex.h`, `GpuMeshlet.h`, `GpuSkinning.h`, `CyprismeShared.slang`), plus reference Slang kernels: top-down DAG traversal (`CyprismeDagTraversal.slang`), culling, skinning and refit with normal cones.
4. **`runtime/`**: `CyprismeAsset`, `.cyprisme` selective `Reader`, zero-allocation `DagSelector`, LRU `PageStreamer` with pinned Root Page 0, SIMD `DynamicRefit` & batch culling, and `GeometryExtract` (`extractCollisionSource`, `extractVisibilityGeometry`, zero-copy `visitTriangles`).
5. **`rt/`**: API-agnostic ray tracing descriptors (`BlasBuildDesc`, `ClusterGroupBlasDesc`, `ClusterAccelerationDesc` for CLAS, `DynamicBlasRefitDesc`).
6. **`cook/`** (`Cyprisme::Cook`): `MeshCleaner`, `MeshletBuilder`, crack-free `DagBuilder`, `SkeletalCooker`, `RtPreparer`, `ProxyBuilder`, deterministic `Writer`, orchestrated by `Cooker`.
7. **`io/`** (`Cyprisme::Gltf`): optional glTF 2.0 / GLB importer using vendored `cgltf`.
