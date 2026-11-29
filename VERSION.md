# Cyprisme Version History

## Unreleased

Performance and correctness release (`.cyprisme` v1.2, v1.1/v1.0 files stay readable):

- **Runtime speed**: SIMD culling rewritten (AVX2/AVX-512 ~0.55 ns/meshlet), cached CPU dispatch,
  O(1) page lookups, linear streaming planner, zero-copy page decode, multi-worker async loader.
- **Hierarchical DAG traversal**: optional `DagTraversal` section (ID 13); `selectDagCut` walks the
  DAG top-down with subtree frustum culling, same selection as the flat pass (4M triangles: x3.7
  near, x81 far). `GpuClusterGroup` ranges and `parentError` are now meaningful.
- **Cook speed**: linear passes everywhere, deterministic multi-threading (bit-identical for any
  thread count), parallel LOD 0 clusterization of large submeshes, single-pass vertex remap.
- **Morph targets**: deltas are page-local (`MorphTargetPageRanges`, ID 14) and applied with
  `applyPageMorphTargets`; previously they targeted the wrong vertices.
- **Opacity micromaps**: `buildOpacityMicromapsForBlas` cooks OMMs in the exact BLAS triangle and
  corner order.
- **glTF import**: `cgltf_validate`, index bounds, sparse accessors, inverse-transpose normals,
  mirrored winding and tangent sign, transformed morph deltas, skinned nodes left untransformed.
- **Culling**: double-sided materials are never cone culled; refit can rebuild exact normal cones.
- **Validation**: NEON tests run on ARM64 and ARMv7 hardware; `cyprisme_perf_guard` fails CI on
  algorithmic performance regressions.
- **GPU DAG traversal**: `CyprismeDagTraversal.slang`, wavefront top-down traversal (one indirect
  dispatch per LOD level, ping-pong group queues, subtree frustum culling, page requests).
- **GPU refit cones**: `computeMeshletBoundsAndConeFromPositions` in `CyprismeRefit.slang`.
- **Shader validation**: with slangc available, `cyprisme_gpu_shader_sim` compiles the shaders to
  C++ and checks them against the CPU runtime; `validate.py` compiles them to SPIR-V.
- **Parallel tangents**: tangent generation runs per independent component (UV islands) in
  parallel, bit-identical to a single meshoptimizer call (2M triangles / 2048 islands: x2).
- **Faster refit cones**: no square root or division per triangle (-48 % cost).

## 0.3.0 (2026-11-28)

Backward-compatible streaming, GPU shader & batch cooking release (`.cyprisme` v1.1):

- **Memory-Mapped Streaming I/O**: `MappedFilePageIoBackend` (`MapViewOfFile` Win32 / `mmap` POSIX) for zero-syscall OS page-cached streaming in `AsyncPageLoader`.
- **Reference Slang Compute Shaders**: `shaders/cyprisme/CyprismeCulling.slang`, `CyprismeSkinning.slang`, `CyprismeRefit.slang` installed directly into `${Cyprisme_SHADERS_DIR}/cyprisme/` for `Cyveyl`.
- **Multi-Threaded Batch Cooking**: `BatchCooker.h` (`cookMeshBatch`) with guaranteed bit-for-bit determinism across thread counts.
- **CI Workflow**: `.github/workflows/ci.yml` covering Windows MSVC, Linux GCC + ASan/UBSan, and macOS ARM64.
- **Bilingual manual**: offline HTML documentation generated with CyDoc 0.2.0, English/French guides, public API entry points and installation with the CMake package.

### Distribution and limitations

This repository distributes the sources and generated manual. Build the C++ library and CLI with CMake; see [README.md](README.md). The CI definitions cover Windows, Linux and macOS; Android ARM64 has a build helper. These configurations do not establish compatibility with every compiler or device. ARM64EC is explicitly unsupported.

GPU resource creation, graphics API submission and physics simulation remain the host application's responsibility. Slang reference shaders require a compatible shader compiler and renderer integration. Quantization and camera-relative float coordinates have finite precision.

See the [issue tracker](https://github.com/MrMybal/Cyprism/issues) for reported problems and the [manual troubleshooting guide](Documentation/Documentation.html#/en/troubleshooting). This history does not maintain a bug-by-bug issue list.

## 0.2.0 (2026-11-27)

Backward-compatible feature release (`.cyprisme` v1.1):

- **Opacity Micromaps (OMM)**: `OmmBuilder.h` (`Cyprisme::Cook` via `meshoptimizer` OMM measure/rasterize/compact) + API-agnostic `OpacityMicromap.h` (`buildOmmBuildDesc` in `Cyprisme::Runtime`) + optional `.cyprisme` section `SectionType::OpacityMicromaps` (ID 12).
- **Async Page Streaming**: `AsyncPageLoader.h` with pluggable `IPageIoBackend`, built-in `MemoryPageIoBackend` & `FilePageIoBackend`, background worker + deterministic `pumpOne()`, request deduplication/cancellation, and `PageStreamer` integration.
- **GLB Debug Export**: `GltfDebugExporter.h` (`Cyprisme::Gltf` via `cgltf_write.h`) exporting colorized `.glb` files with `POSITION` + `COLOR_0`; integrated into `cyprisme_cli dump-debug <in.cyprisme> <out.glb>`.
- **ARM64 SVE Kernels**: `src/simd/Sve.cpp` scalable vector kernels (`pointBoundsSoaSve`, `maxDistSqSoaSve`, `cullMeshletsBatchSve`) wired under `CYPRISME_ENABLE_SVE`.

## 0.1.0 (2026-11-27)

Initial complete implementation of the Cyprisme v1 architecture:

- **Core & SIMD**: C++20 standalone static targets (`Cyprisme::Runtime`, `Cyprisme::Cook`, `Cyprisme::Gltf`, `Cyprisme::Cyprisme`), deterministic XXH64 hashing, `Status`/`Result<T>`, `LinearArena`, runtime SIMD dispatch (`scalar`, `sse2`, `avx2`, `avx512`, `neon`), vendored `meshoptimizer` v1.3 & `cgltf` v1.15.
- **Math & Quantization**: LWC `WorldPos` & `SectorCoord`, `Aabb3f`/`Aabb3d`/`BoundingSphere`/`NormalCone`/`FrustumPlanes`, 16-bit & 21-bit position quantization, SNORM16 octahedral normals/tangents, FP16/UNORM16 UVs, sum-preserving skin weights, 16-byte aligned C++20 ↔ Slang shared structs.
- **Meshlets, `.cyprisme` v1 & glTF**: `MeshCleaner`, `MeshletBuilder`, deterministic little-endian `.cyprisme` v1 format with `UserChunks` and partial section/page loading, `Cyprisme::Gltf`, `cyprisme_cli`.
- **Cluster DAG & Streaming**: Crack-free `DagBuilder` with boundary locking and monotonic errors, zero-allocation `DagSelector`, LRU `PageStreamer` with pinned Root Page 0.
- **Skeletal & Dynamic SIMD Refit**: `SkeletalCooker`, `MorphTargetData`, SIMD-accelerated `refitMeshletBounds` and `cullMeshletsBatch` with strict scalar parity.
- **Ray Tracing & Geometry Extraction**: API-agnostic BLAS, Cluster-Group BLAS, CLAS, and dynamic refit descriptors (`AccelerationDesc.h`), `ProxyBuilder`, `extractCollisionSource`, `extractVisibilityGeometry`, and zero-copy `visitTriangles`.
