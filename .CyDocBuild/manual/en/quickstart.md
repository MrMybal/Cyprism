---
id: quickstart
title: Build and first asset
description: Compile the library and convert a glTF mesh with the CLI.
section: Manual
parent: overview
order: 10
revision: 8
previous: overview
next: integration
---

## Requirements {#requirements}

- CMake 3.24 or later and a compiler with C++20 support.
- Python 3 for the build helpers. Windows presets target Visual Studio 2022 x64.
- Ninja for the `portable` presets, or a platform-appropriate CMake generator.
- **CySkalyr 0.12.0** and **CySokl 0.3.1**, installed as CMake packages. Without
  `CMAKE_PREFIX_PATH`, the build looks in the install prefixes of sibling
  `CySkalyr/` and `CySokl/` checkouts (`build/install`, `build/install-linux`,
  or their `-shared` variants with `CYPRISME_CYSKALYR_SHARED=ON`).

meshoptimizer and cgltf are vendored in `third_party/`. The tracing SDK is
located or fetched during configuration; see [tracing requirements](doc:tracing#enable). On MSVC, Debug and AddressSanitizer
builds need Debug or ASan variants of CySkalyr and CySokl: the helper scripts
build them into `build/deps/` with `scripts/build_deps.py`. Node.js is not
required to use the library or read this manual. ARM64EC is rejected by the
build configuration.

## Compile from source {#build}

```sh
git clone https://github.com/MrMybal/Cyprism.git
cd Cyprism
python scripts/build.py --tests --examples
```

The helper uses `build/default`. With the Visual Studio generator, executables
are under `build/default/Release/`; single-configuration generators place them
directly under `build/default/`.

For explicit Windows presets:

```sh
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --test-dir build/windows-x64-tests -C Release --output-on-failure
```

## Convert a mesh {#convert}

Use a glTF 2.0 or GLB file whose external buffers are available. The importer
converts it once from glTF's frame (metres, +Y up) to Cyngine's (centimetres,
+Z up). The following commands assume the CLI directory is on `PATH`;
otherwise use its full path.

```sh
cyprisme_cli cook model.glb model.cyprisme --dag --proxies --quant 16
cyprisme_cli inspect model.cyprisme
cyprisme_cli validate model.cyprisme
cyprisme_cli dump-debug model.cyprisme meshlets.glb --mode meshlets
```

Cooking reports meshlet, triangle and page counts. Inspection displays format
version, bounds, materials and DAG information. Validation prints `VALID` when
the content hash and decoded geometry pass its checks. The debug GLB is
converted back to glTF's frame: open it in a compatible viewer to examine the
colorized geometry.

## Choose command options {#options}

| Option | Meaning |
| --- | --- |
| `--max-verts N` | Maximum vertices per meshlet; default 64. |
| `--max-tris N` | Maximum triangles per meshlet; default 64. |
| `--quant 16\|21\|32` | UNORM16, UNORM21 or float positions; default 16. |
| `--dag` | Build the virtualized cluster DAG. |
| `--proxies` | Build collision and visibility proxies. |
| `dump-debug --mode meshlets\|lod\|collision\|visibility` | Select the geometry to inspect; output accepts OBJ or GLB. |

The default build enables glTF. With `CYPRISME_BUILD_GLTF=OFF`, CLI cooking and
GLB debug export are unavailable. See [troubleshooting](doc:troubleshooting).
