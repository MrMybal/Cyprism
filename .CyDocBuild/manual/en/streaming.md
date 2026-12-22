---
id: streaming
title: Load assets and stream pages
description: Select resident geometry and integrate asynchronous page loading.
section: Manual
parent: overview
order: 40
revision: 4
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
proxies and selected metadata. `readCyprismeFromFile` then reads only the
sections and the pages asked for: the pages are verified with their own hash, not
the whole file. `inspectCyprismeHeader` reads header/directory
information from memory without decoding the geometry.

## Select and schedule {#selection}

`selectDagCut` in `<cyprisme/runtime/DagSelector.h>` selects a cut using view
parameters, projected error and current residency. `DagViewParams::cameraLocalPos`
is the camera in the mesh's local space, in centimetres: compute it from f64
world positions with `cyskalyr::toCameraRelative`. Keep reusable
`DagSelectionScratch` storage rather than allocating it every frame.

Where a page is missing, the coarser clusters it refines are drawn in its place:
with root page 0 alone, which remains pinned, the whole surface is on screen. The
selection fills three lists for `PageStreamer::planFrame`, which produces a
load/eviction plan under the memory budget:

- `requestedPages`: needed and missing;
- `usedPages`: needed and in memory, not to be evicted;
- `pagePriorities`: the error, in pixels, that stays on screen without each page.
  With it, the largest errors load first, and a view that needs more than the
  budget keeps what matters most.

For synchronous in-memory loading, `PageStreamer::applyPlanFromMemory` applies
a plan. The source example `examples/StreamingDagSimulation.cpp` demonstrates
selection and page residency over successive camera positions.

## Load asynchronously {#async}

1. Create a `MemoryPageIoBackend`, `FilePageIoBackend` or `MappedFilePageIoBackend`.
2. Call `AsyncPageLoader::initialize(backend, asset)` with the asset metadata.
3. Hand the decoding to the host's `IPageExecutor` with `startWorker(executor)` or
   `startWorkers(executor, n)`, start the loader's own threads with `startWorker()` or
   `startWorkers(n)`, or call `pumpOne()` for synchronous progress.
4. Enqueue a `PageLoadRequest` for each page of `StreamPlan::pagesToLoad`, with its
   `loadPriorities` value. Higher priorities run first. Each page is planned once and
   counts in the budget from then on.
5. Call `applyCompletions(streamer, asset, frameIndex)` on the application side.
6. Handle planned evictions in the application's residency/asset storage and stop the worker before teardown.

With an executor the loader owns no thread: `post` receives at most `n`
runners at once; each decodes a page, then hands itself over again while
requests are pending. `stopWorker()` waits for the runners already handed over
and for the loader's own threads. Pending requests stay queued: `pumpOne()` or
a new start takes them.

Pending and in-flight requests are deduplicated. `cancelPending` can remove
requests that have not started. Use `pollCompletions` instead when the host
needs to handle each completion status itself: it then calls `markPageLoaded` or
`markPageFailed` on the streamer. `StreamPlan::pagesToCancel` lists the pages on
their way that the view no longer needs; call `markPageLoadCancelled` for those
that `cancelPending` removed.

A page that cannot be read is tried again after 32 frames, then 64, up to 4096.
`PageStreamer::failedPages()` gives the page, the reason and the number of attempts,
for the host to report.

## Own the data correctly {#ownership}

The memory backend borrows the source bytes: keep them alive for all reads.
The mapped-file backend owns an OS mapping and supplies read-only ranges from
that mapping; decoding still creates page data. Custom `IPageIoBackend`
implementations must make `readRange` thread-safe when using the worker.
Keep asset mutation and rendering synchronized in the host application.
