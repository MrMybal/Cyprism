---
id: integration
title: Integrate with CMake
description: Choose targets and install a relocatable package for another application.
section: Manual
parent: overview
order: 20
revision: 11
---

## Choose a target {#targets}

| Target | Purpose |
| --- | --- |
| `Cyprisme::Runtime` | Reading, decompression, DAG selection, page streaming, bounds, extraction and ray tracing descriptors; links CySkalyr publicly. |
| `Cyprisme::Cook` | Offline cleaning, meshlet/DAG construction, proxies and writing; links Runtime. |
| `Cyprisme::Gltf` | Optional glTF/GLB import and debug export; links Cook. |
| `Cyprisme::Cyprisme` | Umbrella interface combining Runtime, Cook and Gltf when enabled. |

Runtime uses CySkalyr and the lightweight meshoptimizer codec subset, and does
not link cooking algorithms or cgltf. CySkalyr is a public dependency: its
headers and types are part of Cyprisme's API. Select it for a runtime renderer, physics consumer
or server. All targets require C++20.

## Embed the source {#source}

```cmake
add_subdirectory(external/Cyprism)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

Include public headers through `cyprisme/`, for example
`#include <cyprisme/runtime/Reader.h>`. Link the umbrella target when using
`<cyprisme/Cyprisme.h>` with the optional importer.

## Install and consume a package {#package}

After building, choose an installation prefix:

```sh
cmake --install build/default --config Release --prefix build/install
```

Configure the consumer with `CMAKE_PREFIX_PATH` set to the absolute
installation prefixes of Cyprisme, CySkalyr 0.12.1 and CySokl 0.4.0, in the flavour
(static or shared) Cyprisme was built with, then:

```cmake
find_package(Cyprisme 0.8 CONFIG REQUIRED COMPONENTS Runtime)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

The package exports `Cyprisme_INCLUDE_DIR`, `Cyprisme_SHARED_HEADERS_DIR` and
`Cyprisme_SHADERS_DIR`. The installed shaders are under the latter's
`cyprisme/` subdirectory. On MSVC, install Debug separately if the consumer uses
`/MDd`; its libraries carry a `d` suffix.

The installation also copies the generated manual to
`share/Cyprisme/Documentation/` under the default data directory. Distribute
this complete folder to retain local reading.

## Configure features {#features}

| CMake option | Default | Effect |
| --- | --- | --- |
| `CYPRISME_TRACE` | OFF | [CyInsightLib instrumentation](doc:tracing); one shared runtime when ON. |
| `CYPRISME_BUILD_GLTF` | ON | Importer and GLB exporter. |
| `CYPRISME_BUILD_CLI` | ON | Command line executable. |
| `CYPRISME_BUILD_TESTS` | OFF | Contract and regression executables. |
| `CYPRISME_BUILD_EXAMPLES` | OFF | Four integration examples. |
| `CYPRISME_BUILD_MEASUREMENTS` | OFF | Procedural benchmark executable. |
| `CYPRISME_CYSKALYR_SHARED` | OFF | Link the shared CySkalyr and CySokl instead of the static ones. |
| `CYPRISME_CYSKALYR_PREFIX` | empty | One install prefix holding both CySkalyr and CySokl. |
| `CYPRISME_ENABLE_SIMD` | ON | Architecture-specific culling kernels and runtime dispatch. |
| `CYPRISME_ENABLE_AVX512` | ON | Optional x64 AVX-512 kernels. |
| `CYPRISME_ENABLE_SVE` | ON | Optional ARM64 Linux/Android SVE kernels. |
| `CYPRISME_SANITIZE_ADDRESS` | OFF | Address sanitizer; also UBSan on GCC/Clang. |

GPU API integration and Slang compilation remain the consumer's responsibility.
The library supplies shared layouts and reference compute shaders, without
linking a graphics API.
