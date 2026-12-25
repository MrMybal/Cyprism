# Cyprisme Version History

## 0.9.0 (not yet released)

Corrections of the audit of 2026-12-22 (B1 to B16, O1, A1, A2).

- **B1, small triangles** (`MeshCleaner`): a triangle was called degenerate below an absolute area
  of 0.5 mm², so a dense sphere lost 4 % of its triangles at a radius of 5 cm, 38 % at 2 cm, and
  was refused at 1 cm. The test is now relative to the longest edge
  (`CleanSettings::degenerateRelativeEpsilon`, new, `1e-12`), and `degenerateAreaEpsilon` goes from
  `1e-4` to `0` (no absolute threshold unless asked for). Generated normals have no threshold in cm
  either. **Results change** for meshes that had such triangles: cook them again.
- **B2, holes while a page is missing** (`selectDagCut`, `CyprismeDagTraversal.slang`): a cluster
  whose page was not in memory was skipped with nothing in its place; with the root page alone, up
  to the whole object was missing. A group is now opened only if the pages of all its children, and
  of the groups above it, are resident; otherwise its coarse clusters stay drawn. No hole, no crack,
  whatever pages are in memory (`computeOpenableGroups`, new). **Behaviour change**:
  `requestedPages` also lists the missing pages of the coarser levels above the cut (they are needed
  to reach it), and the missing pages of an asset without a DAG. **GPU hosts**:
  `DagTraversalResources` has one more buffer, `openableGroupBits` (last), to upload with
  `residentPageBits`; `isDagNodeInResidentCut` is the flat predicate for the same cut.
- **B3, visible pages evicted** (`PageStreamer`): the streamer only heard of the missing pages, so a
  page drawn at every frame looked old and left first (moving camera, budget = need + 10 %: 82 of 99
  evictions hit pages on screen). `DagSelectionScratch::usedPages` (new) lists the needed pages that
  are in memory, and `planFrame` never evicts them. **API change**:
  `planFrame(asset, requestedPages, usedPages, frameIndex)`; pass `scratch.usedPages`. **GPU
  hosts**: `requestedPageBits` becomes `neededPagePriorities` (see A1), which also gives the needed
  pages that are in memory: read it back for `usedPages`. `requestedPageSeen` is gone.
- **B4, parts missing from a level of detail** (`extractVisibilityGeometry`, `visitTriangles`,
  `buildBlasBuildDesc`): a part that cannot be simplified keeps its level as root clusters, and every
  coarser level left it out (no small part in reflections and ray-traced shadows). A level is now the
  whole surface (`isNodeAtLod`, new, in `Asset.h`). Same family: `visitTriangles` clamps `lodLevel`
  to the last level as the others do (it visited nothing), `buildDynamicBlasRefitDesc` counts the
  clusters of LOD 0 only (it counted every cluster of their pages), and the level filter of the debug
  GLB keeps clusters, not whole pages. **Results change**; micromaps cooked in BLAS order for a level
  above 0 (`buildOpacityMicromapsForBlas`) must be cooked again.
- **B5, tangents on mirrored UV seams** (`cleanMesh`): the generated tangents of the corners were
  summed per vertex, so a vertex on a mirrored seam kept the tangent and the sign of one side only
  (a line in the lighting of a symmetric face or armour). Such a vertex is now duplicated, one copy
  per side, with every stream and its morph deltas. **Results change** for meshes cooked without
  tangents of their own and with mirrored UVs (a few more vertices): cook them again. The others
  keep the same bits.
- **B6, alpha cutoff of the micromaps** (`buildOpacityMicromaps`, `buildOpacityMicromapsForBlas`):
  they always cut at 0.5, whatever the `alphaCutoff` of the material, so foliage was not the same
  rasterized and ray traced. The cutoff of the material is now used. **Results change** for materials
  whose cutoff is not 0.5: cook their micromaps again (same bytes at 0.5).
- **B7, unmeasured triangles** (`buildOpacityMicromapsForBlas`): every triangle without a measure was
  `Opaque`, glass and foliage without a texture included, and rays skipped their transparency. Only
  the slices of an opaque material stay `Opaque`; the others are `UnknownOpaque` (-4), so their
  any-hit shader runs. **Results change**: cook the micromaps again for such meshes.
- **B8, glTF parts without normals**: merged with a part that has normals, a part without got "up" at
  every vertex, and nothing corrected it afterwards; the same for tangents. They are now generated for
  each incomplete part, in the merged mesh and in the mesh of each node. As glTF asks, the tangents of
  a part without normals are ignored. A mesh without a skin merged with an animated one was hung on
  bone 0: it now follows the joint above its node (a sword in a hand), else a bone that never moves,
  `cyprisme_static`, added at the end of the skeleton. **Results change** for such files: import and
  cook them again. New internal file `src/cook/VertexFrames.cpp` (add it to a hand-made build).
- **B9, glTF with several skeletons**: `mergedMesh` kept the first skeleton only, and the vertices of
  the other skins kept their bone numbers, which then named other bones. Its skeleton now has the bones
  of every skin, and the vertices are renumbered. A bone is a joint and its inverse bind matrix: when
  two skins bind a joint in two ways, two bones have its name (animate both). A file with one skin gives
  the same bones as before. **Results change** for the others: import and cook them again. A vertex
  bound to a joint that its skin does not have is now an error (`CorruptData`).
- **B10, damaged file headers**: `readCyprismePageFromFile` and `FilePageIoBackend::create` did not
  compare the section count with the size of the file, nor check the version: a few damaged bytes asked
  for 192 MB, or threw `std::bad_alloc`, and any format was read as 2.0. Everything that opens a file
  now goes through one header reader, with the checks and the codes of `inspectCyprismeHeader`
  (`CorruptData`, `UnsupportedVersion`; some were `IoError`). A page table that points outside the
  pages is refused when the asset is loaded, whichever pages are asked for: the asynchronous loader
  allocated up to 4 GB for such a page.
- **B11, saving an asset read in part** (`writeCyprismeToMemory`, `writeCyprismeToFile`): the page table
  was made again from the pages in memory, so an asset opened with `loadRootPageOnly` and saved lost all
  its other pages; the same for its skeleton, morph targets, ray tracing data, user chunks or shading
  attributes when `ReadOptions` left them out. The write is now refused (`InvalidArgument`) and the file
  is not touched. **New public fields**: `CyprismeAsset::hasSkippedSections` (clear it to drop these
  sections on purpose) and `MeshletPageData::skippedAttributes`, set by the reader.
- **B12, glTF names on Windows** (`importGltfFromFile`): cgltf opened the file and the `.bin` beside it
  with `fopen`, which reads a name in the code page of the machine: a path with an accent was not found.
  Names are UTF-8 there too, as in the rest of the library. `cyprisme_cli` gave its arguments in the
  code page of the machine: it now gives them in UTF-8. A name that is not UTF-8 is a file that is not
  found (`IoError`); every function that opens a file threw an exception for it.
- **O1, partial reads** (`readCyprismeFromFile`): the whole file was read and hashed, even for its root
  page. Without every page, only the header, the sections and the pages asked for are read (root page of
  a 30 MB file: 42 ms before, 6 ms now, in the cache of the system). **Behaviour change**: the content
  hash of the file cannot be verified then; the pages read are, with their own hash. Reading every page
  verifies it as before.
- **A1, pages by visible error** (`selectDagCut`, `PageStreamer`): missing pages came in traversal
  order, and a view that needed more than the budget kept the pages that came first, wherever the
  camera went. `DagSelectionScratch::pagePriorities` (new) is the error, in pixels, that stays on screen
  without each page; `requestedPages` is sorted by it, coarse pages first. Given to `planFrame` (new
  last argument, optional), it also lets a missing page take the place of one in use that matters 1.25
  times less (half of the needed budget, camera crossing a 200 m ground: 57,000 px of error before,
  56 px now, 55 px from an empty memory). `StreamPlan::loadPriorities` (new) goes to
  `PageLoadRequest::priority`. **GPU hosts**: `neededPagePriorities`, one `uint` per page, holds the
  same values as float bits.
- **A2, tests on the visible result** (`cyprisme_visible_result_regression`, new): what is drawn at every
  level, with every page, some pages or the root page alone, is compared with the shape the mesh was
  made from: spheres from 0.2 mm to 500 m, a mirrored texture, five materials (one of a few triangles),
  a camera turning with a budget of 0, 3 and 20 pages. Surface, cracks, distance to the shape against
  the error the library states, texture coordinates, tangent frames, materials. Fails in 3,488 places
  on 0.8.1.
- **B13, unreadable page** (`PageStreamer`, `AsyncPageLoader`): its failure was dropped, and it was read
  again at every frame (600 times in 600 frames). It is now tried again after 32 frames, then 64, up to
  4096, and `PageStreamer::failedPages()` (new) gives the host the page, the reason and the number of
  attempts. `applyCompletions` does it; a host that handles completions itself calls `markPageFailed`
  (new). **Behaviour change**: `applyPlanFromMemory` loads the other pages of the plan before it returns
  the error.
- **B14, direct write to the final file** (`writeCyprismeToFile`, `exportDebugGlbToFile`): the file was
  emptied, then written, and an error at closing went unseen. A full disk or a cook that was stopped
  lost the previous one. The bytes now go to a `.tmp` file beside it, which then takes its name: the file
  is always the old one or the new one, whole. It needs the room of both for a moment. `cyprisme_cli`
  also reports an OBJ dump that could not be written to the end.
- **B15, angle of the generated normals** (`CleanSettings::normalCreaseAngleRadians`): the setting was
  read nowhere, and a cube without normals whose faces share their vertices came out with round edges.
  An edge sharper than the angle (60 degrees by default) now splits its vertices, each side with its own
  normal. **Result change**: meshes imported without normals that have such edges get flat faces and
  more vertices (cube: 24 instead of 8); a smooth one is the same to the bit. Pi gives the previous
  result. The glTF importer does the same for a part without normals
  (`GltfImportOptions::normalCreaseAngleRadians`, new).
- **B16, pages being read** (`PageStreamer`): only the pages in memory counted, so the requests of
  several frames went past the budget together with a slow disk (684 KB for a budget of 614). A planned
  page now has its place at once (`loadingBytes()`, new). **Behaviour change**: a page is in
  `pagesToLoad` once, not at every frame until it is there; it counts until `markPageLoaded`,
  `markPageFailed` or `markPageLoadCancelled` (new), or for `PageStreamerConfig::loadTimeoutFrames`
  (new, 600). `StreamPlan::pagesToCancel` (new) lists the pages on their way that the view no longer
  needs.
- **Up to 8 bones a vertex** (`RawMesh::skinBoneIndicesMore`, `skinBoneWeightsMore`,
  `MeshletPageData::skinWeightsMore`, new): the glTF importer read the first set only (`JOINTS_0`), and
  a vertex lost its other bones without a word, even the heaviest. Every set is now read; the 8 largest
  weights are kept and take the weight of the others. `GltfImportResult::verticesOfMoreBones` and
  `largestWeightLeftOut` (new) say what is left out. The bones after the fourth are a stream of their
  own, written only in the pages that need it: other files keep their bytes. **A page that has it cannot
  be read by an earlier build.** A host that skins on the GPU adds the second stream; the 16-byte
  `GpuSkinWeights` does not change. Import and cook such meshes again.
- **Each mesh once** (`GltfImportOptions::eachMeshOnce`, new, off by default): `meshes` holds each mesh of
  the glTF file once, without the transform of the nodes and without a skeleton, even if a thousand nodes
  place it. For a host that reads the nodes itself.
- **Proxies of very dense meshes** (`buildCollisionProxy`, `buildVisibilityProxy`): the target ratio stopped
  at one triangle in twenty, whatever was asked; it now goes down to one in a hundred thousand, and
  `targetError` still bounds what the shape loses. **Results change** for meshes cooked with a ratio under
  0.05. Open borders are kept as they are, as before.
- **CMake**: `find_package(Cyprisme 0.9)`; CySkalyr 0.12.1 and CySokl 0.4.0, as before. The format stays
  2.0. **Meshes to cook again** for B1, B4 (opacity micromaps above LOD 0), B5 to B9 and B15: files that
  exist keep these defects. Sources compiled by hand: `src/cook/VertexFrames.cpp` is new.

## 0.8.1 (not yet released)

Fixes from Cyngine's second handoff (`.cyprisme` format 2.0, unchanged). No API change; the cooked
bytes and the result fingerprints are the same. **Behaviour change**: some damaged files that
used to be read are now refused.

- **Bounded reading** (`Reader.cpp`): twenty arrays were sized by a count read from the file
  before its bytes were checked, so twelve bytes could ask for several gigabytes. Each count is
  now compared with the bytes left in its section first. A page cannot claim more vertices than
  its meshlets address (256 each), and after a page is decoded every meshlet vertex reference
  and every triangle corner is checked: before, a bad index sent every consumer (CPU extraction,
  BLAS builds, GPU) reading outside the page. Such files now end in `CorruptData`, even when
  `verifyContentHash` is off (`testReaderRefusesHostileCounts` in `cyprisme_meshlet_regression`).
- **UTF-8 file names on Windows**: the streams of the readers, the writer, the page backend and
  the glTF debug exporter took the name as a `std::string`, read in the machine's code page, and
  the two page backends used `CreateFileA`. A folder with an accent or a non-Latin name was not
  found, or the file was written under another name. The streams now open a
  `std::filesystem::path` built from UTF-8 (`src/detail/FilePath.h`, new) and the backends use
  `CreateFileW` (`testFileNamesAreUtf8` in `cyprisme_v03_features_regression`).
- **Android below API 28**: `alignedAlloc` uses `posix_memalign` when `__ANDROID_API__ < 28`
  (Bionic has `aligned_alloc` from API 28 only); still freed by `std::free`.
- **Version**: `libraryVersion()` said 0.6.1 since 0.7.0; the numbers now match `versionString()`
  (checked by `cyprisme_contracts`).
- **Build manifest**: `src/trace` is named among the private include directories.
- **CMake**: `find_package(Cyprisme 0.8)`; requires CySkalyr 0.12.1 (0.8.0 required 0.12.0), which
  follows CySokl 0.4.0: same interface and results, the shared CySokl has the SOVERSION 0.4.

## 0.8.0 (not yet released)

Move to CySkalyr 0.12.0 (`.cyprisme` format 2.0, unchanged). No API change; the cooked bytes and
the result fingerprints are the same.

- **CMake**: `find_package(Cyprisme 0.8)`; requires CySkalyr 0.12.0 (0.7.0 required 0.11.1), whose
  shared library has the SOVERSION 0.12, with CySokl 0.3.1 as before. CySkalyr 0.12 gives the same
  bits as 0.11.1 for every function; its new types (`Vec3A`, `Vec3Wide`) are not used yet.

## 0.7.0 (not yet released)

Cyngine integration: the host's task system and the engine's build conditions (`.cyprisme`
format 2.0, unchanged). The cooked bytes and the result fingerprints are the same.
**Behaviour change** for `AsyncPageLoader::stopWorker()`.

- **Cook jobs**: `ICookJobs` (`<cyprisme/cook/CookJobs.h>`) runs the parallel loops of a cook. A
  host passes its own in `CookSettings::jobs` (also `CleanSettings`, `MeshletBuildSettings`,
  `DagBuildSettings`, `WriteOptions`, and a batch through its settings): Cyprisme then creates no
  thread. Without one, a cook or a batch creates one `CookThreadPool` for its duration (threads
  created when a loop first needs them) instead of threads for each loop. The collision and
  visibility proxies are built next to the meshlets on the same jobs (no more `std::async`). Same
  bytes with and without jobs, for any thread count (`cyprisme_cook_jobs_regression`).
- **Page loader on a host executor**: `IPageExecutor`, `AsyncPageLoader::startWorker(executor)`
  and `startWorkers(executor, n)`: at most `n` runners are handed to the host, each decoding pages
  and handing itself over again while some are pending; no thread is created. `startWorker()` and
  the new `startWorkers(n)` keep the loader's own threads. A page's staging buffer is no longer
  `thread_local`: nothing outlives the job.
- **Behaviour change**: `stopWorker()` waits for the runners handed over and **leaves pending
  requests queued** (it used to decode them all first): call `pumpOne()` or start again to finish
  them.
- **Cyngine build** ([build manifest](docs/BuildManifest.md)): `CYPRISME_CYNGINE_STRICT` and
  `CYPRISME_CYNGINE_TIER` reproduce the engine's options and tiers; `scripts/validate_cyngine.py`
  builds and tests the four tiers with the engine's Clang 23.1.7 on Windows and Linux. clang-cl
  takes `/clang:-ffp-contract=off /clang:-fno-fast-math` instead of `/fp:strict`; third-party
  headers are included between pragma push/pop; `CYPRISME_TRACE_ENABLED` follows
  `CYINSIGHTLIB_ENABLED` when it is not defined; the sources can be grouped (unity build).
- **CMake**: `find_package(Cyprisme 0.7)`; same dependencies (CySkalyr 0.11.1, CySokl 0.3.1,
  CyInsightLib 0.1.1 when traced).

## 0.6.1 (not yet released)

Dependency patch releases (`.cyprisme` format 2.0, unchanged). No API change; the result
fingerprints are the same.

- **CMake**: `find_package(Cyprisme 0.6)`; requires CySkalyr 0.11.1 and CySokl 0.3.1 (0.6.0
  accepted 0.11.0 and 0.3.0). CySokl 0.3.1 fixes `String` growth under GCC.
- **Tracing**: `CYPRISME_TRACE` uses CyInsightLib 0.1.1 (tag `v0.1.1`, commit `bc84472`), from an
  installed package or fetched from GitHub. Tracing OFF (the default) no longer searches for
  CyInsightLib nor downloads it: Cyprisme compiles the macros out with its own header.

## 0.6.0 (not yet released)

Latest Cyngine dependencies and optional tracing (`.cyprisme` format 2.0, unchanged). No API
change; the result fingerprints are the same on Windows, Linux and Android ARM64.

- **CMake**: `find_package(Cyprisme 0.6)`; requires CySkalyr 0.11 and CySokl 0.3 (0.5.0 required
  0.10 and 0.2). CySkalyr 0.11 gives the same bits as 0.10 for every exact function.
- Optional CyInsightLib instrumentation (`CYPRISME_TRACE`): operation timings,
  streaming metrics and diagnostics share the host application's runtime/session.
- CLI, examples and measurement tools can write `.cytrace` captures through
  `CYPRISME_TRACE_FILE`. OFF builds compile the events out and need no tracing runtime.
- [Tracing guide](Documentation/Documentation.html#/en/tracing).

## 0.5.0 (not yet released)

Removal of the API deprecated in 0.4.0 (`.cyprisme` format 2.0, unchanged). **Breaking** for code
that still passes a `CpuBackend` to `refitMeshletBounds`.

- **Refit**: the overload of `refitMeshletBounds` that took a `CpuBackend` is removed. Drop the
  argument: CySkalyr chooses the instruction set (`cysokl::setMaxCpuBackend` caps it). The culling
  functions keep their `CpuBackend` parameter: they run Cyprisme's own kernels.
- **CMake**: `find_package(Cyprisme 0.5)`; CySkalyr 0.10 (0.4.0 required 0.8) and CySokl 0.2.
  CySkalyr 0.9 and 0.10 add rigid poses that Cyprisme does not use; its results stay the same.
- **Comments**: the installed headers and the DAG traversal shader no longer refer to formats 1.x.
- Same results as 0.4.0: the result fingerprints are unchanged on Windows, Linux and Android ARM64.

## 0.4.0 (not yet released)

Move to CySkalyr and to Cyngine's frame (`.cyprisme` format 2.0). **Breaking**: the public API,
the units and the file format change; files of format 1.x are refused.

### Migrating from 0.3

- **Frame and unit**: +X forward, +Y right, +Z up, left-handed, centimetres, as every Cyngine
  library. glTF is converted once, at import (`cyskalyr::kGltfFrame`); a `RawMesh` built by hand
  must be in Cyngine's frame. Every length setting is now in cm (`CollisionExtractOptions::
  maxGeometricError` 5 cm, `weldEpsilon` 0.01 cm, ...); relative errors keep their values.
- **Format 2.0**: re-cook every asset from its source. Readers refuse format 1.x with
  `StatusCode::UnsupportedVersion` and a message saying so; there is no compatibility reader.
- **CySkalyr types**: `Vec2/3/4`, `Quat`, `Mat4` -> `cyskalyr::` types of the same name;
  `Mat4d` -> `cyskalyr::DMat4`; `WorldPos` -> `cyskalyr::DVec3`; `Aabb3f` -> `cyskalyr::Aabb`
  (`lower` / `upper`, empty box at +-infinity); `BoundingSphere` -> `cyskalyr::Sphere`;
  `FrustumPlanes` -> `cyskalyr::Frustum`; `NormalCone` -> `cyskalyr::NormalCone`. Large worlds use
  CySkalyr's `toCameraRelative` and `SectorCoord` (65,536 cm sectors). The `cyprisme/math/`
  headers are removed.
- **CMake**: `find_package(Cyprisme 0.4)`; `CMAKE_PREFIX_PATH` must also hold CySkalyr 0.8 and
  CySokl 0.2, in the flavour (static or shared) Cyprisme was built with.
- **Refit**: call `refitMeshletBounds` without `CpuBackend`; the former overload is deprecated
  and goes in 0.5.0. Size the scratch with `DynamicRefitScratch::reserveForPage`.

### Changes

- **CySkalyr everywhere**: every internal computation uses CySkalyr's exact functions; results
  are the same bits on Windows, Linux (GCC, Clang, ASan) and Android ARM64.
- **Refit on CySkalyr's batch kernel** (`boundsOfPointRanges`, one call per page): about -20 %
  per meshlet on x86-64 AVX-512, +4 % on ARM64 NEON (Quest 3) with CySkalyr 0.8. Culling keeps
  Cyprisme's kernels: the same masks as CySkalyr 0.8's `cullSpheresAndCones` on records, a little
  faster for the byte mask (0.9 against 1.1 ns per meshlet on AVX-512, 5.6 against 5.9 on NEON).
- **Validation**: `cyprisme_cyskalyr_link` checks the linked CySkalyr and CySokl;
  `scripts/build_deps.py` builds their Debug and ASan variants from their last commit.
- **Seam welding on CySkalyr 0.7's `roundToI64`** (one conversion, defined for every input):
  `extractCollisionSource` is faster than before the move, by 20 to 33 % on x86-64 and 13 to 21 % on
  ARM64 (Quest 3), same results.

### Limitations

- The GitHub Actions workflow does not yet provide CySkalyr and CySokl: it cannot configure the
  project until it does.

### Performance and correctness (since 0.3.0, before the move)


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
