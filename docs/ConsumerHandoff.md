# Cyprisme Consumer Handoff (`Cyveyl` & `Cyphys`)

Ready-to-consume CMake package reference for integrating **Cyprisme v0.3.0** (`.cyprisme` v1.2, backward-compatible with v1.1 and v1.0) into **Cyveyl** (Vulkan 1.3+ / Slang renderer) and **Cyphys** (3D physics & visibility traces).

---

## 1. Installed Package Location & CMake Integration

- **`CMAKE_PREFIX_PATH`**: the installation prefix chosen with `cmake --install ... --prefix <prefix>`, plus
  the prefixes of **CySkalyr 0.6** and **CySokl 0.2**: `CyprismeConfig.cmake` calls
  `find_dependency(CySkalyr 0.6)`. Use the flavour (static or shared) Cyprisme was built with.
- **MSVC configurations**: install `Release` (`Cyprisme*.lib`) and `Debug` (`Cyprisme*d.lib`) separately when consumers need both `/MD` and `/MDd`.

```cmake
# Configure consumer with:
#   cmake -S . -B build -DCMAKE_PREFIX_PATH="<prefix>;<CySkalyr prefix>;<CySokl prefix>"

find_package(Cyprisme CONFIG REQUIRED)

# Runtime-only consumers (Cyveyl runtime, Cyphys runtime, dedicated server):
target_link_libraries(MyRuntimeTarget PRIVATE Cyprisme::Runtime)

# Full authoring/cooking + glTF import consumers (tools, editor, offline cookers):
target_link_libraries(MyToolTarget PRIVATE Cyprisme::Cyprisme)
```

### Exported CMake Targets

| Target | Role | Links |
| --- | --- | --- |
| `Cyprisme::Runtime` | `.cyprisme` reader/decompression, LWC math, `DagSelector`, `PageStreamer`, SIMD `DynamicRefit`/culling, RT descriptors (`AccelerationDesc.h`), `GeometryExtract.h`. Zero cooking code, zero `cgltf`, zero GPU/physics headers. | Lightweight `meshoptimizer` codecs only |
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
(16-byte `BoundingSphere` = `float4`) verbatim, then record per view:

1. `cyprismeDagTraversalBegin` (1 group), then `cyprismeDagTraverseRoots` (`ceil(rootCount / 64)`);
2. for `pass = 0 .. maxLodLevel`: `cyprismeDagPrepareNextPass` (1 group) then
   `cyprismeDagTraverseGroups` as `DispatchIndirect(indirectArgs)`, with `parity = pass & 1`.

UAV barrier between dispatches. Outputs: `selected` (page, local meshlet, node, LOD) for the
per-meshlet frustum/cone pass (`isMeshletBoundsVisible`) and `requestedPages` (deduplicated by
`requestedPageBits`). `groupVisitStamp` is zero-initialized once; `frameStamp` must be non-zero
and change every traversal.

### GPU refit with normal cones (`CyprismeRefit.slang`)

`computeMeshletBoundsAndConeFromPositions` rebuilds the bounding sphere and the backface cone of
a deformed meshlet (same algorithm as the CPU `refitMeshletBounds(..., recomputeNormalCones =
true)`; `meshletTriangles` = the page's 8-bit indices packed 4 per `uint`). On the CPU the cone is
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
  - `struct alignas(16) GpuClusterGroup { Float4 boundingSphere; float groupError, parentError; uint32_t lodLevel, clusterStart, clusterCount, parentGroupIndex, pageIndex, flags; Float4 aabbMinPad; };` *(64 B)*. Since v1.2, `[clusterStart, clusterStart + clusterCount)` is the contiguous range of the group's child nodes in `dagNodes`; with `CyprismeAsset::dagTraversal` (per-node creating group, per-group subtree cull sphere) a GPU or CPU traversal can walk the DAG top-down (see `docs/BinaryFormat.md`, section 13).
  - `struct alignas(16) GpuDagNode { Float4 boundingSphere, parentBoundingSphere; float error, parentError; uint32_t childOffset, childCount, groupIndex, pageIndex, lodLevel, flags; };` *(64 B)*
- `<cyprisme/shared/GpuSkinning.h>`:
  - `struct alignas(16) GpuSkinWeights { uint32_t boneIndices01, boneIndices23, weights01, weights23; };` *(16 B)*
  - `struct alignas(16) GpuSkinWeights8 { GpuSkinWeights low4, high4; };` *(32 B)*
  - `struct alignas(16) GpuMeshletSkinInfo { uint32_t boneListOffset, boneCount, firstBoneIndex, lastBoneIndex; Float4 envelopeSphere; };` *(32 B)*

### B. Large World Coordinates (`<cyprisme/math/Lwc.h>`)

```cpp
struct WorldPos { double x, y, z; };
struct SectorCoord { int64_t sx, sy, sz; Vec3d local; };
inline constexpr double kDefaultSectorSizeMeters = 1'000'000.0;

Vec3 toCameraRelative(const WorldPos& objectPos, const WorldPos& cameraPos) noexcept;
Vec3 toCameraRelative(const SectorCoord& objectPos, const SectorCoord& cameraPos,
                      double sectorSize = kDefaultSectorSizeMeters) noexcept;
Vec3d sectorDelta(const SectorCoord& objectPos, const SectorCoord& referencePos,
                  double sectorSize = kDefaultSectorSizeMeters) noexcept;
SectorCoord normalizeSectorCoord(const SectorCoord& coord,
                                 double sectorSize = kDefaultSectorSizeMeters) noexcept;
SectorCoord worldPosToSector(const WorldPos& pos,
                             double sectorSize = kDefaultSectorSizeMeters) noexcept;
WorldPos sectorToWorldPos(const SectorCoord& coord,
                          double sectorSize = kDefaultSectorSizeMeters) noexcept;
```

### C. Asset Container & Reader (`<cyprisme/runtime/Asset.h>`, `<cyprisme/runtime/Reader.h>`)

```cpp
struct CyprismeAsset {
    u16 formatMajor, formatMinor;
    MeshFlags meshFlags;
    Aabb3f localAabb;
    BoundingSphere boundingSphere;
    QuantizationConfig quantization;
    u32 maxMeshletVertices, maxMeshletTriangles, maxLodLevel;
    u64 contentHash64;
    std::vector<MaterialSlot> materials;
    std::vector<SubmeshRange> submeshes;
    std::vector<gpu::GpuClusterGroup> dagGroups;
    std::vector<gpu::GpuDagNode> dagNodes;
    std::vector<StreamingPageDesc> pageTable;
    std::vector<MeshletPageData> pages;
    SkeletalData skeletal;
    std::vector<MorphTargetData> morphTargets;
    RtMetadata rtMetadata;
    ProxyMeshData collisionProxy, visibilityProxy;
    std::vector<UserChunk> userChunks;

    Vec3 decodePosition(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    Vec3 decodeNormal(const MeshletPageData& page, u32 vertexIndex) const noexcept;
    Vec2 decodeUv0(const MeshletPageData& page, u32 vertexIndex) const noexcept;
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
float computeProjectedErrorPixels(const BoundingSphere& sphere, float geometricError,
                                  const DagViewParams& view) noexcept;
void selectDagCut(const CyprismeAsset& asset, const DagViewParams& view,
                  DagSelectionScratch& scratch) noexcept;

class PageStreamer {
public:
    explicit PageStreamer(const PageStreamerConfig& config = {}) noexcept;
    void configure(const CyprismeAsset& asset, const PageStreamerConfig& config);
    StreamPlan planFrame(const CyprismeAsset& asset,
                         const std::vector<u32>& requestedPages, u64 frameIndex);
    void markPageLoaded(u32 pageIndex, u64 byteSize, u64 frameIndex) noexcept;
    void markPageEvicted(u32 pageIndex) noexcept;
    bool isPageResident(u32 pageIndex) const noexcept;
    const std::vector<u8>& residencyMask() const noexcept;
    u64 residentBytes() const noexcept;
    u64 budgetBytes() const noexcept;
    Status applyPlanFromMemory(ByteSpan fileBytes, CyprismeAsset& asset,
                               const StreamPlan& plan, u64 frameIndex,
                               bool skipShadingAttributes = false);
};
```

### E. API-Agnostic Ray Tracing Descriptors (`<cyprisme/rt/AccelerationDesc.h>`)

```cpp
struct BlasGeometrySlice {
    u32 materialIndex; SurfaceFlags surfaceFlags;
    u32 firstIndex, indexCount; Aabb3f localAabb;
    bool isOpaque() const noexcept;
    bool isAlphaMasked() const noexcept;
    bool isDoubleSided() const noexcept;
};
struct BlasBuildDesc {
    u32 sourceLodLevel; bool allowUpdate; bool preferFastTrace; Aabb3f localAabb;
    std::vector<Vec3> positions; std::vector<u32> indices;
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

// Pluggable async page I/O & decode worker:
class IPageIoBackend {
    virtual u64 pagesBlobBaseOffset() const noexcept = 0;
    virtual Status readRange(u64 offset, std::size_t size, MutableByteSpan dst) const = 0;
};
// Built-ins: MemoryPageIoBackend::create(ByteSpan), FilePageIoBackend::create(string_view),
//            MappedFilePageIoBackend::create(string_view) [Win32 MapViewOfFile / POSIX mmap]
class AsyncPageLoader {
    void initialize(std::shared_ptr<const IPageIoBackend> backend, const CyprismeAsset& asset);
    void startWorker();
    void stopWorker();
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
    float maxGeometricError = 0.05f;
    u32 maxTriangles = 4096u;
    bool weldClusterSeams = true;
    float weldEpsilon = 1e-4f;
    bool fallbackToBaseIfProxyMissing = true;
    bool computeWorldPositions = false;
    Mat4d worldTransform = Mat4d::identity();
};
struct ExtractedGeometry {
    std::vector<Vec3> positions;
    std::vector<WorldPos> worldPositions; // populated when computeWorldPositions == true
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    Aabb3f localAabb;
};

enum class VisibilitySourceMode : u8 { ExactRenderLod0, DagLevel, VisibilityProxy };
struct VisibilityExtractOptions {
    VisibilitySourceMode sourceMode = VisibilitySourceMode::ExactRenderLod0;
    u32 dagLevel = 0;
    bool weldClusterSeams = true;
    float weldEpsilon = 1e-4f;
    bool fallbackToBaseIfProxyMissing = true;
    bool includeAlphaTestUvs = true;  // emits UV0 ONLY for SurfaceFlags::AlphaTested triangles
    bool includeFaceNormals = false;
};
struct ExtractedVisibilityGeometry {
    std::vector<Vec3> positions;
    std::vector<u32> indices;
    std::vector<u16> triangleMaterialIds;
    std::vector<SurfaceFlags> triangleFlags;
    std::vector<AlphaTestTriangleUv> alphaTestTriangles;
    std::vector<Vec3> faceNormals;
    std::vector<ExtractedSubmeshRange> submeshRanges;
    Aabb3f localAabb;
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
