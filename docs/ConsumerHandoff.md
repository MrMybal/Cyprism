# Cyprisme Consumer Handoff (`Cyveyl` & `Cyphys`)

Ready-to-consume CMake package reference for integrating **Cyprisme v0.9.0** (`.cyprisme` format 2.0) into **Cyveyl** (Vulkan 1.3+ / Slang renderer) and **Cyphys** (3D physics & visibility traces).

**What changed in 0.9.0** (audit of 2026-12-22, details in `VERSION.md`): the format stays 2.0, but **meshes cooked before keep the defects of the cooker** (small triangles removed, mirrored UV seams, opacity micromaps with a cutoff other than 0.5, glTF files with incomplete parts or several skins, generated normals): cook them again.
- **Streaming, to adapt**: `PageStreamer::planFrame` takes `scratch.usedPages`, and `scratch.pagePriorities` (optional); `requestedPages` also lists the pages of the coarser levels above the cut. A page is in `pagesToLoad` once: say what became of it with `markPageLoaded`, `markPageFailed` or `markPageLoadCancelled` (`AsyncPageLoader::applyCompletions` does the first two).
- **GPU selection, to adapt**: `DagTraversalResources` has `openableGroupBits` (new, last) and `neededPagePriorities` (one `uint` per page, in place of `requestedPageBits`). A host with its own flat predicate must use `isDagNodeInResidentCut`: skipping a node whose page is missing leaves a hole.
- **Sources compiled by hand**: `src/cook/VertexFrames.cpp` is new (`docs/BuildManifest.md`).
- `writeCyprismeToMemory` refuses an asset read in part (`InvalidArgument`); a file read in part is not checked with its content hash, only its pages are.

**What changed in 0.8.1**: a damaged or hostile file is refused with `CorruptData` before anything is sized by it (counts compared with the bytes of their section, page counts bounded by what the meshlets address, every meshlet vertex reference and triangle corner checked after decoding); file names are UTF-8 on Windows too; `alignedAlloc` builds for Android below API 28. No API change, the format stays 2.0 and the cooked bytes are the same. It requires CySkalyr 0.12.1, which follows CySokl 0.4.0 (same results; a shared CySokl 0.4.0 has the SOVERSION 0.4).

**What changed in 0.8.0**: it requires CySkalyr 0.12.0 (shared library SOVERSION 0.12), still with CySokl 0.3.1. No API change, the format stays 2.0 and every result is the same: CySkalyr 0.12 gives the same bits as 0.11.1.

**What changed in 0.7.0**: the host's task system runs the cook and the page decoding. `ICookJobs` (`<cyprisme/cook/CookJobs.h>`), passed in `CookSettings::jobs` (and `WriteOptions::jobs`), runs every parallel loop of a cook: no thread is created then; without it a cook creates one `CookThreadPool` for its duration. `IPageExecutor` with `AsyncPageLoader::startWorker(executor)` / `startWorkers(executor, n)` decodes pages on the host's executor without any thread. **`stopWorker()` now leaves pending requests queued** (it decoded them all before): `pumpOne()` or a new start finishes them. Same cooked bytes, format 2.0. Build conditions for engines that compile the sources themselves: `docs/BuildManifest.md`.

**What changed in 0.6.1**: it requires CySkalyr 0.11.1 and CySokl 0.3.1 (0.6.0 accepted 0.11.0 and 0.3.0), with the same results; traced builds use CyInsightLib 0.1.1. No API change; the format stays 2.0. 0.6.0 had moved to CySkalyr 0.11 and CySokl 0.3 and added optional CyInsightLib tracing (`CYPRISME_TRACE`, OFF by default).

**What changed in 0.5.0**: the deprecated `refitMeshletBounds` overload that took a `CpuBackend` is removed (call it without one: CySkalyr chooses the instruction set). It requires CySkalyr 0.10 instead of 0.8, with the same results. Nothing else changes; the format stays 2.0.

**What changed in 0.4.0** (see `docs/Conventions.md`):
- Cyngine's frame and unit everywhere: +X forward, +Y right, +Z up, left-handed, **centimetres**. Front faces: `cross(b - a, c - a)` points out of the surface.
- Format 2.0: files of format 1.x (metres, +Y up) are refused with `StatusCode::UnsupportedVersion`; re-cook them from their source.
- The public API uses CySkalyr's types (`cyskalyr::Vec3`, `Mat4`, `DMat4`, `DVec3`, `Aabb`, `Sphere`, `Frustum`, `NormalCone`); `cyprisme/math/` no longer exists.
- `refitMeshletBounds` has an overload without `CpuBackend`; the former one was deprecated (removed in 0.5.0).

---

## 1. Installed Package Location & CMake Integration

- **`CMAKE_PREFIX_PATH`**: the installation prefix chosen with `cmake --install ... --prefix <prefix>`, plus
  the prefixes of **CySkalyr 0.12.1** and **CySokl 0.4.0**: `CyprismeConfig.cmake` calls
  `find_dependency(CySkalyr 0.12.1)`. Use the flavour (static or shared) Cyprisme was built with.
- **MSVC configurations**: install `Release` (`Cyprisme*.lib`) and `Debug` (`Cyprisme*d.lib`) separately when consumers need both `/MD` and `/MDd`.

```cmake
# Configure consumer with:
#   cmake -S . -B build -DCMAKE_PREFIX_PATH="<prefix>;<CySkalyr prefix>;<CySokl prefix>"

find_package(Cyprisme 0.9 CONFIG REQUIRED)

# Runtime-only consumers (Cyveyl runtime, Cyphys runtime, dedicated server):
target_link_libraries(MyRuntimeTarget PRIVATE Cyprisme::Runtime)

# Full authoring/cooking + glTF import consumers (tools, editor, offline cookers):
target_link_libraries(MyToolTarget PRIVATE Cyprisme::Cyprisme)
```

### Exported CMake Targets

| Target | Role | Links |
| --- | --- | --- |
| `Cyprisme::Runtime` | `.cyprisme` reader/decompression, `DagSelector`, `PageStreamer`, `DynamicRefit` (refit on CySkalyr, SIMD culling), RT descriptors (`AccelerationDesc.h`), `GeometryExtract.h`. Zero cooking code, zero `cgltf`, zero GPU/physics headers. | `CySkalyr::CySkalyr` (PUBLIC), lightweight `meshoptimizer` codecs |
| `Cyprisme::Cook` | `MeshCleaner`, `MeshletBuilder`, `DagBuilder`, `SkeletalCooker`, `RtPreparer`, `ProxyBuilder`, `Writer`, `Cooker`. | `Cyprisme::Runtime` |
| `Cyprisme::Gltf` | glTF 2.0 / GLB importer (`GltfImporter.h`). | `Cyprisme::Cook` |
| `Cyprisme::Cyprisme` | Umbrella interface target combining `Runtime` + `Cook` + `Gltf`. | — |

### Exported CMake Path Variables (Relocatable)

| Variable | Resolved Path (relative to prefix) | Purpose |
| --- | --- | --- |
| `Cyprisme_INCLUDE_DIR` | `<prefix>/include` | Public C++20 headers (`#include <cyprisme/...>`) |
| `Cyprisme_SHARED_HEADERS_DIR` | `<prefix>/include/cyprisme/shared` | Shared C++20 ↔ Slang headers (`GpuCommon.h`, `GpuVertex.h`, `GpuMeshlet.h`, `GpuSkinning.h`) |
| `Cyprisme_SHADERS_DIR` | `<prefix>/share/Cyprisme/shaders` | Slang modules: `CyprismeShared.slang`, `CyprismeCulling.slang`, `CyprismeDagTraversal.slang`, `CyprismeSkinning.slang`, `CyprismeRefit.slang` |

Example Slang compiler flags in **Cyveyl**:
```cmake
# slangc -I "${Cyprisme_SHADERS_DIR}" -I "${Cyprisme_SHARED_HEADERS_DIR}" ...
# Inside .slang shaders:
#   #include "cyprisme/CyprismeShared.slang"
```

### GPU cluster selection (`CyprismeDagTraversal.slang`)

Top-down DAG traversal on the GPU, same selection as `selectDagCut` (verified by the
`cyprisme_gpu_shader_sim` test, which runs this exact shader source compiled to C++). Upload
`dagNodes`, `dagGroups`, `dagTraversal.nodeCreatedByGroup` and `dagTraversal.groupCullSpheres`
(`cyskalyr::Sphere`, 16 bytes: `float4` with the centre in xyz and the radius in w) verbatim. When
pages arrive or leave, upload `residentPageBits` and `openableGroupBits`
(`computeOpenableGroups(asset, streamer.residencyMask(), bits)`): where a page is missing, the coarser
clusters are drawn in its place. **Never skip a node of the ideal cut because its page is missing:
that leaves a hole.** A host that evaluates every node instead uses `isDagNodeInResidentCut`
(`CyprismeCulling.slang`) with the same bits. Then record per view:

1. `cyprismeDagTraversalBegin` (1 group), then `cyprismeDagTraverseRoots` (`ceil(rootCount / 64)`);
2. for `pass = 0 .. maxLodLevel`: `cyprismeDagPrepareNextPass` (1 group) then
   `cyprismeDagTraverseGroups` as `DispatchIndirect(indirectArgs)`, with `parity = pass & 1`.

UAV barrier between dispatches. Outputs: `selected` (page, local meshlet, node, LOD) for the
per-meshlet frustum/cone pass (`isMeshletBoundsVisible`), `requestedPages` (needed and missing, each
page once, in any order) and `neededPagePriorities` (one `uint` per page, cleared every frame: the bits
of the error, in pixels, that stays on screen without the page; 0 when the view does not need it). Read
both back: the needed pages that are resident are the `usedPages` of `PageStreamer::planFrame`, without
which it evicts pages that are on screen, and the priorities, read as `float`, its `pagePriorities`: the
largest errors on screen load first, and a view that needs more than the budget keeps what matters most. `groupVisitStamp` is zero-initialized once; `frameStamp` must be non-zero
and change every traversal.

### GPU refit with normal cones (`CyprismeRefit.slang`)

`computeMeshletBoundsAndConeFromPositions` rebuilds the bounding sphere and the backface cone of
a deformed meshlet (same algorithm as the CPU `refitMeshletBounds(page, positions, bounds, aabbs,
scratch, /*recomputeNormalCones=*/true)`; `meshletTriangles` = the page's 8-bit indices packed 4 per `uint`). On the CPU the cone is
opt-in: it costs about +250 ns per 64-triangle meshlet (x4 the refit) for ~40 % of meshlets
backface-culled on a closed mesh; on the GPU it is cheap and recommended for skinned meshes.

---

## 2. Key Public Signatures for `Cyveyl` (Rendering / Ray Tracing / Streaming)

All symbols live in `namespace cyprisme` (and `namespace cyprisme::gpu` for GPU POD structs).

### A. Shared C++20 ↔ Slang Structs (`<cyprisme/shared/*.h>`)

- `<cyprisme/shared/GpuVertex.h>`:
  - `struct GpuPositionQuantized { uint32_t xyPacked; uint32_t zFlagsPacked; };` *(8 B)*
  - `struct GpuPositionQuantized21 { uint32_t lo; uint32_t hi; };` *(8 B)*
  - `struct alignas(16) GpuPositionFloat4 { float x, y, z, w; };` *(16 B)*
  - `struct alignas(16) GpuVertexAttribQuantized { uint32_t normalOctPacked, tangentOctPacked, uv0Packed, colorAndFlags; };` *(16 B)*
  - `struct GpuVertexAttribExtra { uint32_t uv1Packed, tangentSignAndPad; };` *(8 B)*
- `<cyprisme/shared/GpuMeshlet.h>`:
  - `struct alignas(16) GpuMeshlet { uint32_t vertexOffset, triangleOffset, vertexCount, triangleCount; Float4 boundingSphere; Float4 normalCone; uint32_t materialIndex, groupIndex, flags, pageIndex; };` *(64 B)*
  - `struct alignas(16) GpuMeshletBounds { Float4 boundingSphere; Float4 normalCone; };` *(32 B)*
  - `struct alignas(16) GpuClusterGroup { Float4 boundingSphere; float groupError, parentError; uint32_t lodLevel, clusterStart, clusterCount, parentGroupIndex, pageIndex, flags; Float4 aabbMinPad; };` *(64 B)*. `[clusterStart, clusterStart + clusterCount)` is the contiguous range of the group's child nodes in `dagNodes`; with `CyprismeAsset::dagTraversal` (per-node creating group, per-group subtree cull sphere) a GPU or CPU traversal can walk the DAG top-down (see `docs/BinaryFormat.md`, section 13).
  - `struct alignas(16) GpuDagNode { Float4 boundingSphere, parentBoundingSphere; float error, parentError; uint32_t childOffset, childCount, groupIndex, pageIndex, lodLevel, flags; };` *(64 B)*
- `<cyprisme/shared/GpuSkinning.h>`:
  - `struct alignas(16) GpuSkinWeights { uint32_t boneIndices01, boneIndices23, weights01, weights23; };` *(16 B)*. One a vertex in `MeshletPageData::skinWeights`; the fifth to eighth bones in `skinWeightsMore`, empty when no vertex of the page has any.
  - `struct alignas(16) GpuSkinWeights8 { GpuSkinWeights low4, high4; };` *(32 B)*
  - `struct alignas(16) GpuMeshletSkinInfo { uint32_t boneListOffset, boneCount, firstBoneIndex, lastBoneIndex; Float4 envelopeSphere; };` *(32 B)*

### B. Large World Coordinates (CySkalyr: `<cyskalyr/lwc/WorldCoords.h>`, `<cyskalyr/lwc/Sectors.h>`)

Cyprisme has no large-world types of its own. `.cyprisme` positions are mesh-local (f32, cm);
place them in the world with CySkalyr:

```cpp
// f64 world position, rounded once to f32 near an origin (the camera, or a sector origin):
cyskalyr::Vec3 cyskalyr::toCameraRelative(const cyskalyr::DVec3& world, const cyskalyr::DVec3& origin) noexcept;
cyskalyr::Mat4 cyskalyr::toCameraRelative(const cyskalyr::DMat4& world, const cyskalyr::DVec3& origin) noexcept;

// Sectors of 65,536 cm (cyskalyr::kDefaultSectorSize), three i64 coordinates:
struct cyskalyr::SectorCoord { i64 x, y, z; };
cyskalyr::SectorCoord cyskalyr::sectorOf(const cyskalyr::DVec3& world, f64 sectorSize = kDefaultSectorSize) noexcept;
cyskalyr::DVec3 cyskalyr::sectorOrigin(const cyskalyr::SectorCoord& sector, f64 sectorSize = kDefaultSectorSize) noexcept;
cyskalyr::Vec3 cyskalyr::localInSector(const cyskalyr::DVec3& world, const cyskalyr::SectorCoord& sector, ...) noexcept;
cyskalyr::DVec3 cyskalyr::worldFromSector(const cyskalyr::SectorCoord& sector, const cyskalyr::Vec3& local, ...) noexcept;
```

`DagViewParams::cameraLocalPos` is the camera in the mesh's local space (cm), computed that way.

### C. Asset Container & Reader (`<cyprisme/runtime/Asset.h>`, `<cyprisme/runtime/Reader.h>`)

```cpp
struct CyprismeAsset {
    u16 formatMajor, formatMinor;
    MeshFlags meshFlags;
    cyskalyr::Aabb localAabb;
    cyskalyr::Sphere boundingSphere;
    QuantizationConfig quantization;
    u32 maxMeshletVertices, maxMeshletTriangles, maxLodLevel;
    u64 contentHash64;
    std::vector<MaterialSlot> materials;
    std::vector<SubmeshRange> submeshes;
    std::vector<gpu::GpuClusterGroup> dagGroups;
    std::vector<gpu::GpuDagNode> dagNodes;
    DagTraversalData dagTraversal;
    std::vector<StreamingPageDesc> pageTable;
    std::vector<MeshletPageData> pages;
    SkeletalData skeletal;
    std::vector<MorphTargetData> morphTargets;
    RtMetadata rtMetadata;
    OmmData ommData;
    ProxyMeshData collisionProxy, visibilityProxy;
    std::vector<UserChunk> userChunks;

    cyskalyr::Vec3 decodePosition(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    void decodePositions(const MeshletPageData& page, std::span<cyskalyr::Vec3> out) const noexcept;
    cyskalyr::Vec3 decodeNormal(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    cyskalyr::Vec2 decodeUv0(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    const MeshletPageData* findResidentPage(u32 pageIndex) const noexcept;
    const UserChunk* findUserChunk(u32 fourCC) const noexcept;
    u64 totalResidentTriangles() const noexcept;
    u64 totalResidentMeshlets() const noexcept;
};

Result<FileHeaderInfo> inspectCyprismeHeader(ByteSpan bytes);
Result<CyprismeAsset> readCyprismeFromMemory(ByteSpan bytes, const ReadOptions& options = {});
Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath, const ReadOptions& options = {});
Result<MeshletPageData> readCyprismePageFromMemory(ByteSpan fileBytes, const CyprismeAsset& asset,
                                                   u32 pageIndex, bool skipShadingAttributes = false);
Result<MeshletPageData> readCyprismePageFromFile(std::string_view filePath, const CyprismeAsset& asset,
                                                 u32 pageIndex, bool skipShadingAttributes = false);
```

### D. Virtualized DAG Selection & Streaming (`<cyprisme/runtime/DagSelector.h>`, `<cyprisme/runtime/PageStreamer.h>`)

```cpp
float computeProjectedErrorPixels(const cyskalyr::Sphere& sphere, float geometricError,
                                  const DagViewParams& view) noexcept;
void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept;
// Groups the pages in memory let open (1 bit per group), for a selection on the GPU.
void computeOpenableGroups(const CyprismeAsset& asset, std::span<const u8> residentPageMask,
                           std::vector<u32>& outBits);

class PageStreamer {
public:
    explicit PageStreamer(const PageStreamerConfig& config = {}) noexcept;
    void configure(const CyprismeAsset& asset, const PageStreamerConfig& config);
    // DagSelectionScratch::requestedPages, ::usedPages and ::pagePriorities. A used page is only evicted
    // for one whose priority is kSwapMargin times larger; never without priorities.
    // StreamPlan::loadPriorities goes to PageLoadRequest::priority. A page is planned once: tell the
    // streamer what became of it (loaded, failed or cancelled).
    StreamPlan planFrame(const CyprismeAsset& asset, std::span<const u32> requestedPages,
                         std::span<const u32> usedPages, u64 frameIndex,
                         std::span<const float> pagePriorities = {});
    void markPageLoaded(u32 pageIndex, u64 byteSize, u64 frameIndex) noexcept;
    void markPageEvicted(u32 pageIndex) noexcept;
    // Called by AsyncPageLoader::applyCompletions: tried again after 32 frames, then 64... up to 4096.
    void markPageFailed(u32 pageIndex, const Status& status, u64 frameIndex);
    const std::vector<PageFailure>& failedPages() const noexcept; // for the host to report
    // For StreamPlan::pagesToCancel, once AsyncPageLoader::cancelPending(page) is true.
    void markPageLoadCancelled(u32 pageIndex) noexcept;
    bool isPageResident(u32 pageIndex) const noexcept;
    const std::vector<u8>& residencyMask() const noexcept;
    u64 residentBytes() const noexcept;
    u64 loadingBytes() const noexcept; // planned and not loaded yet: counts in the budget
    u64 budgetBytes() const noexcept;
    Status applyPlanFromMemory(ByteSpan fileBytes, CyprismeAsset& asset,
                               const StreamPlan& plan, u64 frameIndex,
                               bool skipShadingAttributes = false);
};
```

### D2. Dynamic Refit & Culling (`<cyprisme/runtime/DynamicRefit.h>`)

```cpp
void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const cyskalyr::Mat4> boneSkinMatrices,
                          std::span<cyskalyr::Vec3> outPositions) noexcept;
void applyPageMorphTargets(std::span<const MorphTargetData> morphTargets,
                           std::span<const float> weights, u32 pageIndex,
                           std::span<cyskalyr::Vec3> positions) noexcept;

// Refit on CySkalyr's boundsOfPointRanges (whole page in one call; same bits on every machine).
// Zero allocations once scratch.reserveForPage(meshletCount, meshletVertices.size()) holds the largest page.
void refitMeshletBounds(const MeshletPageData& page, std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs, DynamicRefitScratch& scratch,
                        bool recomputeNormalCones = false) noexcept;

void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const cyskalyr::Frustum& frustum,
                       const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask, CpuBackend backend = CpuBackend::automatic) noexcept;
std::size_t cullMeshletsBatchCompact(std::span<const gpu::GpuMeshletBounds> bounds,
                                     const cyskalyr::Frustum& frustum, const cyskalyr::Vec3& cameraLocalPos,
                                     bool enableConeCull, std::span<u32> outVisibleIndices,
                                     CpuBackend backend = CpuBackend::automatic) noexcept;
```

### E. API-Agnostic Ray Tracing Descriptors (`<cyprisme/rt/AccelerationDesc.h>`)

```cpp
struct BlasGeometrySlice {
    u32 materialIndex; SurfaceFlags surfaceFlags;
    u32 firstIndex, indexCount; cyskalyr::Aabb localAabb;
    bool isOpaque() const noexcept;
    bool isAlphaMasked() const noexcept;
    bool isDoubleSided() const noexcept;
};
struct BlasBuildDesc {
    u32 sourceLodLevel; bool allowUpdate; bool preferFastTrace; cyskalyr::Aabb localAabb;
    std::vector<cyskalyr::Vec3> positions;
    std::vector<cyskalyr::Vec2> uv0; // only with BlasBuildOptions::includeUv0
    std::vector<u32> indices;
    std::vector<BlasGeometrySlice> geometries;
};
struct ClusterGroupBlasDesc { /* groupIndex, pageIndex, firstMeshlet, meshletCount, totalVertices, totalTriangles, surfaceFlags, localAabb, boundingSphere */ };
struct ClusterAccelerationDesc { /* clusterId, pageIndex, localMeshletIndex, materialIndex, vertexOffset/Count, triangleOffset/Count, surfaceFlags, positionMode, boundingSphere, localAabb */ };
struct DynamicBlasRefitDesc { /* allowUpdate, hasSkinning, hasMorphTargets, totalDynamicVertices/Triangles, meshletCount, conservativeBindAabb */ };

Result<BlasBuildDesc> buildBlasBuildDesc(const CyprismeAsset& asset, u32 targetLodLevel = 0);
std::vector<ClusterGroupBlasDesc> buildClusterGroupBlasDescs(const CyprismeAsset& asset);
std::vector<ClusterAccelerationDesc> buildClusterAccelerationDescs(const CyprismeAsset& asset,
                                                                   u32 filterPageIndex = kInvalidId);
DynamicBlasRefitDesc buildDynamicBlasRefitDesc(const CyprismeAsset& asset) noexcept;
```

### F. Opacity Micromaps (`<cyprisme/rt/OpacityMicromap.h>`) & Async Page Loader (`<cyprisme/runtime/AsyncPageLoader.h>`) *(v0.2.0)*

```cpp
// OMM RT descriptor view (VK_EXT_opacity_micromap / DXR OMM compatible, zero GPU headers):
Result<OmmBuildDesc> buildOmmBuildDesc(const CyprismeAsset& asset);

// Pluggable async page I/O & decode worker (host executor since v0.7.0):
class IPageIoBackend {
    virtual u64 pagesBlobBaseOffset() const noexcept = 0;
    virtual Status readRange(u64 offset, std::size_t size, MutableByteSpan dst) const = 0;
};
// Built-ins: MemoryPageIoBackend::create(ByteSpan), FilePageIoBackend::create(string_view),
//            MappedFilePageIoBackend::create(string_view) [Win32 MapViewOfFile / POSIX mmap]
class IPageExecutor {                 // the host's task system (Cyngine's Tasks)
public:
    virtual ~IPageExecutor() = default;
    virtual void post(std::function<void()> work) = 0;
};
class AsyncPageLoader {
    void initialize(std::shared_ptr<const IPageIoBackend> backend, const CyprismeAsset& asset);
    void startWorker(IPageExecutor& executor);              // one runner at a time, no thread
    void startWorkers(IPageExecutor& executor, u32 count);  // at most `count` runners at once
    void startWorker();                                     // standalone: the loader's own thread
    void startWorkers(u32 count);                           // standalone: `count` own threads
    void stopWorker();  // waits for the runners handed over; pending requests stay queued
    bool enqueue(const PageLoadRequest& request);
    bool cancelPending(u32 pageIndex);
    bool pumpOne();
    void pollCompletions(std::vector<PageLoadCompletion>& outCompletions);
    u32 applyCompletions(PageStreamer& streamer, CyprismeAsset& asset, u64 frameIndex);
};
```

---

## 3. Key Public Signatures for `Cyphys` (Collision & Visibility Extraction)

### `<cyprisme/runtime/GeometryExtract.h>`

```cpp
enum class CollisionSourceMode : u8 { BaseLod0, DagErrorTarget, DagTriangleBudget, CookedCollisionProxy };
struct CollisionExtractOptions {
    CollisionSourceMode sourceMode = CollisionSourceMode::BaseLod0;
    float maxGeometricError = 5.0f;   // cm
    u32 maxTriangles = 4096u;
    bool weldClusterSeams = true;
    float weldEpsilon = 1e-2f;        // cm
    bool fallbackToBaseIfProxyMissing = true;
    bool computeWorldPositions = false;
    cyskalyr::DMat4 worldTransform = cyskalyr::DMat4::identity();
};
struct ExtractedGeometry {
    std::vector<cyskalyr::Vec3> positions;
    std::vector<cyskalyr::DVec3> worldPositions; // populated when computeWorldPositions == true
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    cyskalyr::Aabb localAabb;
};

enum class VisibilitySourceMode : u8 { ExactRenderLod0, DagLevel, VisibilityProxy };
struct VisibilityExtractOptions {
    VisibilitySourceMode sourceMode = VisibilitySourceMode::ExactRenderLod0;
    u32 dagLevel = 0;
    bool weldClusterSeams = true;
    float weldEpsilon = 1e-2f;        // cm
    bool fallbackToBaseIfProxyMissing = true;
    bool includeAlphaTestUvs = true;  // emits UV0 ONLY for SurfaceFlags::AlphaTested triangles
    bool includeFaceNormals = false;
};
struct ExtractedVisibilityGeometry {
    std::vector<cyskalyr::Vec3> positions;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    std::vector<AlphaTestTriangleUv> alphaTestTriangles;
    std::vector<cyskalyr::Vec3> faceNormals;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    cyskalyr::Aabb localAabb;
};

Result<ExtractedGeometry> extractCollisionSource(const CyprismeAsset& asset,
                                                 const CollisionExtractOptions& options = {});
Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(const CyprismeAsset& asset,
                                                              const VisibilityExtractOptions& options = {});

// Zero-copy triangle streaming visitor (feeds BVH/ConvexHull builders without intermediate copies):
template <typename Callback>
u64 visitTriangles(const CyprismeAsset& asset, const TriangleVisitOptions& options,
                   Callback&& callback);
```

### Dedicated-Server / Headless Physics Fast Path (`<cyprisme/runtime/Reader.h>`)

```cpp
// Load ONLY CollisionProxy, VisibilityProxy, and UserChunks (e.g. Cyphys blobs) with ZERO render page decode:
cyprisme::ReadOptions opts{};
opts.loadProxiesOnly = true;
opts.loadUserChunks = true;
auto asset = cyprisme::readCyprismeFromFile("asset.cyprisme", opts);
```
