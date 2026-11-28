---
id: api
title: Public API map
description: Find headers, signatures, return values and ownership rules.
section: Reference
parent: overview
order: 80
revision: 1
kind: api
---

## Cooking and serialization {#cooking}

All symbols below are in `namespace cyprisme`. Link `Cyprisme::Cook` for cooking
and writing; public input/output types are declared in the corresponding headers.

```cpp
// <cyprisme/cook/Cooker.h>
Result<CookedResult> cookMesh(const RawMesh& input,
                              const CookSettings& settings = {});
// <cyprisme/cook/BatchCooker.h>
std::vector<BatchCookItemResult> cookMeshBatch(
    std::span<const RawMesh> inputs, const CookSettings& settings = {},
    const BatchCookOptions& batchOptions = {});
// <cyprisme/cook/Writer.h>
Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                            const WriteOptions& options = {});
Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                          const WriteOptions& options = {});
```

`cookMesh` returns the asset and cleaning statistics. Batch items retain their
input index and independent status. Writers serialize the supplied asset to
owned bytes or a file. See [the cooking guide](doc:cooking).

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
See [geometry consumers](doc:geometry) for ray tracing and dynamic refit headers.

## Results and failures {#errors}

`Status` contains a `StatusCode` and a message. `Result<T>` holds a value or an
error; check its boolean conversion before accessing `value()`. `takeValue()`
moves a successful value. `statusCodeName` provides a printable code name.
Common failures include `InvalidArgument`, `EmptyInput`, `IoError`,
`CorruptData`, `ChecksumMismatch` and `UnsupportedVersion`.

This map covers common entry points. Installed headers are the reference for
complete public declarations and default arguments.
