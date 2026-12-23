# Build manifest

What a project that compiles Cyprisme's sources with its own build system must know (Cyngine
does). `CMakeLists.txt`, `cmake/SimdTargets.cmake` and `cmake/Trace.cmake` are the reference;
this file says the same thing in words and must be kept in step with them.

## Sources

C++20 without extensions, position-independent code. Public include directory: `include/`.
Private include directories: `src`, `src/trace` (`src/detail/Trace.h` includes
`"CyprismeInsight.h"`; the CMake adds it through `cmake/Trace.cmake`, trace on or off),
`third_party/meshoptimizer/src`, and for the glTF module `third_party/cgltf`. No file is C, no
file is generated.

### Compiled with the options of the module

```text
Cyprisme::Runtime   src/core/Cpu.cpp  src/core/Hash.cpp  src/quantize/Quantize.cpp
                    src/rt/AccelerationDesc.cpp  src/rt/OpacityMicromap.cpp
                    src/runtime/Asset.cpp  src/runtime/AsyncPageLoader.cpp  src/runtime/DagSelector.cpp
                    src/runtime/DynamicRefit.cpp  src/runtime/GeometryExtract.cpp
                    src/runtime/PageStreamer.cpp  src/runtime/Reader.cpp
                    src/simd/Scalar.cpp  src/simd/SimdDispatch.cpp
Cyprisme::Cook      src/cook/BatchCooker.cpp  src/cook/CookJobs.cpp  src/cook/Cooker.cpp
                    src/cook/DagBuilder.cpp  src/cook/MeshCleaner.cpp  src/cook/MeshletBuilder.cpp
                    src/cook/OmmBuilder.cpp  src/cook/ProxyBuilder.cpp  src/cook/RtPreparer.cpp
                    src/cook/SkeletalCooker.cpp  src/cook/VertexFrames.cpp  src/cook/Writer.cpp
Cyprisme::Gltf      src/io/GltfDebugExporter.cpp  src/io/GltfImporter.cpp     (optional)
```

`src/simd/SimdDispatch.h`, `src/cook/VertexFrames.h` and the headers of `src/detail/` are included, not
compiled.
`src/trace/CyprismeInsight.h` is the trace header (see Definitions).

### Kernel files: each with options of its own

One translation unit per instruction set. They never get an option from another one and never a
global `/arch` or `-march`: the rest of the library is compiled for the baseline of the
architecture, and `SimdDispatch.cpp` selects the kernel at run time (`resolveBackend`).

| File | x64, `clang-cl` (and MSVC) | x64, `clang++` / `g++` | ARM64 Linux / Android | ARM64 Windows, 32-bit ARM |
|---|---|---|---|---|
| `src/simd/Sse2.cpp` | none (x86 32-bit: `/arch:SSE2`) | `-msse2` | excluded | excluded |
| `src/simd/Avx2.cpp` | `/arch:AVX2` | `-mavx2 -mno-fma` | excluded | excluded |
| `src/simd/Avx512.cpp` | `/arch:AVX512` | `-mavx512f -mavx512dq -mavx512cd -mavx512bw -mavx512vl` | excluded | excluded |
| `src/simd/Neon.cpp` | excluded | excluded | none | none (32-bit ARM with GCC/Clang: `-mfpu=neon`) |
| `src/simd/Sve.cpp` | excluded | excluded | `-march=armv8-a+sve -msve-vector-bits=scalable` (optional) | excluded |

`Avx512.cpp` is compiled on 64-bit x86 only and can be left out (`CYPRISME_ENABLE_AVX512=OFF`,
then `CYPRISME_HAS_AVX512=0`). `Sve.cpp` can be left out the same way (`CYPRISME_ENABLE_SVE=OFF`,
`CYPRISME_HAS_SVE=0`); the run-time choice then never selects SVE. With
`CYPRISME_ENABLE_SIMD=OFF` only `Scalar.cpp` and `SimdDispatch.cpp` are compiled and every
`CYPRISME_HAS_...` is 0. No kernel uses FMA: the culling and refit results are the same bits with
every kernel (checked by `cyprisme_contracts` and `cyprisme_skeletal_dynamic_regression`).

Checked with Clang 23.1.7 (the engine's): the x64 files in the four tiers on Windows and Linux;
`Neon.cpp`, `Sve.cpp`, `Scalar.cpp` and `SimdDispatch.cpp` compiled for
`aarch64-linux-android28` (Android NDK 27 sysroot) with `-Wall -Wextra -Wpedantic -Werror
-ffp-contract=off -fno-fast-math`. They run on a Meta Quest 3 (Android arm64, NDK Clang).

### Third-party sources

| Files | Module | Options |
|---|---|---|
| `third_party/meshoptimizer/src/{allocator,indexcodec,meshletcodec,quantization,vertexcodec,vertexfilter}.cpp` | Runtime | no warnings (`/w`, `-w`); the module's floating-point model |
| `third_party/meshoptimizer/src/{clusterizer,indexanalyzer,indexgenerator,meshletutils,opacitymap,overdrawoptimizer,partition,rasterizer,remesher,simplifier,spatialorder,stripifier,tangentspace,vcacheoptimizer,vfetchoptimizer}.cpp` | Cook | same |
| `third_party/cgltf/cgltf.h`, `cgltf_write.h` | Gltf | header-only: the implementations are compiled inside `GltfImporter.cpp` / `GltfDebugExporter.cpp`, between `CYPRISME_THIRD_PARTY_BEGIN` / `END` (`src/detail/ThirdPartyWarnings.h`) |

Only plain MSVC (`cl.exe`) compiles the meshoptimizer cook files with `/fp:precise` (faster than
`/fp:strict`, no contraction either). Clang never gets a `/fp:` option.

Versions, revisions and licences: `docs/Licensing.md`, checksums in `third_party/manifest.json`.

## Definitions

| Definition | Where | Value |
|---|---|---|
| `CYPRISME_HAS_SSE2` | `Cyprisme::Runtime` sources only | x64 / x86: 1; elsewhere 0 |
| `CYPRISME_HAS_AVX2` | same | x64 / x86: 1; elsewhere 0 |
| `CYPRISME_HAS_AVX512` | same | x64 with `Avx512.cpp` compiled: 1; elsewhere 0 |
| `CYPRISME_HAS_NEON` | same | ARM (Android, Linux, Windows): 1; elsewhere 0 |
| `CYPRISME_HAS_SVE` | same | ARM64 Linux / Android with `Sve.cpp` compiled: 1; elsewhere 0 |
| `CYPRISME_WITH_GLTF` | every user of the umbrella target | 1 when the Gltf module is built, else 0 (read by the tests and tools only) |
| `CYPRISME_TRACE_ENABLED` | Cyprisme's sources and its tools | When not defined: follows `CYINSIGHTLIB_ENABLED` if that is defined, else 0. At 1 the sources include `<CyInsightLib/Macros.hpp>` and the process must link the shared CyInsightLib runtime; at 0 the macros compile to nothing and no CyInsightLib header is needed. |

So for Cyngine: x64 (Windows and Linux) `SSE2=1 AVX2=1 AVX512=1 NEON=0 SVE=0`; Android arm64
`NEON=1`, and `SVE=1` only if `Sve.cpp` is compiled with its options.

On Windows the two glTF sources define `_CRT_SECURE_NO_WARNINGS` themselves, before any
include, when it is not already defined (cgltf uses `fopen` / `strncpy`). `Cpu.cpp` and
`AsyncPageLoader.cpp` define `WIN32_LEAN_AND_MEAN` and `NOMINMAX` before `<windows.h>` unless
already defined.

The build sets no other definition. The Cyngine tiers' `CYNGINE_BUILD_<TIER>`, `CYNGINE_ASSERTS`
and `NDEBUG` are not read by the sources.

## Compiler options

- Floating point: **no contraction, no fast math** in every file, third-party ones included:
  `-ffp-contract=off -fno-fast-math` (Clang, GCC), `/clang:-ffp-contract=off
  /clang:-fno-fast-math` (clang-cl), `/fp:strict` (plain MSVC). The cooked bytes depend on it.
- Warnings: clean under `/W4 /WX /permissive- /utf-8` (clang-cl) and `-Wall -Wextra -Wpedantic
  -Werror` (Clang); also clean under GCC 13 and MSVC 14.44 `/W4`.
- Exceptions and RTTI: on (`/EHsc`). The cook reports failures through `Status` / `Result`; the
  parallel loops carry a task's exception back to the calling thread.
- `__COUNTER__`: with the trace on, CyInsightLib's `CYI_SCOPE` uses it, which Clang 23 reports
  under `-Wpedantic` as a C2y extension. The build adds `-Wno-c2y-extensions` when the compiler
  knows the option (checked with the positive form `-Wc2y-extensions`).
- `#pragma warning` is used only for plain MSVC (`ThirdPartyWarnings.h` takes Clang's pragmas
  whenever `__clang__` is defined, clang-cl included).

## Shader programs

Slang, compiled at build time; nothing is compiled at run time. Include directories:
`shaders/cyprisme` and `include/cyprisme/shared` (the C++/Slang shared layout `GpuMeshlet.h`).
Checked with `slangc` 2026.23.1 (the engine's) to SPIR-V with `-warnings-as-errors all`.

| File | Entry point | Stage | SPIR-V |
|---|---|---|---|
| `shaders/cyprisme/CyprismeDagTraversal.slang` | `cyprismeDagTraversalBegin` | compute, `[numthreads(1,1,1)]` | `cyprismeDagTraversalBegin.spv` |
| `shaders/cyprisme/CyprismeDagTraversal.slang` | `cyprismeDagTraverseRoots` | compute, `[numthreads(64,1,1)]` | `cyprismeDagTraverseRoots.spv` |
| `shaders/cyprisme/CyprismeDagTraversal.slang` | `cyprismeDagPrepareNextPass` | compute, `[numthreads(1,1,1)]` | `cyprismeDagPrepareNextPass.spv` |
| `shaders/cyprisme/CyprismeDagTraversal.slang` | `cyprismeDagTraverseGroups` | compute, `[numthreads(64,1,1)]` | `cyprismeDagTraverseGroups.spv` |

```text
slangc shaders/cyprisme/CyprismeDagTraversal.slang -I shaders/cyprisme -I include/cyprisme/shared
       -entry <entry point> -stage compute -target spirv -o <entry point>.spv
```

The other files have no entry point: they are included by the engine's own shaders.

| File | Contents |
|---|---|
| `shaders/cyprisme/CyprismeShared.slang` | the GPU layouts (`GpuMeshlet.h`) and shared helpers |
| `shaders/cyprisme/CyprismeCulling.slang` | frustum, cone and HiZ culling of meshlet bounds |
| `shaders/cyprisme/CyprismeRefit.slang` | refit of meshlet bounds and normal cones after skinning |
| `shaders/cyprisme/CyprismeSkinning.slang` | linear-blend skinning on `GpuSkinWeights` |

Each of them compiles alone as a Slang module with the same `slangc`.
`tests/shaders/CyprismeRefitSim.slang` (entry `cyprismeRefitSim`, compute) is a test program:
the test `cyprisme_gpu_shader_sim` compiles it and the four DAG entry points to C++ (`-target
cpp`) and compares them with the CPU code. It is not part of the library.

## System libraries

| Platform | Libraries | Used by |
|---|---|---|
| Windows | `kernel32` (default) | file and memory-mapped page I/O (`CreateFileA`, `MapViewOfFile`), CPU detection |
| Linux | `libc` (`mmap`, `pread`, `getauxval`), `pthread` (in `libc` since glibc 2.34) | page I/O, CPU detection on ARM, `std::thread` |
| Android | `libc` | same |

Nothing else; no dynamic loading.

## Dependencies

| Library | Version | Revision validated | Needed |
|---|---|---|---|
| CySkalyr | 0.12.1 or later within 0.x (`find_package(CySkalyr 0.12.1)`) | `87ec6dd` (0.12.1) | always (types in the public headers) |
| CySokl | the one CySkalyr was built against, 0.4.0 or later within 0.x | `13c1011` (0.4.0) | always, through CySkalyr |
| CyInsightLib | 0.1.1 | `bc84472` (0.1.1) | only when `CYPRISME_TRACE_ENABLED` is 1, as one shared runtime for the whole process |

Cyngine module: `Meshes`, depending on `Foundation` (CySokl), `Math` (CySkalyr) and `Tasks` (the
host's `ICookJobs` / `IPageExecutor`, below).

## Grouping sources (unity build)

Supported. Every source of `Cyprisme::Runtime`, `Cyprisme::Cook` and `Cyprisme::Gltf` listed in
"Compiled with the options of the module" can be grouped, all of a module in one translation unit
included (checked with `CMAKE_UNITY_BUILD=ON` and `CMAKE_UNITY_BUILD_BATCH_SIZE=0`, clang-cl,
Debug tier, every test passing).

Never grouped: the kernel files `Sse2.cpp`, `Avx2.cpp`, `Avx512.cpp`, `Neon.cpp`, `Sve.cpp`
(options of their own) and the meshoptimizer files (compiled without warnings). CMake marks them
`SKIP_UNITY_BUILD_INCLUSION`.

## Threads, allocations, process

- **Cooking** (`Cyprisme::Cook`, offline): the parallel loops run on an `ICookJobs`
  (`include/cyprisme/cook/CookJobs.h`). A host passes its own in `CookSettings::jobs` (and
  `WriteOptions::jobs`, `CleanSettings::jobs`, ...): then Cyprisme creates no thread. Without
  one, a cook creates a `CookThreadPool` for its own duration (threads created on the first loop
  that needs them, joined at the end). The cooked bytes are the same with and without jobs, for
  any lane count (`cyprisme_cook_jobs_regression`).
- **Streaming** (`AsyncPageLoader`): `startWorker(executor)` / `startWorkers(executor, n)` hand
  the decoding to the host's `IPageExecutor`: no thread is created; at most `n` runners are
  handed over at once, each decoding pages and handing itself over again while some are pending.
  `startWorker()` / `startWorkers(n)` without an executor create the loader's own threads, joined
  by `stopWorker()`. `stopWorker()` waits for the runners handed over; pending requests stay
  queued (`pumpOne()` or a later start takes them).
- No allocation is kept at shutdown: no singleton, no `thread_local` buffer (a page's staging
  buffer lives as long as its job). The only function-local static is the kernel table cache
  (`SimdDispatch.cpp`): function pointers, no allocation, trivially destructible.
- Nothing runs before `main`.
- No process is started; nothing is downloaded at configuration (CyInsightLib is fetched only
  when `CYPRISME_TRACE=ON`, no package is found and `FETCHCONTENT_FULLY_DISCONNECTED` is off).

## Tests

One executable per suite; run each in its own process. `tests/TestMeshes.h` is included by them.

| Suite | Source |
|---|---|
| `cyprisme_contracts` | `tests/Contracts.cpp` |
| `cyprisme_foundation_regression` | `tests/FoundationRegression.cpp` |
| `cyprisme_meshlet_regression` | `tests/MeshletRegression.cpp` |
| `cyprisme_dag_regression` | `tests/DagRegression.cpp` |
| `cyprisme_skeletal_dynamic_regression` | `tests/SkeletalDynamicRegression.cpp` |
| `cyprisme_rt_and_extract_regression` | `tests/RtAndExtractRegression.cpp` |
| `cyprisme_v02_features_regression` | `tests/V02FeaturesRegression.cpp` |
| `cyprisme_v03_features_regression` | `tests/V03FeaturesRegression.cpp` |
| `cyprisme_gltf_regression` | `tests/GltfRegression.cpp` (with the Gltf module) |
| `cyprisme_cyskalyr_link` | `tests/CySkalyrLink.cpp` |
| `cyprisme_cook_jobs_regression` | `tests/CookJobsRegression.cpp`: same bytes with no jobs, `CookThreadPool` of 1, 2 and 7 lanes and a host's jobs; page loader on a host executor |
| `cyprisme_trace_regression` | `tests/TraceRegression.cpp` (trace on only; links the CyInsightLib trace reader) |
| `cyprisme_gpu_shader_sim` | `tests/GpuShaderSim.cpp` plus the C++ that `slangc` generates (only when `slangc` is found) |

No test relies on `assert`: they check with their own macros, so they behave the same in the
four tiers.

## Building under Cyngine's conditions

`CYPRISME_CYNGINE_STRICT=ON` applies the engine's options to every Cyprisme target (Clang only):
`/W4 /WX /EHsc /Zi /utf-8 /clang:-ffp-contract=off /clang:-fno-fast-math`, `/MD`,
`_ITERATOR_DEBUG_LEVEL=0` with clang-cl; `-Wall -Wextra -Wpedantic -Werror -g
-fno-omit-frame-pointer -ffp-contract=off -fno-fast-math -fuse-ld=lld` and a static libstdc++ in
executables with Clang (not with the shared CySkalyr nor with the trace on).
`CYPRISME_CYNGINE_TIER=Debug|Development|Test|Shipping` adds the tier's optimisation and
definitions (`CYNGINE_BUILD_<TIER>`, `CYNGINE_ASSERTS`, `NDEBUG` in Test and Shipping, `-O3` and
ThinLTO in Shipping) and implies the strict options.

`scripts/validate_cyngine.py` configures, builds and tests the four tiers with the engine's
toolchain file and `slangc`, on Windows and (with `--wsl`) on Linux, offline
(`FETCHCONTENT_FULLY_DISCONNECTED=ON`). It compiles CySokl and CySkalyr for each tier with the
same toolchain into `build/deps/` (nothing is written into their checkouts). With
`--cyinsight-source <checkout>` the trace is on in Debug, Development and Test, as in the
engine. The engine must have been prepared on the machine (`CyngineCore/Scripts/Setup.ps1`).
