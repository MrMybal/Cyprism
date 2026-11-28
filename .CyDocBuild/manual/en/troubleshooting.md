---
id: troubleshooting
title: Troubleshooting and limitations
description: Diagnose build, loading, streaming and integration failures.
section: Manual
parent: overview
order: 90
revision: 1
---

## Build or package cannot be found {#build}

If a helper reports that CMake is missing, install CMake 3.24+ and add its bin
directory to `PATH`. The Windows helper also checks standard Visual Studio
2022 and CMake installation locations. For Ninja presets, make Ninja available.

If `find_package` cannot locate Cyprisme, first run `cmake --install`, then set
the consumer's `CMAKE_PREFIX_PATH` to that installation prefix. Match Debug and
Release runtime libraries on MSVC. See [package integration](doc:integration#package).

## Cooking or loading fails {#files}

Check the `StatusCode` and message before accessing the result. For `IoError`,
verify file paths, permissions and external glTF buffers. For `EmptyInput`,
check that the source contains usable triangles. For `ChecksumMismatch` or
`CorruptData`, regenerate or recopy the asset and run `cyprisme_cli validate`.
An unsupported major format version needs a compatible reader.

If CLI cooking reports that glTF is disabled, rebuild with
`CYPRISME_BUILD_GLTF=ON`. Debug GLB export needs the same option; OBJ export is
available without it.

## Detail never arrives {#streaming}

Check that cooking enabled the DAG, that page 0 is resident and that the page
budget allows refinement. Enqueue missing pages, advance the worker or
`pumpOne()`, and apply successful completions. Keep borrowed input bytes alive
and synchronize asset mutation. Inspect completion statuses when pages still
fail to load.

## Collision or visibility surfaces are missing {#surfaces}

Inspect material flags. Collision needs `BlocksCollision` without `RenderOnly`;
visibility needs `BlocksVisibility`. If a proxy was not cooked, enable the
appropriate fallback or build it explicitly. Request alpha-test UVs when the
consumer must evaluate masked surfaces.

## Current scope and limitations {#limitations}

- GPU resources, graphics API submissions and physics simulation belong to the host.
- Reference shaders require a compatible Slang toolchain and renderer integration.
- ARM64EC is explicitly unsupported. Optional SVE depends on a suitable ARM64 toolchain and OS.
- CI definitions and Android helpers do not establish compatibility with every target device.
- Quantization and float camera-relative offsets have finite precision; select settings for the asset scale.

Report a reproducible problem in the
[issue tracker](https://github.com/MrMybal/Cyprism/issues), including the version,
compiler, target architecture, settings and a small non-private input.
