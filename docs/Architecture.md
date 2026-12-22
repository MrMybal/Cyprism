# Cyprisme Architecture

## Positioning & Strict Separation

**Cyprisme** is a 100% pure-geometry C++20 library serving as the common geometric backbone of the **Cyngine** ecosystem. Its mathematics come from **CySkalyr** (vectors, matrices, bounds, frames, large-world coordinates, batch kernels), itself built on **CySokl**:

```text
        CySokl  ->  CySkalyr  ->  Cyprisme (C++20, MIT — Pure Geometry)
                                 /     |       \          \
                            Cyveyl   Cyphys   CyGameSDK   Cy3DView / CLI
                          (Rendering)(Physics) (Editor)     (Inspection)
```

Strict boundary rules:
- **Zero GPU API headers**: no Vulkan, DX12, Metal, OpenGL, Unreal, or ImGui headers anywhere in `Cyprisme`.
- **Zero physics simulation**: no collision solver, physics BVH, or convex-hull cooking inside `Cyprisme`. Those belong to `Cyphys` (or external engines such as Jolt/PhysX/Chaos).
- **No mathematics of its own**: the public API speaks CySkalyr's types (`cyskalyr::Vec2/3/4`, `Quat`, `Mat4`, `DMat4`, `DVec3`, `Aabb`, `Sphere`, `Frustum`, `NormalCone`), without aliases or conversions at the edge. CySkalyr is linked `PUBLIC`.
- **Minimal Runtime**: `Cyprisme::Runtime` depends only on CySkalyr and the lightweight `meshoptimizer` decompression codecs, and never links cooking code or `cgltf`.

## Module Breakdown

1. **`core/`** (`Cyprisme::Runtime`): version info, typed handles, `SurfaceFlags`, `MeshFlags`, `Status` / `Result<T>`, deterministic XXH64 `Hasher64`, aligned `LinearArena`, and runtime CPU feature detection / SIMD dispatch for Cyprisme's own culling kernels (`Cpu.h`).
2. **`quantize/`** (`Cyprisme::Runtime`): 16-bit & 21-bit position quantization, octahedral SNORM16 normals & tangents, FP16/UNORM16 UVs, sum-preserving skin weight quantization.
3. **`shared/` & `shaders/`**: 16-byte aligned POD GPU structures shared verbatim between C++20 and Slang (`GpuVertex.h`, `GpuMeshlet.h`, `GpuSkinning.h`, `CyprismeShared.slang`), plus reference Slang kernels: top-down DAG traversal (`CyprismeDagTraversal.slang`), culling, skinning and refit with normal cones.
4. **`runtime/`**: `CyprismeAsset`, `.cyprisme` selective `Reader`, zero-allocation `DagSelector` (coarser clusters stand for missing pages), LRU `PageStreamer` with pinned Root Page 0, `DynamicRefit` (refit on CySkalyr's `boundsOfPointRanges`, SIMD batch culling on Cyprisme's kernels), and `GeometryExtract` (`extractCollisionSource`, `extractVisibilityGeometry`, zero-copy `visitTriangles`).
5. **`rt/`**: API-agnostic ray tracing descriptors (`BlasBuildDesc`, `ClusterGroupBlasDesc`, `ClusterAccelerationDesc` for CLAS, `DynamicBlasRefitDesc`, opacity micromaps).
6. **`cook/`** (`Cyprisme::Cook`): `MeshCleaner`, `MeshletBuilder`, crack-free `DagBuilder`, `SkeletalCooker`, `RtPreparer`, `ProxyBuilder`, `OmmBuilder`, deterministic `Writer`, orchestrated by `Cooker` and `BatchCooker`.
7. **`io/`** (`Cyprisme::Gltf`): optional glTF 2.0 / GLB importer using vendored `cgltf`; converts glTF's frame to Cyngine's once, at import (`cyskalyr::kGltfFrame`), and back in the debug GLB exporter.
