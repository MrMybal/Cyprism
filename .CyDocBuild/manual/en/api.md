---
id: api
title: Public API map
description: Find headers, signatures, return values and ownership rules.
section: Reference
parent: overview
order: 80
revision: 4
kind: api
---

## Cooking and serialization {#cooking}

All symbols below are in `namespace cyprisme`. Vectors, matrices and bounds are
CySkalyr's types (`cyskalyr::Vec3`, `Mat4`, `DMat4`, `DVec3`, `Aabb`, `Sphere`,
`Frustum`, `NormalCone`), used without aliases. Link `Cyprisme::Cook` for
cooking and writing; public input/output types are declared in the
corresponding headers.

```cpp
// <cyprisme/cook/Cooker.h>
Result<CookedResult> cookMesh(const RawMesh& input,
                              const CookSettings& settings = {});
// <cyprisme/cook/BatchCooker.h>
std::vector<BatchCookItemResult> cookMeshBatch(
    std::span<const RawMesh> inputs, const CookSettings& settings = {},
    const BatchCookOptions& batchOptions = {});
// <cyprisme/cook/CookJobs.h>: the host's task system (CookSettings::jobs)
class ICookJobs {
public:
    virtual u32 laneCount() const noexcept = 0;
    virtual void run(u32 slots, const std::function<void(u32 slot)>& body) = 0;
};
class CookThreadPool final : public ICookJobs { explicit CookThreadPool(u32 lanes = 0); };
// <cyprisme/cook/Writer.h>
Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                            const WriteOptions& options = {});
Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                          const WriteOptions& options = {});
```

`cookMesh` returns the asset and cleaning statistics. Batch items retain their
input index and independent status. Writers serialize the supplied asset to
owned bytes or a file. A cook given an `ICookJobs` creates no thread; see
[the host's task system](doc:cooking#jobs) and [the cooking guide](doc:cooking).

## Reading {#reading}

Link `Cyprisme::Runtime` and include `<cyprisme/runtime/Reader.h>`:

```cpp
Result<FileHeaderInfo> inspectCyprismeHeader(ByteSpan bytes);
Result<CyprismeAsset> readCyprismeFromMemory(ByteSpan bytes,
                                           const ReadOptions& options = {});
Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath,
                                         const ReadOptions& options = {});
```

The memory/file readers return an owned asset containing the requested sections
and decoded pages. Header inspection returns directory metadata. The async
memory I/O backend instead borrows its input bytes; see
[streaming ownership](doc:streaming#ownership).

A file name is UTF-8 on every platform, Windows included, for the readers, the writers,
the page backends and the glTF debug exporter.

## Extraction {#extraction}

Include `<cyprisme/runtime/GeometryExtract.h>`:

```cpp
Result<ExtractedGeometry> extractCollisionSource(
    const CyprismeAsset& asset, const CollisionExtractOptions& options = {});
Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(
    const CyprismeAsset& asset, const VisibilityExtractOptions& options = {});
```

Options choose source geometry, filtering and welding. Results own their
extracted arrays. `visitTriangles` provides a callback-based alternative.
See [geometry consumers](doc:geometry) for ray tracing headers.

## Dynamic refit and culling {#dynamic}

Include `<cyprisme/runtime/DynamicRefit.h>`:

```cpp
void refitMeshletBounds(const MeshletPageData& page,
                        std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs,
                        DynamicRefitScratch& scratch,
                        bool recomputeNormalCones = false) noexcept;
void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds,
                       const cyskalyr::Frustum& frustum,
                       const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask,
                       CpuBackend backend = CpuBackend::automatic) noexcept;
```

`refitMeshletBounds` takes no `CpuBackend` since 0.5.0: CySkalyr chooses the
instruction set. `cullMeshletsBatchCompact` writes the indices
of the visible meshlets instead of a mask.

## Results and failures {#errors}

`Status` contains a `StatusCode` and a message. `Result<T>` holds a value or an
error; check its boolean conversion before accessing `value()`. `takeValue()`
moves a successful value. `statusCodeName` provides a printable code name.
Common failures include `InvalidArgument`, `EmptyInput`, `IoError`,
`CorruptData`, `ChecksumMismatch` and `UnsupportedVersion` (a file of format
1.x, to be cooked again).

A damaged or hostile file ends in `CorruptData`, even with the content hash not checked:
no count read from a file sizes anything before it is compared with the bytes left in its
section, a page cannot claim more vertices than its meshlets address (256 each), and every
meshlet vertex reference and triangle corner is checked after a page is decoded.

This map covers common entry points. Installed headers are the reference for
complete public declarations and default arguments.
