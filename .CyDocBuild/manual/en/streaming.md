---
id: streaming
title: Load assets and stream pages
description: Select resident geometry and integrate asynchronous page loading.
section: Manual
parent: overview
order: 40
revision: 2
---

## Read an asset {#read}

```cpp
#include <cyprisme/runtime/Reader.h>

auto loaded = cyprisme::readCyprismeFromFile("model.cyprisme");
if (!loaded) {
    // Inspect loaded.status().message before returning to the caller.
    return 1;
}
auto& asset = loaded.value();
```

The default read verifies the content hash and loads all pages. Use
`ReadOptions::loadRootPageOnly = true` for streaming, `skipShadingAttributes`
for position-only geometry, or `loadProxiesOnly` for a server that needs only
proxies and selected metadata. `inspectCyprismeHeader` reads header/directory
information from memory without decoding the geometry.

## Select and schedule {#selection}

`selectDagCut` in `<cyprisme/runtime/DagSelector.h>` selects a cut using view
parameters, projected error and current residency. `DagViewParams::cameraLocalPos`
is the camera in the mesh's local space, in centimetres: compute it from f64
world positions with `cyskalyr::toCameraRelative`. Keep reusable
`DagSelectionScratch` storage rather than allocating it every frame.
`PageStreamer::planFrame` produces a load/eviction plan for requested pages
under the memory budget. Root page 0 remains pinned.

For synchronous in-memory loading, `PageStreamer::applyPlanFromMemory` applies
a plan. The source example `examples/StreamingDagSimulation.cpp` demonstrates
selection and page residency over successive camera positions.

## Load asynchronously {#async}

1. Create a `MemoryPageIoBackend`, `FilePageIoBackend` or `MappedFilePageIoBackend`.
2. Call `AsyncPageLoader::initialize(backend, asset)` with the asset metadata.
3. Start its worker with `startWorker()`, or call `pumpOne()` for synchronous progress.
4. Enqueue `PageLoadRequest` values for requested page IDs. Higher priorities run first.
5. Call `applyCompletions(streamer, asset, frameIndex)` on the application side.
6. Handle planned evictions in the application's residency/asset storage and stop the worker before teardown.

Pending and in-flight requests are deduplicated. `cancelPending` can remove
requests that have not started. Use `pollCompletions` instead when the host
needs to handle each completion status itself.

## Own the data correctly {#ownership}

The memory backend borrows the source bytes: keep them alive for all reads.
The mapped-file backend owns an OS mapping and supplies read-only ranges from
that mapping; decoding still creates page data. Custom `IPageIoBackend`
implementations must make `readRange` thread-safe when using the worker.
Keep asset mutation and rendering synchronized in the host application.
