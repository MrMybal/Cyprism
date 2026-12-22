# Cyprisme Roadmap

## Completed Milestones (v0.1.0)

- [x] **Milestone 0 — Project Foundation, CMake & Dependencies**: standalone C++20 static targets, vendored `meshoptimizer` v1.3 and `cgltf` v1.15, SHA-256 manifest, `core/` types/status/hash/arena/CPU dispatch.
- [x] **Milestone 1 — LWC Math, Quantization & C++ ↔ Slang Shared Structs**: `WorldPos`, `SectorCoord`, bounds, 16/21-bit positions, octahedral normals/tangents, FP16/UNORM16 UVs, sum-preserving skin weights, 16-byte aligned GPU structs + `CyprismeShared.slang`.
- [x] **Milestone 2 — Meshlets, `.cyprisme` v1 Format, glTF Importer & CLI**: `MeshCleaner`, `MeshletBuilder`, deterministic binary Reader/Writer with `UserChunks`, `Cyprisme::Gltf`, `cyprisme_cli`.
- [x] **Milestone 3 — Virtualized Cluster DAG & Streaming**: boundary-locked crack-free `DagBuilder`, zero-allocation `DagSelector`, LRU `PageStreamer` with pinned Root Page 0.
- [x] **Milestone 4 — Skeletal, Dynamic Refit & SIMD Kernels**: `SkeletalCooker`, morph targets, SIMD `refitMeshletBounds` and `cullMeshletsBatch` (`Scalar`, `SSE2`, `AVX2`, `AVX-512`, `NEON`) with strict parity.
- [x] **Milestone 5 — RT Preparation (`Cyveyl`) & Collision/Visibility Extraction (`Cyphys`)**: BLAS/Cluster-BLAS/CLAS/Refit descriptors, `ProxyBuilder`, `extractCollisionSource`, `extractVisibilityGeometry`, zero-copy `visitTriangles`.
- [x] **Milestone 6 — Benchmarks, Cross-Platform Scripts, Examples & Documentation**: `Measurements.cpp`, 4 runnable examples, Python build/validate/SIMD/Android scripts, full documentation.

## Completed Milestones (v0.2.0)

- [x] **ARM64 Linux/Android SVE scalable SIMD kernels** (`src/simd/Sve.cpp`, `CYPRISME_ENABLE_SVE`).
- [x] **Async I/O Page Loader** (`AsyncPageLoader.h`, pluggable `IPageIoBackend`, `MemoryPageIoBackend`, `FilePageIoBackend`).
- [x] **Opacity Micromap (OMM) Cooking & Runtime Descriptors** (`OmmBuilder.h`, `OpacityMicromap.h`, `.cyprisme` v1.1 `SectionType::OpacityMicromaps`).
- [x] **CLI `dump-debug` GLB Export** (`GltfDebugExporter.h` via `cgltf_write.h`, `POSITION` + `COLOR_0`).

## Completed Milestones (v0.3.0)

- [x] **Memory-Mapped Streaming I/O** (`MappedFilePageIoBackend`: `MapViewOfFile` Win32 / `mmap` POSIX).
- [x] **Reference Slang Compute Shaders** (`CyprismeCulling.slang`, `CyprismeSkinning.slang`, `CyprismeRefit.slang`).
- [x] **Multi-Threaded Deterministic Batch Cooking** (`BatchCooker.h`, `cookMeshBatch`).
- [x] **Multi-OS GitHub Actions CI** (`.github/workflows/ci.yml`: Windows MSVC, Linux GCC + ASan/UBSan, macOS ARM64).

## Completed Milestones (v0.4.0) — move to CySkalyr

- [x] **CySkalyr 0.12.1 / CySokl 0.4.0**: linked through `find_package`, static or shared (`CYPRISME_CYSKALYR_SHARED`); every internal computation goes through CySkalyr's exact functions.
- [x] **Cyngine's frame and unit**: +X forward, +Y right, +Z up, left-handed, centimetres; glTF converted once at import (`cyskalyr::kGltfFrame`).
- [x] **`.cyprisme` format 2.0**: files of format 1.x are refused with `UnsupportedVersion` (re-cook them from their source).
- [x] **CySkalyr types in the public API**: `cyskalyr::Vec3`, `Mat4`, `DMat4`, `DVec3`, `Aabb`, `Sphere`, `Frustum`, `NormalCone`; Cyprisme's own `cyprisme/math/` headers are removed.
- [x] **Refit on CySkalyr's batch kernel** (`boundsOfPointRanges`), with an overload of `refitMeshletBounds` without `CpuBackend`; the former one is deprecated.
- [x] **Same results everywhere**: the result fingerprints are identical on Windows, Linux (GCC, Clang, ASan) and Android ARM64 (Quest 3).
- [x] **Seam-welding keys on CySkalyr 0.7's `roundToI64`**: `extractCollisionSource` faster than before the move (x86-64 and ARM64).

## Completed Milestones (v0.9.0) — corrections of the audit of 2026-12-22

- [x] **Always something on screen**: coarser clusters in place of the missing pages, pages in use kept, requests by visible error, pages being read counted in the budget, unreadable pages reported and retried later.
- [x] **Cooker**: triangles kept whatever the size of the object, tangents of mirrored UV seams, opacity micromaps with any cutoff, crease angle of the generated normals.
- [x] **glTF**: parts without normals, tangents or skin next to parts that have some, several skins in one file, file names with accents.
- [x] **Files**: one checked header for every reader, partial reads that read a part, files replaced whole, no writing of an asset read in part.
- [x] **Tests on the visible result** at every level of detail, with few pages in memory.

## Completed Milestones (v0.8.1)

- [x] **Bounded reading**: counts checked against their section before any sizing, page counts bounded, meshlet indices checked (`CorruptData`).
- [x] **UTF-8 file names** on Windows (streams through `std::filesystem::path`, `CreateFileW`).
- [x] **Android below API 28**: `alignedAlloc` through `posix_memalign`.
- [x] **CySkalyr 0.12.1 / CySokl 0.4.0**: same results.

## Completed Milestones (v0.8.0)

- [x] **CySkalyr 0.12.0**: same results, CySokl 0.3.1 unchanged.

## Completed Milestones (v0.7.0) — Cyngine integration

- [x] **Cooking on the host's task system**: `ICookJobs` in the cook settings, `CookThreadPool` when there is none; proxies built next to the meshlets; same bytes for any thread count.
- [x] **Page loader on the host's executor**: `IPageExecutor`, `startWorker(executor)` / `startWorkers(executor, n)`, no `thread_local` buffer.
- [x] **Cyngine build conditions**: `CYPRISME_CYNGINE_STRICT` / `CYPRISME_CYNGINE_TIER`, `scripts/validate_cyngine.py` (Clang 23.1.7, four tiers, Windows and Linux), `docs/BuildManifest.md`, unity build.

## Completed Milestones (v0.6.1)

- [x] **Dependency patch releases**: CySkalyr 0.11.1, CySokl 0.3.1 and CyInsightLib 0.1.1, same results.

## Completed Milestones (v0.6.0)

- [x] **Latest Cyngine dependencies**: CySkalyr 0.11 and CySokl 0.3, same results.
- [x] **Optional tracing**: CyInsightLib instrumentation (`CYPRISME_TRACE`).

## Completed Milestones (v0.5.0)

- [x] **Deprecated API removed**: the `refitMeshletBounds` overload that took a `CpuBackend` (ignored since 0.4.0).

## Planned

Nothing scheduled.
