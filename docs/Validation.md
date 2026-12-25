# Cyprisme Validation & Testing

All validation targets are opt-in (`CYPRISME_BUILD_TESTS=ON`, `CYPRISME_BUILD_MEASUREMENTS=ON`, `CYPRISME_BUILD_EXAMPLES=ON`, `CYPRISME_SANITIZE_ADDRESS=ON`) and fully self-contained offline using procedural geometry. Test meshes are built in Cyngine's frame (centimetres, +Z up) with CySkalyr's exact `sin` / `cos`, so their results are the same bits on every platform.

## Test Suites

| Test Executable | Category | Coverage |
| --- | --- | --- |
| `cyprisme_contracts` | Contracts | `sizeof`/`alignof`/`offsetof` 16B C++↔Slang ABI checks, XXH64 test vectors, `Status`/`Result<T>`, `LinearArena`, XSAVE CPU policy, culling kernel parity across the compiled instruction sets. |
| `cyprisme_foundation_regression` | Regression | 16/21-bit position quantization bounds, octahedral normal/tangent error, UV/color packing, exact sum-preserving skin weights. |
| `cyprisme_meshlet_regression` | Regression | NaN/degenerate cleanup, small triangles kept, normal/tangent generation (crease angle, mirrored UV seams), meshlet bounds, all 3 quantization modes, position-only fast read, `UserChunks`, corruption checksum detection, refusal of format 1.x files, bit-for-bit determinism, outward-facing test meshes. |
| `cyprisme_dag_regression` | Regression | Multi-level Cluster DAG, error monotonicity, parent sphere enclosure, **topological zero-crack / zero-hole verification** across mixed-LOD camera cuts, zero-allocation `DagSelector`, top-down vs flat traversal, **whole surface drawn without a crack whatever pages are in memory**, `PageStreamer` LRU + Page 0 pinning, visible pages kept, loads by visible error, budget shorter than the view, unreadable pages, slow disk within the budget, determinism. |
| `cyprisme_skeletal_dynamic_regression` | Regression | Skinned cylinder + morph target cooking/round-trip, page-local morph deltas, CPU skinning/morph evaluation, `refitMeshletBounds` giving the same bits with CySkalyr capped to each instruction set, conservative refit normal cones, `cullMeshletsBatch` parity. |
| `cyprisme_rt_and_extract_regression` | Regression | BLAS/Cluster-BLAS/CLAS/DynamicRefit descriptors, seam-welded watertight collision extraction (LOD0, DAG budget, Proxy), f64 `worldPositions` far from the origin, selective `AlphaTested` UV visibility extraction, zero-copy `visitTriangles`, proxies-only partial `.cyprisme` read, a proxy of one triangle in a thousand. |
| `cyprisme_gltf_regression` | Regression | Procedural GLB 2.0 import into Cyngine's frame, nested / scaled / mirrored node transforms (winding flip), skinned nodes, sparse morph targets, malformed files, parts without normals / tangents / skin, several skins, vertices of 6 and 10 bones, UTF-8 file names, `alphaMode`/`doubleSided` → `SurfaceFlags`, debug GLB round trip, each mesh once. |
| `cyprisme_v02_features_regression` | Regression | Opacity micromaps (material cutoff, triangles without a measure), async page loading and GLB debug export. |
| `cyprisme_v03_features_regression` | Regression | Memory-mapped page I/O, deterministic batch cooking, damaged files refused by every reader without a large allocation, partial reads and writes, files replaced whole. |
| `cyprisme_visible_result_regression` | Regression | What is drawn, at every level of detail, with every page, some or the root page alone: surface, cracks, distance to the original shape, texture coordinates, tangent frames, materials (spheres of 0.2 mm to 500 m, mirrored texture, five materials, small budgets). |
| `cyprisme_cli_file_names` | Regression | `cyprisme_cli` cooks and inspects files with accents and non-Latin names. |
| `cyprisme_cyskalyr_link` | Contracts | The linked CySkalyr matches its headers, CySokl is the one CySkalyr was built against, and the floating-point environment is strict. |
| `cyprisme_cook_jobs_regression` | Regression | The same cooked bytes with no jobs, `CookThreadPool` of 1, 2 and 7 lanes and a host's jobs (meshes, DAG, proxies, batches); `AsyncPageLoader` on a host `IPageExecutor` (at most `n` runners, no thread), `stopWorker` with a runner handed over and not run yet, the loader's own threads. |
| `cyprisme_trace_regression` | Regression | Trace on only: Runtime, Cook, Gltf and the page workers in one CyInsightLib session, nothing dropped. |
| `cyprisme_gpu_shader_sim` | Regression | The reference Slang shaders (DAG traversal, refit with normal cones) compiled to C++ by `slangc` and compared with the CPU (`selectDagCut`, `refitMeshletBounds`). Built only when `slangc` is found. |
| `cyprisme_measurements` | Measurements | Reproducible benchmarks for cooking, compression ratio, decompression throughput, refit/culling speed and geometry extraction. |
| `cyprisme_perf_guard` | Measurements | Performance ratios with limits (DAG traversal, culling SIMD/scalar, `resolveBackend`, `planFrame`, cook scaling); fails when a limit is exceeded. |

## Running Validation

### Under Cyngine's conditions

`scripts/validate_cyngine.py` builds CySokl, CySkalyr and Cyprisme with the engine's Clang 23.1.7,
CMake, Ninja, toolchain file and `slangc`, in the four tiers (Debug, Development, Test, Shipping),
with `CYPRISME_CYNGINE_TIER` (warnings as errors, the engine's floating-point and C runtime
options), offline, then runs every suite. See [the build manifest](BuildManifest.md).

```bash
python scripts/validate_cyngine.py --wsl --cyinsight-source <CyInsightLib 0.1.1 checkout>
```

With `CYPRISME_TRACE=ON`, `cyprisme_trace_regression` records a real `.cytrace`
and checks that Runtime, Cook, Gltf and asynchronous workers share one session,
including live timings, frame markers, counters, diagnostics and decoded file
records. The ordinary suites also run in this mode. Configure OFF separately
to verify ordinary operation without a tracing runtime or output file.

```bash
# Full validation (manifest SHA-256 + build + CTest + examples + measurements + perf guard)
python scripts/validate.py --run-measurements

# Debug, or against the shared CySkalyr / CySokl
python scripts/validate.py --config Debug
python scripts/validate.py --cyskalyr-shared

# Verify both SIMD-enabled and pure-Scalar builds
python scripts/verify_simd.py

# Android ARM64 (NDK), optionally running the tests on a connected device
python scripts/build_android.py --run-tests
```

MSVC Debug and AddressSanitizer builds cannot link a Release CySkalyr: `python scripts/build_deps.py` builds the Debug and ASan variants of CySokl and CySkalyr into `build/deps/`, from the last commit of each checkout (`git archive HEAD`), never from their working trees.
