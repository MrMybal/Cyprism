# Cyprisme Third-Party Licensing

**Cyprisme** is licensed under the **MIT License** (Copyright © 2026 MrMybal CyberAlien). See [`LICENSE`](../LICENSE).

meshoptimizer and cgltf are pinned and vendored offline inside `third_party/`, with checksums recorded in [`third_party/manifest.json`](../third_party/manifest.json). CySkalyr and CySokl are installed packages. The CyInsightLib SDK is needed only with `CYPRISME_TRACE=ON`: it is reused from a parent target or installed package when available; otherwise CMake retrieves the private GitHub repository at revision `bc844721f2c1be0d037cc506be4f7d0d921329a4`. A populated cache or `FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` permits offline traced configuration. Trace-OFF configuration neither searches for nor downloads the SDK.

## Third-Party Components

| Component | Version | Commit | License | Used By | License Notice |
| --- | --- | --- | --- | --- | --- |
| [meshoptimizer](https://github.com/zeux/meshoptimizer) | 1.3 | `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` | MIT | `Cyprisme::Runtime` (codecs), `Cyprisme::Cook` (optimization, simplification, clustering) | [`third_party/licenses/meshoptimizer.LICENSE.md`](../third_party/licenses/meshoptimizer.LICENSE.md) |
| [cgltf](https://github.com/jkuhlmann/cgltf) | 1.15 | `360db1a95480fe102ae9c69b27c5d101167ff5ba` | MIT | `Cyprisme::Gltf` (optional glTF 2.0 / GLB importer) | [`third_party/licenses/cgltf.LICENSE.txt`](../third_party/licenses/cgltf.LICENSE.txt) |

## Cyngine Libraries

Cyprisme links two Cyngine libraries, by the same author and under the same **MIT License**. They are not vendored: they are found as installed CMake packages (`find_package(CySkalyr 0.12.0)`, which finds CySokl in turn).

| Component | Version | License | Used By |
| --- | --- | --- | --- |
| CySkalyr | 0.12.0 | MIT | Every target (`PUBLIC` dependency of `Cyprisme::Runtime`): mathematics, frames, large-world coordinates, batch kernels. |
| CySokl | 0.3.1 | MIT | Foundation library of CySkalyr (assertions, hashing, CPU features). |

## Tracing Component

[CyInsightLib 0.1.1](https://github.com/MrMybal/CyInsightLib) uses the
[MIT license](../third_party/licenses/CyInsightLib.LICENSE.txt). Its shared runtime
is linked only with `CYPRISME_TRACE=ON`; OFF compiles the macros out and has no
runtime dependency. Only Cyprisme's implementations are instrumented. Preserve
the SDK license when distributing a traced application or library package.

## Documentation Components

The generated manual uses **CyDoc 0.2.0 (MIT)**. Its source archive is supplied in
`.CyDocBuild/vendor/`, with integrity recorded in `.CyDocBuild/package-lock.json`.
The lockfile also pins marked, PrismJS and esbuild (MIT), used at generation time.
Installing the documentation toolchain may download these build dependencies;
the exported reader and C++ runtime do not need npm or Node.js.

Full notices and installed generator versions accompany the reader in
[`Documentation/DocData/licenses/`](../Documentation/DocData/licenses/README.md).
Retain those notices when distributing the manual. The generator workspace is
separate from the installed documentation folder.
