---
id: tracing
title: Debug timings with CyInsightLib
description: Capture Cyprisme operations and workers in the application's shared tracing session.
section: Manual
parent: overview
order: 85
revision: 3
---

## Enable instrumentation {#enable}

`CYPRISME_TRACE` is OFF by default and is independent of optimization and the
Debug/Release configuration. ON instruments Cyprisme's Runtime, Cook and Gltf
implementations. It does not instrument CySkalyr, CySokl or vendored components.

```sh
cmake -S . -B build/trace -DCMAKE_BUILD_TYPE=Release -DCYPRISME_TRACE=ON -DCYPRISME_BUILD_EXAMPLES=ON
cmake --build build/trace --config Release
```

With tracing OFF, the default, Cyprisme compiles the macros out with its own
header: CMake neither searches for CyInsightLib nor downloads it.

With tracing ON, CMake reuses an existing `CyInsightLib::Headers` target or an
installed CyInsightLib 0.1.1 package. Otherwise it fetches the private GitHub
repository at revision `bc844721f2c1be0d037cc506be4f7d0d921329a4`, which requires
GitHub access through your normal Git credential manager. Keep credentials
outside CMake and URLs. For offline traced builds, set
`FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` to a checkout of that revision.

## Capture a command or example {#capture}

In a build with tracing ON, set `CYPRISME_TRACE_FILE` to a writable capture path.
The CLI, four examples, measurements and performance guard own their sessions.
Without this variable they run without starting a capture. Existing captures at
the chosen path are replaced; use a different path for each simultaneous process.

PowerShell, from the project directory:

```powershell
$env:CYPRISME_TRACE_FILE = "$PWD/build/trace/cook.cytrace"
& ./build/trace/Release/cyprisme_example_CookAndInspect.exe
Remove-Item Env:\CYPRISME_TRACE_FILE
```

With a single-configuration Unix build:

```sh
CYPRISME_TRACE_FILE=build/trace/cook.cytrace ./build/trace/cyprisme_example_CookAndInspect
```

Use the same variable with `cyprisme_cli cook`, `inspect`, `validate` or
`dump-debug`. Capture startup errors are reported to stderr and do not prevent
the requested geometry operation. An OFF build ignores the variable, creates
no capture and has no CyInsightLib runtime dependency.

## Read the measurements {#measurements}

All event names begin with `Cyprisme.`. Durations cover cooking, cleaning,
meshlets, DAG construction, page packing, serialization, glTF import/export,
reading, streaming jobs, DAG selection, batch culling, refit and extraction.
The streaming example emits one frame per camera step; the CLI marks its command
as frame 0. Streaming and proxy workers have their own thread names.

Gauges report input triangles, output meshlets/pages, batch size, requested pages
and resident bytes at planning time. Counters report completed and failed page
loads. Cleaning failures and failed streaming completions emit warning logs.
Scopes are placed around operations, not individual vertices or triangles.

## Let your application own the session {#host}

Cyprisme libraries never start a session, select a capture path or stop the host's
session. Link one common shared runtime and start it in the executable:

```cmake
set(CYPRISME_TRACE ON CACHE BOOL "Enable Cyprisme tracing")
add_subdirectory(external/Cyprism)
add_executable(MyApp main.cpp)
target_link_libraries(MyApp PRIVATE Cyprisme::Cook CyInsightLib::CyInsightLib)
```

Include `<CyInsightLib/CyInsight.hpp>` in the host, create a `cyi::Session` and
call `Start(config, error)` before using Cyprisme. An empty `config.file` enables
live-only collection. Read timings with `session.Read()` outside measured work.
Close scopes and join producers, including `AsyncPageLoader::stopWorker()`,
before calling `Stop()` or unloading modules. A capture failure must not stop
the application. No session belongs in `DllMain` or a library static destructor.

All instrumented DLLs/plugins must resolve the same shared runtime. Under Windows
the supplied executables copy it next to their binaries. If you embed Cyprisme,
your executable must deploy that one DLL. For an installed traced package,
`find_package(Cyprisme ...)` also finds CyInsightLib; the fetched SDK's package is
installed alongside Cyprisme. An externally installed SDK must remain available
through `CMAKE_PREFIX_PATH`. Match compiler, architecture and C/C++ runtime ABI.

Use `CYPRISME_TRACE=OFF` and rebuild to remove instrumentation from the binaries.
The OFF installed package does not require CyInsightLib.
