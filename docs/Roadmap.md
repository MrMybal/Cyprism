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
