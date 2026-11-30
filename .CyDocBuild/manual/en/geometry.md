---
id: geometry
title: Geometry extraction and ray tracing
description: Supply collision, visibility and ray tracing consumers without coupling their APIs.
section: Manual
parent: overview
order: 50
revision: 2
---

## Extract collision geometry {#collision}

Include `<cyprisme/runtime/GeometryExtract.h>` and call
`extractCollisionSource(asset, options)`. The default is base LOD0 geometry;
`CollisionSourceMode` also selects a DAG error target, triangle budget or cooked
collision proxy. Options control seam welding, proxy fallback and optional
f64 world positions (`cyskalyr::DVec3`) through a `cyskalyr::DMat4` transform.
Lengths in the options (geometric error, weld epsilon) are in centimetres.

The result contains positions, indices, triangle materials, surface flags and
submesh ranges. Supply it to the host's collision mesh/BVH builder. No physics
simulation or convex-hull cooking happens inside Cyprisme.

## Extract visibility geometry {#visibility}

`extractVisibilityGeometry` selects exact rendering LOD0, a DAG level or a
visibility proxy. UV0 is emitted selectively for alpha-tested triangles when
requested. The consumer evaluates opacity and performs the actual visibility
query. Use the material IDs and flags to distinguish opaque and masked surfaces.

`visitTriangles(asset, options, callback)` visits triangles without assembling
an intermediate extracted mesh. See the complete consumer example in
`examples/ExtractForCollisionAndVisibility.cpp`.

## Prepare ray tracing descriptors {#ray-tracing}

`<cyprisme/rt/AccelerationDesc.h>` exposes `buildBlasBuildDesc`,
`buildClusterGroupBlasDescs`, `buildClusterAccelerationDescs` and
`buildDynamicBlasRefitDesc`. They describe geometry and update requirements;
the consuming renderer translates them to its graphics API and builds GPU
acceleration structures.

`<cyprisme/cook/OmmBuilder.h>` builds opacity micromaps from cleaned geometry
and material alpha texture views. `<cyprisme/rt/OpacityMicromap.h>` exposes
`buildOmmBuildDesc` for assets containing the optional OMM section. Keep alpha
texture storage alive during cooking. API support and GPU upload remain host
responsibilities.

## Refit animated bounds {#dynamic}

Use the skeletal cooker for bone influences and conservative envelopes, then
the runtime's `refitMeshletBounds` and `cullMeshletsBatch` for changed geometry.
The refit runs on CySkalyr's batch kernel, one call per page, with the same
results on every machine; call it without a `CpuBackend` (the former overload
is deprecated and goes in 0.5.0). Reserve the scratch once with
`DynamicRefitScratch::reserveForPage` for the largest page to avoid allocations.
`examples/SkeletalBoundsRefit.cpp` demonstrates CPU-side bounds refit. Reference
Slang shaders cover culling, skinning and refit; the renderer integrates their
dispatch and resource bindings.
