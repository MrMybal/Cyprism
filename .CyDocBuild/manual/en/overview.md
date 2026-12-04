---
id: overview
title: Cyprisme
description: Prepare, stream and reuse 3D geometry with the C++20 library.
section: Manual
order: 0
revision: 10
next: quickstart
---

## What Cyprisme provides {#purpose}

Cyprisme 0.7.0 is an MIT-licensed C++20 geometry library for engine, renderer and
tool developers. Its offline cooker turns triangle meshes into compressed
`.cyprisme` assets. The runtime selects meshlet LODs, streams pages and extracts
geometry for rendering, collision and visibility consumers.

The library provides geometry and API-independent descriptors. Applications
create their own GPU resources, submit ray tracing builds and run physics.
Cyprisme does not implement a renderer or a physics solver. Its mathematics
come from CySkalyr, whose types (`cyskalyr::Vec3`, `Aabb`, `Sphere`, `Frustum`,
`DMat4`...) appear directly in the public API.

## Follow a workflow {#workflows}

- [Build and run the command line tool](doc:quickstart).
- [Link a CMake target into your application](doc:integration).
- [Cook meshes and batches](doc:cooking).
- [Load assets and stream the DAG](doc:streaming).
- [Extract geometry and prepare ray tracing](doc:geometry).
- [Check coordinates, precision and surface flags](doc:conventions).
- [Read the binary format](doc:binary-format).
- [Find public API entry points](doc:api).
- [Resolve common failures](doc:troubleshooting).
- [Capture debug timings](doc:tracing).
- [Read license terms](doc:licensing).

## Geometry pipeline {#pipeline}

```diagram
{"type":"flow","title":"Geometry pipeline","description":"Offline preparation produces compressed assets that the runtime supplies to engine consumers.","nodes":[{"id":"input","label":"RawMesh / glTF","x":0,"y":0},{"id":"cook","label":"Clean and cook","x":240,"y":0},{"id":"file","label":".cyprisme asset","x":480,"y":0},{"id":"runtime","label":"Stream and extract","x":720,"y":0}],"edges":[{"from":"input","to":"cook"},{"from":"cook","to":"file"},{"from":"file","to":"runtime"}]}
```

## Versions and scope {#versions}

The library version is **0.7.0**; files use format **2.0**, in Cyngine's frame
(+X forward, +Y right, +Z up, left-handed) and in centimetres. Files of format
1.x (metres, +Y up) are refused: cook them again from their source. The manual
uses **CyDoc 0.2.0** and can be read directly from `Documentation.html`,
including search and both languages.

Build from source with CMake and a C++20 compiler, against installed
**CySkalyr 0.11.1** and **CySokl 0.3.1** packages. Windows, Linux and Android ARM64
are built and tested; macOS has a CI definition but has not been built with
CySkalyr. These configurations do not provide a guarantee for every compiler,
CPU or device. See the [build requirements](doc:quickstart#requirements) and
[current limitations](doc:troubleshooting#limitations).
