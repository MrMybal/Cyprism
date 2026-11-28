# Cyprisme Validation & Testing

All validation targets are opt-in (`CYPRISME_BUILD_TESTS=ON`, `CYPRISME_BUILD_MEASUREMENTS=ON`, `CYPRISME_BUILD_EXAMPLES=ON`, `CYPRISME_SANITIZE_ADDRESS=ON`) and fully self-contained offline using procedural geometry.

## Test Suites

| Test Executable | Category | Coverage |
| --- | --- | --- |
| `cyprisme_contracts` | Contracts | `sizeof`/`alignof`/`offsetof` 16B C++↔Slang ABI checks, XXH64 test vectors, `Status`/`Result<T>`, `LinearArena`, XSAVE CPU policy, SIMD AABB parity. |
| `cyprisme_foundation_regression` | Regression | LWC precision at 100M km and galactic `SectorCoord`, bounding sphere enclosure, 16/21-bit position quantization bounds, octahedral normal/tangent error, exact sum-preserving skin weights. |
| `cyprisme_meshlet_regression` | Regression | NaN/degenerate cleanup, normal/tangent generation, meshlet bounds, all 3 quantization modes, position-only fast read, `UserChunks`, corruption checksum detection, bit-for-bit determinism. |
| `cyprisme_dag_regression` | Regression | Multi-level Cluster DAG, error monotonicity, parent sphere enclosure, **topological zero-crack / zero-hole verification** across mixed-LOD camera cuts, zero-allocation `DagSelector`, `PageStreamer` LRU + Page 0 pinning, determinism. |
| `cyprisme_skeletal_dynamic_regression` | Regression | Skinned cylinder + morph target cooking/round-trip, CPU skinning/morph evaluation, SIMD vs Scalar parity on `refitMeshletBounds` and `cullMeshletsBatch`. |
| `cyprisme_rt_and_extract_regression` | Regression | BLAS/Cluster-BLAS/CLAS/DynamicRefit descriptors, seam-welded watertight collision extraction (LOD0, DAG budget, Proxy), LWC `WorldPos` extraction, selective `AlphaTested` UV visibility extraction, zero-copy `visitTriangles`, proxies-only partial `.cyprisme` read. |
| `cyprisme_gltf_regression` | Regression | Procedural GLB 2.0 import, `double` node transforms, `alphaMode`/`doubleSided` → `SurfaceFlags` mapping. |
| `cyprisme_v02_features_regression` | Regression | Opacity micromaps, async page loading and GLB debug export. |
| `cyprisme_v03_features_regression` | Regression | Memory-mapped page I/O and deterministic batch cooking. |
| `cyprisme_measurements` | Measurements | Reproducible benchmarks for cooking, compression ratio, decompression throughput, SIMD refit/culling speedup, and geometry extraction. |

## Running Validation

```bash
# Full validation (manifest SHA-256 + build + CTest + 4 examples + benchmarks)
python scripts/validate.py --run-measurements

# Verify both SIMD-enabled and pure-Scalar builds
python scripts/verify_simd.py
```
