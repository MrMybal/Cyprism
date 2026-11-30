---
id: cooking
title: Cook meshes and batches
description: Turn RawMesh inputs into deterministic compressed assets.
section: Manual
parent: overview
order: 30
revision: 2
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
output within the supported deterministic pipeline.

## Configure output {#settings}

`CookSettings` controls mesh cleaning, meshlet limits, position quantization,
dynamic positions and page size. The target page size defaults to 128 KiB.
`buildClusterDag`, `buildCollisionProxy` and `buildVisibilityProxy` default to
false; enable them for the corresponding workflows. Ray tracing metadata is
enabled by default. Skeletal cooking and opacity micromaps have dedicated
public builders; the CLI does not expose every builder setting.

## Process independent assets {#batches}

Include `<cyprisme/cook/BatchCooker.h>` and call `cookMeshBatch(inputs,
settings, batchOptions)`. `BatchCookOptions::workerThreads` is 0 for automatic
selection or 1 for serial execution. Returned results retain input order;
check each item's `status` before using its `cooked` field. Thread count does
not change the intended serialized output.

For a complete procedural mesh example, see `examples/CookAndInspect.cpp` in
the source repository. Continue with [loading and streaming](doc:streaming).
