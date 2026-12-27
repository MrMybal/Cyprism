---
id: cooking
title: Cook meshes and batches
description: Turn RawMesh inputs into deterministic compressed assets.
section: Manual
parent: overview
order: 30
revision: 5
---

## Prepare input {#input}

Use `RawMesh` from `<cyprisme/cook/MeshCleaner.h>` or import glTF through
`<cyprisme/io/GltfImporter.h>`. Provide triangle indices and mesh-local
positions in Cyngine's frame and in centimetres; the glTF importer converts
from glTF's frame for you. Front faces satisfy: `cross(b - a, c - a)` points
out of the surface. Preserve material assignments and surface flags when preparing
collision or visibility geometry.

The cooker cleans invalid and degenerate input, builds meshlets and optionally
builds a cluster DAG, proxies and ray tracing metadata. Position quantization
defaults to UNORM16; choose UNORM21 for greater precision or Float32 when needed.

A mesh without normals gets some: an edge sharper than
`CleanSettings::normalCreaseAngleRadians` (60 degrees by default) stays sharp, and
its vertices are split. Pi keeps every edge smooth.

## Import shared glTF meshes {#instances}

If 500 nodes place the same tree, set `GltfImportOptions::eachMeshOnce = true`
and read the node transforms in your application. The importer returns one
entry in `meshes` per mesh in file order, including unreferenced meshes.
Coordinates still use Cyngine’s frame and centimetres. No node transform or
skeleton is applied. With `mergeMeshes` enabled, `mergedMesh` combines these
local meshes once each.

Keep the default `eachMeshOnce = false` for node-based import or skinning.

## Cook and write {#write}

This example creates one triangle and writes it to disk:

```cpp
#include <cyprisme/cook/Cooker.h>
#include <cyprisme/cook/Writer.h>

int main() {
    cyprisme::RawMesh raw{};
    raw.positions = {{0, 0, 0}, {100, 0, 0}, {0, 100, 0}}; // cm, facing +Z
    raw.indices = {0, 1, 2};
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    auto cooked = cyprisme::cookMesh(raw, settings);
    if (!cooked) return 1;
    auto status = cyprisme::writeCyprismeToFile(cooked.value().asset, "triangle.cyprisme");
    return status ? 0 : 2;
}
```

Link `Cyprisme::Cook`. Check every `Result<T>` before calling `value()`; inspect
`status().message` and `code()` on failure. Use `writeCyprismeToMemory` when a
consumer owns storage. Identical input and settings produce identical serialized
output within the supported deterministic pipeline. A file is replaced whole: when
the writing fails or is stopped, the previous one stays. An asset read in part is
refused, for its file would lose the rest.

## Configure output {#settings}

`CookSettings` controls mesh cleaning, meshlet limits, position quantization,
dynamic positions and page size. The target page size defaults to 128 KiB.
`buildClusterDag`, `buildCollisionProxy` and `buildVisibilityProxy` default to
false; enable them for the corresponding workflows. Ray tracing metadata is
enabled by default. Skeletal cooking and opacity micromaps have dedicated
public builders; the CLI does not expose every builder setting.

## Simplify dense proxies {#proxies}

For a collision proxy, enable `buildCollisionProxy` and set
`collisionProxyTargetRatio` in `CookSettings`. For visibility, use
`buildVisibilityProxy` and `visibilityProxyTargetRatio`. A ratio of `0.001`
targets 1,000 triangles per million eligible triangles.

The builder clamps the ratio to `[0.00001, 1]`. It may retain more triangles
to respect `collisionProxyTargetError` or `visibilityProxyTargetError`, both
relative to mesh size. Rebuild proxies previously requested below `0.05`
to benefit from the lower limit.

## Process independent assets {#batches}

Include `<cyprisme/cook/BatchCooker.h>` and call `cookMeshBatch(inputs,
settings, batchOptions)`. `BatchCookOptions::workerThreads` is 0 for automatic
selection or 1 for serial execution. Returned results retain input order;
check each item's `status` before using its `cooked` field. Thread count does
not change the intended serialized output.

## Run on the host's task system {#jobs}

The parallel loops of a cook (cleaning, clusterization, DAG levels, page
encoding, proxies) run on an `ICookJobs` from `<cyprisme/cook/CookJobs.h>`.
An engine with its own task system implements it and sets `CookSettings::jobs`
(and `WriteOptions::jobs` for the writer; a batch passes the settings' jobs to
every item): Cyprisme then creates no thread. `laneCount()` says how many
slots are worth asking for; `run(slots, body)` calls `body(slot)` once per slot
and returns when all are done. `run` is also called from inside a body (the
proxies are built next to the meshlets, a batch runs each mesh's loops inside
its own), so an implementation must make progress then, for example by
letting the calling thread take slots itself.

Without jobs, a cook or a batch creates one `CookThreadPool` for its duration.
Keep a `CookThreadPool` alive and pass it as `jobs` to reuse its threads across
cooks. `workerThreadCount` caps the slots of each loop (0: every lane). The
cooked bytes are the same with and without jobs, whatever the lane count.

For a complete procedural mesh example, see `examples/CookAndInspect.cpp` in
the source repository. Continue with [loading and streaming](doc:streaming).
