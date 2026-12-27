<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/en/overview">Offline manual</a><br>
      <a href="https://github.com/MrMybal/Cyprism">Repository</a><br>
      <a href="https://github.com/MrMybal/Cyprism/issues">Issues</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle">
      <strong>Cyprisme</strong><br><sub>C++20 · 3D geometry</sub>
    </td>
    <td width="300" align="right" valign="top">
      <p><sub>Library license</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.md"><strong>0.9.0</strong></a><br><strong>Source distribution</strong></p>
      <p><a href="https://github.com/MrMybal/Cyprism/archive/refs/heads/main.zip"><strong>Download source</strong></a><br><sub>CMake · C++20</sub></p>
    </td>
  </tr>
</table>

<h1 align="center">Cyprisme</h1>

A standalone C++20 geometry library for renderer, engine and tool developers.
Cook triangle meshes into compressed assets, stream meshlet LODs and extract
geometry for rendering, collision and visibility consumers.

> **0.9.0 · Source distribution**
>
> Current assets use `.cyprisme` format 2.0 (centimetres, +Z up); files of format 1.x must be
> re-cooked from their source. Read the [version notes and documented
> limitations](VERSION.md) and use the [issue tracker](https://github.com/MrMybal/Cyprism/issues)
> for reproducible problems. The manual reader uses **CyDoc 0.2.0**.

## About Cyprisme

Cyprisme separates offline preparation from runtime geometry access.
`Cyprisme::Cook` cleans meshes, creates meshlets and optional cluster DAGs,
builds proxies and writes deterministic assets. `Cyprisme::Runtime` reads them,
selects LOD cuts, streams pages and supplies geometry to external engines.

The library belongs to the Cyngine ecosystem and can also be integrated on its
own. It supplies API-independent ray tracing descriptors and shared C++/Slang
layouts; the host application owns GPU resources and physics simulation.

## Features

- **Cluster DAG and streaming:** locked group boundaries, projected-error selection,
  independently compressed pages and pinned root page 0.
- **Asynchronous I/O:** memory, file and OS memory-mapped backends, with a worker
  or deterministic synchronous progress.
- **Deterministic cooking:** cleaning, quantization, meshlets, skeletal data,
  morphs, proxies and parallel batches with ordered results.
- **Cyngine's frame and CySkalyr's types:** +X forward, +Y right, +Z up, left-handed,
  centimetres; the API speaks `cyskalyr::Vec3`, `Aabb`, `Sphere`, `Frustum`, `DMat4`.
- **Large worlds:** f64 world transforms and positions, with CySkalyr's camera-relative
  conversion and 65,536 cm sectors.
- **Same results everywhere:** exact arithmetic by default; the refit runs on CySkalyr's
  batch kernels, culling on scalar, SSE2, AVX2, AVX-512, NEON or SVE kernels.
- **Geometry consumers:** collision/visibility extraction, triangle visitation,
  BLAS/CLAS descriptors, opacity micromaps and animated bounds refit.
- **Optional glTF:** glTF 2.0/GLB import and colorized GLB debug export.
  Set `GltfImportOptions::eachMeshOnce` when your application places instances itself.
- **Dense meshes:** collision and visibility proxies accept target ratios down
  to `0.00001`. The error limit can keep more triangles than requested.
  See [proxy settings](Documentation/Documentation.html#/en/cooking/proxies).

---

## Installation

Build from source with **CMake 3.24+**, a **C++20 compiler** and **Python 3** for
the helper scripts. Windows presets target Visual Studio 2022 x64; portable
presets use Ninja. CI configurations cover Windows, Linux and macOS. An Android
ARM64 helper is supplied; ARM64EC is unsupported. These configurations do not
guarantee every compiler or device.

Cyprisme is built on two Cyngine libraries: **CySkalyr 0.12.1** (maths) and
**CySokl 0.4.0** (foundation), found as installed CMake packages. Without
`CMAKE_PREFIX_PATH`, the build uses the install prefixes of sibling `CySkalyr/`
and `CySokl/` checkouts (`build/install`, `build/install-linux`, their `-shared`
variants with `CYPRISME_CYSKALYR_SHARED=ON`). Those prefixes hold Release
libraries: MSVC Debug and ASan builds use variants that `scripts/build_deps.py`
builds into `build/deps/` (the helper scripts call it themselves). meshoptimizer and cgltf are vendored and require no downloads.
The optional tracing SDK is located or fetched as described below.
Download or clone the sources, then compile the library and optional CLI.

To read the manual, extract the complete source ZIP and open
[`Documentation/Documentation.html`](Documentation/Documentation.html#/en/overview).
Keep `DocData/` alongside it. Reading requires no server or Node.js; GitHub's
file viewer displays HTML source rather than running the reader.

Optional [CyInsightLib tracing](Documentation/Documentation.html#/en/tracing) is controlled by `CYPRISME_TRACE` (OFF by default). OFF builds need no SDK and download nothing. An ON configure locates an installed SDK or fetches its pinned revision from the private GitHub repository, which requires your normal Git access or a cached/local SDK. In an ON build, set `CYPRISME_TRACE_FILE` to capture a CLI command or example. Cyprisme alone is instrumented; CySkalyr, CySokl and third-party code are unchanged.

## Source, build and required libraries

```sh
git clone https://github.com/MrMybal/Cyprism.git
cd Cyprism
python scripts/build.py --tests --examples
```

The helper builds into `build/default`. Visual Studio places executables in
`build/default/Release/`; single-configuration generators use `build/default/`.

<details>
<summary>Windows presets, validation and installation</summary>

```sh
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --test-dir build/windows-x64-tests -C Release --output-on-failure

python scripts/validate.py --run-measurements
python scripts/verify_simd.py
cmake --install build/windows-x64-tests --config Release --prefix build/install
```

Validation builds tests and examples, checks vendored checksums and optionally
invokes `slangc` when available. SIMD verification builds both SIMD and scalar
variants. See [validation instructions](docs/Validation.md).

</details>

### CMake integration

```cmake
find_package(Cyprisme 0.9 CONFIG REQUIRED COMPONENTS Runtime)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

Set `CMAKE_PREFIX_PATH` to the installation prefixes of Cyprisme, CySkalyr and
CySokl (in the static or shared flavour Cyprisme was built with), or use
`add_subdirectory(external/Cyprism)` when embedding the source.

| Target | Purpose |
| --- | --- |
| `Cyprisme::Runtime` | Reading, decompression, DAG selection, streaming, refit, extraction and ray tracing descriptors; links CySkalyr publicly. |
| `Cyprisme::Cook` | Offline cooking, meshlets, DAG, skeletal data, proxies, batches and serialization. |
| `Cyprisme::Gltf` | Optional glTF/GLB import and GLB debug export; enabled by default. |
| `Cyprisme::Cyprisme` | Umbrella interface combining Runtime, Cook and Gltf when enabled. |
| `cyprisme_cli` | `cook`, `inspect`, `validate` and `dump-debug`. |

### Command line example

With the CLI directory on `PATH`:

```sh
cyprisme_cli cook model.glb model.cyprisme --dag --proxies --quant 16
cyprisme_cli inspect model.cyprisme
cyprisme_cli validate model.cyprisme
cyprisme_cli dump-debug model.cyprisme meshlets.glb --mode meshlets
```

---

## License

Cyprisme uses the [MIT License](LICENSE), copyright © 2026 MrMybal CyberAlien.
Retain the full license texts when redistributing components.

| Library · source | License · terms | Use / scope |
| --- | --- | --- |
| CySkalyr 0.12.1 | MIT | Mathematics, frames, large-world coordinates and batch kernels (installed package, not vendored). |
| CySokl 0.4.0 | MIT | Foundation library of CySkalyr (installed package, not vendored). |
| [CyInsightLib 0.1.1](https://github.com/MrMybal/CyInsightLib) | [MIT](third_party/licenses/CyInsightLib.LICENSE.txt) | Optional shared tracing runtime; not used in OFF builds. |
| [meshoptimizer 1.3](https://github.com/zeux/meshoptimizer) | [MIT](third_party/licenses/meshoptimizer.LICENSE.md) | Runtime codecs and offline geometry algorithms. |
| [cgltf 1.15](https://github.com/jkuhlmann/cgltf) | [MIT](third_party/licenses/cgltf.LICENSE.txt) | Optional glTF/GLB import and GLB export. |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc) | [MIT](Documentation/DocData/licenses/cydoc.LICENSE.txt) | Offline manual reader and documentation generation. |
| [marked](https://github.com/markedjs/marked) | [MIT](Documentation/DocData/licenses/marked.LICENSE.txt) | Documentation build: Markdown compilation. |
| [PrismJS](https://github.com/PrismJS/prism) | [MIT](Documentation/DocData/licenses/prismjs.LICENSE.txt) | Documentation build: syntax highlighting. |
| [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/licenses/esbuild.LICENSE.txt) | Documentation build: bundling. |

## References and links

- [English offline manual](Documentation/Documentation.html#/en/overview) · [Manuel français](Documentation/Documentation.html#/fr/overview)
- [Architecture](docs/Architecture.md) · [Consumer integration](docs/ConsumerHandoff.md)
- [Binary format 2.0](docs/BinaryFormat.md) · [Coordinates and conventions](docs/Conventions.md)
- [Licensing manifest](docs/Licensing.md) · [Documentation component versions](Documentation/DocData/licenses/README.md)
- [Version history](VERSION.md) · [Roadmap](docs/Roadmap.md)
- [Source repository](https://github.com/MrMybal/Cyprism) · [Issue tracker](https://github.com/MrMybal/Cyprism/issues)
