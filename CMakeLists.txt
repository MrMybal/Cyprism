cmake_minimum_required(VERSION 3.24)
project(Cyprisme VERSION 0.3.0 LANGUAGES CXX)

if(CMAKE_GENERATOR_PLATFORM STREQUAL "ARM64EC" OR CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64EC")
    message(FATAL_ERROR "ARM64EC needs a separate Cyprisme ABI/dispatch implementation")
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/SimdTargets.cmake)

option(CYPRISME_BUILD_TESTS "Build Cyprisme contract and regression tests" OFF)
option(CYPRISME_BUILD_MEASUREMENTS "Build Cyprisme benchmark measurements" OFF)
option(CYPRISME_BUILD_CLI "Build cyprisme_cli command-line tool" ON)
option(CYPRISME_BUILD_GLTF "Build Cyprisme::Gltf glTF 2.0 / GLB importer" ON)
option(CYPRISME_BUILD_EXAMPLES "Build Cyprisme example executables" OFF)
option(CYPRISME_ENABLE_SIMD "Build architecture-specific SIMD kernels" ON)
option(CYPRISME_ENABLE_AVX512 "Build optional x64 AVX-512 kernels" ON)
option(CYPRISME_ENABLE_SVE "Build optional ARM64 Linux/Android scalable SVE kernels" ON)
option(CYPRISME_SANITIZE_ADDRESS "Enable AddressSanitizer/UBSan for validation builds" OFF)

function(cyprisme_apply_strict_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /fp:strict /utf-8)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic -ffp-contract=off)
    endif()
endfunction()

function(cyprisme_apply_sanitizer target_name)
    if(CYPRISME_SANITIZE_ADDRESS AND TARGET ${target_name})
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /fsanitize=address /Zi)
            target_link_options(${target_name} PRIVATE /DEBUG /INCREMENTAL:NO)
        else()
            target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endfunction()

# Third-party meshoptimizer split into lightweight Runtime codecs and Cook algorithms.
set(CYPRISME_MESHOPT_RUNTIME_SOURCES
    third_party/meshoptimizer/src/allocator.cpp
    third_party/meshoptimizer/src/indexcodec.cpp
    third_party/meshoptimizer/src/meshletcodec.cpp
    third_party/meshoptimizer/src/quantization.cpp
    third_party/meshoptimizer/src/vertexcodec.cpp
    third_party/meshoptimizer/src/vertexfilter.cpp
)

set(CYPRISME_MESHOPT_COOK_SOURCES
    third_party/meshoptimizer/src/clusterizer.cpp
    third_party/meshoptimizer/src/indexanalyzer.cpp
    third_party/meshoptimizer/src/indexgenerator.cpp
    third_party/meshoptimizer/src/meshletutils.cpp
    third_party/meshoptimizer/src/opacitymap.cpp
    third_party/meshoptimizer/src/overdrawoptimizer.cpp
    third_party/meshoptimizer/src/partition.cpp
    third_party/meshoptimizer/src/rasterizer.cpp
    third_party/meshoptimizer/src/remesher.cpp
    third_party/meshoptimizer/src/simplifier.cpp
    third_party/meshoptimizer/src/spatialorder.cpp
    third_party/meshoptimizer/src/stripifier.cpp
    third_party/meshoptimizer/src/tangentspace.cpp
    third_party/meshoptimizer/src/vcacheoptimizer.cpp
    third_party/meshoptimizer/src/vfetchoptimizer.cpp
)

if(MSVC)
    set_source_files_properties(${CYPRISME_MESHOPT_RUNTIME_SOURCES}
        PROPERTIES COMPILE_OPTIONS "/W0")
    # Offline cook algorithms: /fp:precise instead of the target-wide /fp:strict (~10-20% faster
    # clusterization/simplification; results stay deterministic for a given compiler build).
    set_source_files_properties(${CYPRISME_MESHOPT_COOK_SOURCES}
        PROPERTIES COMPILE_OPTIONS "/W0;/fp:precise")
else()
    set_source_files_properties(${CYPRISME_MESHOPT_RUNTIME_SOURCES} ${CYPRISME_MESHOPT_COOK_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

# ---------------------------------------------------------------------------
# Cyprisme::Runtime — Lightweight standalone runtime (no cooking, no cgltf)
# ---------------------------------------------------------------------------
add_library(CyprismeRuntime STATIC
    src/core/Cpu.cpp
    src/core/Hash.cpp
    src/quantize/Quantize.cpp
    src/rt/AccelerationDesc.cpp
    src/rt/OpacityMicromap.cpp
    src/runtime/Asset.cpp
    src/runtime/AsyncPageLoader.cpp
    src/runtime/DagSelector.cpp
    src/runtime/DynamicRefit.cpp
    src/runtime/GeometryExtract.cpp
    src/runtime/PageStreamer.cpp
    src/runtime/Reader.cpp
    ${CYPRISME_MESHOPT_RUNTIME_SOURCES}
)
add_library(Cyprisme::Runtime ALIAS CyprismeRuntime)
set_target_properties(CyprismeRuntime PROPERTIES
    EXPORT_NAME Runtime
    DEBUG_POSTFIX "d"
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_features(CyprismeRuntime PUBLIC cxx_std_20)
target_include_directories(CyprismeRuntime
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/src
)
cyprisme_configure_simd(CyprismeRuntime)
cyprisme_apply_strict_warnings(CyprismeRuntime)
cyprisme_apply_sanitizer(CyprismeRuntime)

# ---------------------------------------------------------------------------
# Cyprisme::Cook — Offline cooking pipeline
# ---------------------------------------------------------------------------
add_library(CyprismeCook STATIC
    src/cook/BatchCooker.cpp
    src/cook/Cooker.cpp
    src/cook/DagBuilder.cpp
    src/cook/MeshCleaner.cpp
    src/cook/MeshletBuilder.cpp
    src/cook/OmmBuilder.cpp
    src/cook/ProxyBuilder.cpp
    src/cook/RtPreparer.cpp
    src/cook/SkeletalCooker.cpp
    src/cook/Writer.cpp
    ${CYPRISME_MESHOPT_COOK_SOURCES}
)
add_library(Cyprisme::Cook ALIAS CyprismeCook)
set_target_properties(CyprismeCook PROPERTIES
    EXPORT_NAME Cook
    DEBUG_POSTFIX "d"
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_compile_features(CyprismeCook PUBLIC cxx_std_20)
target_link_libraries(CyprismeCook PUBLIC Cyprisme::Runtime)
target_include_directories(CyprismeCook
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/src
)
cyprisme_apply_strict_warnings(CyprismeCook)
cyprisme_apply_sanitizer(CyprismeCook)

# ---------------------------------------------------------------------------
# Cyprisme::Gltf — Optional glTF 2.0 / GLB importer
# ---------------------------------------------------------------------------
if(CYPRISME_BUILD_GLTF)
    add_library(CyprismeGltf STATIC
        src/io/GltfDebugExporter.cpp
        src/io/GltfImporter.cpp
    )
    add_library(Cyprisme::Gltf ALIAS CyprismeGltf)
    set_target_properties(CyprismeGltf PROPERTIES
        EXPORT_NAME Gltf
        DEBUG_POSTFIX "d"
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
    )
    target_compile_features(CyprismeGltf PUBLIC cxx_std_20)
    target_link_libraries(CyprismeGltf PUBLIC Cyprisme::Cook)
    target_include_directories(CyprismeGltf
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cgltf
    )
    cyprisme_apply_strict_warnings(CyprismeGltf)
    cyprisme_apply_sanitizer(CyprismeGltf)
endif()

# ---------------------------------------------------------------------------
# Cyprisme::Cyprisme — Umbrella interface target
# ---------------------------------------------------------------------------
add_library(Cyprisme INTERFACE)
add_library(Cyprisme::Cyprisme ALIAS Cyprisme)
target_link_libraries(Cyprisme INTERFACE Cyprisme::Runtime Cyprisme::Cook)
if(CYPRISME_BUILD_GLTF)
    target_link_libraries(Cyprisme INTERFACE Cyprisme::Gltf)
    target_compile_definitions(Cyprisme INTERFACE CYPRISME_WITH_GLTF=1)
else()
    target_compile_definitions(Cyprisme INTERFACE CYPRISME_WITH_GLTF=0)
endif()

# ---------------------------------------------------------------------------
# cyprisme_cli — Optional command-line tool
# ---------------------------------------------------------------------------
if(CYPRISME_BUILD_CLI)
    add_executable(cyprisme_cli cli/main.cpp)
    target_link_libraries(cyprisme_cli PRIVATE Cyprisme::Cyprisme)
    cyprisme_apply_strict_warnings(cyprisme_cli)
    cyprisme_apply_sanitizer(cyprisme_cli)
    install(TARGETS cyprisme_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# ---------------------------------------------------------------------------
# Install & Package Export
# ---------------------------------------------------------------------------
set(CYPRISME_EXPORT_TARGETS CyprismeRuntime CyprismeCook Cyprisme)
if(CYPRISME_BUILD_GLTF)
    list(APPEND CYPRISME_EXPORT_TARGETS CyprismeGltf)
endif()

install(TARGETS ${CYPRISME_EXPORT_TARGETS}
    EXPORT CyprismeTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY shaders/ DESTINATION ${CMAKE_INSTALL_DATADIR}/Cyprisme/shaders OPTIONAL)
install(EXPORT CyprismeTargets
    NAMESPACE Cyprisme::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Cyprisme
)
configure_package_config_file(
    cmake/CyprismeConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/CyprismeConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Cyprisme
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR CMAKE_INSTALL_DATADIR
)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/CyprismeConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/CyprismeConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/CyprismeConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Cyprisme
)
install(DIRECTORY third_party/licenses/ DESTINATION ${CMAKE_INSTALL_DATADIR}/Cyprisme/licenses)
install(FILES LICENSE third_party/manifest.json docs/Licensing.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/Cyprisme
)
install(DIRECTORY Documentation/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/Cyprisme/Documentation
    OPTIONAL
)

# ---------------------------------------------------------------------------
# Validation Tests (opt-in)
# ---------------------------------------------------------------------------
if(CYPRISME_BUILD_TESTS)
    enable_testing()

    function(cyprisme_add_test test_name test_source)
        add_executable(${test_name} ${test_source})
        target_link_libraries(${test_name} PRIVATE Cyprisme::Cyprisme)
        target_include_directories(${test_name} PRIVATE src)
        cyprisme_apply_strict_warnings(${test_name})
        cyprisme_apply_sanitizer(${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name})
    endfunction()

    cyprisme_add_test(cyprisme_contracts tests/Contracts.cpp)
    cyprisme_add_test(cyprisme_foundation_regression tests/FoundationRegression.cpp)
    cyprisme_add_test(cyprisme_meshlet_regression tests/MeshletRegression.cpp)
    cyprisme_add_test(cyprisme_dag_regression tests/DagRegression.cpp)
    cyprisme_add_test(cyprisme_skeletal_dynamic_regression tests/SkeletalDynamicRegression.cpp)
    cyprisme_add_test(cyprisme_rt_and_extract_regression tests/RtAndExtractRegression.cpp)
    cyprisme_add_test(cyprisme_v02_features_regression tests/V02FeaturesRegression.cpp)
    cyprisme_add_test(cyprisme_v03_features_regression tests/V03FeaturesRegression.cpp)
    if(CYPRISME_BUILD_GLTF)
        cyprisme_add_test(cyprisme_gltf_regression tests/GltfRegression.cpp)
    endif()

    # Reference Slang shaders run on the CPU: slangc compiles them to C++ and the test checks them
    # against the C++ runtime (DAG traversal, refit + normal cone). Optional: needs slangc.
    find_program(CYPRISME_SLANGC NAMES slangc DOC "slangc used to validate the Slang shaders")
    if(CYPRISME_SLANGC)
        get_filename_component(_cyp_slang_bin "${CYPRISME_SLANGC}" DIRECTORY)
        set(_cyp_slang_include "${_cyp_slang_bin}/../include")
        set(_cyp_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/gpu_dag_sim")
        set(_cyp_gen_files)
        set(_cyp_shader_deps
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cyprisme/CyprismeDagTraversal.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cyprisme/CyprismeCulling.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cyprisme/CyprismeRefit.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cyprisme/CyprismeShared.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/shaders/CyprismeRefitSim.slang"
            "${CMAKE_CURRENT_SOURCE_DIR}/include/cyprisme/shared/GpuMeshlet.h")
        foreach(_spec IN ITEMS
                "shaders/cyprisme/CyprismeDagTraversal.slang|cyprismeDagTraversalBegin"
                "shaders/cyprisme/CyprismeDagTraversal.slang|cyprismeDagTraverseRoots"
                "shaders/cyprisme/CyprismeDagTraversal.slang|cyprismeDagPrepareNextPass"
                "shaders/cyprisme/CyprismeDagTraversal.slang|cyprismeDagTraverseGroups"
                "tests/shaders/CyprismeRefitSim.slang|cyprismeRefitSim")
            string(REPLACE "|" ";" _spec_list "${_spec}")
            list(GET _spec_list 0 _src)
            list(GET _spec_list 1 _entry)
            add_custom_command(
                OUTPUT "${_cyp_gen_dir}/${_entry}.cpp"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_cyp_gen_dir}"
                COMMAND "${CYPRISME_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/${_src}"
                        -I "${CMAKE_CURRENT_SOURCE_DIR}/include/cyprisme/shared"
                        -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cyprisme"
                        -entry ${_entry} -stage compute -target cpp
                        -o "${_cyp_gen_dir}/${_entry}.cpp"
                DEPENDS ${_cyp_shader_deps}
                VERBATIM)
            list(APPEND _cyp_gen_files "${_cyp_gen_dir}/${_entry}.cpp")
        endforeach()
        set_source_files_properties(${_cyp_gen_files} PROPERTIES HEADER_FILE_ONLY ON)
        add_executable(cyprisme_gpu_shader_sim tests/GpuShaderSim.cpp ${_cyp_gen_files})
        target_link_libraries(cyprisme_gpu_shader_sim PRIVATE Cyprisme::Cyprisme)
        target_include_directories(cyprisme_gpu_shader_sim PRIVATE
            src tests "${_cyp_gen_dir}" "${_cyp_slang_include}")
        if(MSVC)
            target_compile_options(cyprisme_gpu_shader_sim PRIVATE /bigobj /utf-8 /W0)
        else()
            target_compile_options(cyprisme_gpu_shader_sim PRIVATE -w)
        endif()
        # Same sanitizer as the libraries it links: MSVC refuses to mix ASan and non-ASan objects.
        cyprisme_apply_sanitizer(cyprisme_gpu_shader_sim)
        add_test(NAME cyprisme_gpu_shader_sim COMMAND cyprisme_gpu_shader_sim)
    else()
        message(STATUS "Cyprisme: slangc not found, GPU shader simulation test disabled")
    endif()
endif()

# ---------------------------------------------------------------------------
# Reproducible Benchmarks (opt-in)
# ---------------------------------------------------------------------------
if(CYPRISME_BUILD_MEASUREMENTS)
    add_executable(cyprisme_measurements tests/Measurements.cpp)
    target_link_libraries(cyprisme_measurements PRIVATE Cyprisme::Cyprisme)
    target_include_directories(cyprisme_measurements PRIVATE src tests)
    cyprisme_apply_strict_warnings(cyprisme_measurements)
    cyprisme_apply_sanitizer(cyprisme_measurements)

    # Performance regression guard: ratio/complexity checks, fails on algorithmic regressions.
    add_executable(cyprisme_perf_guard tests/PerfGuard.cpp)
    target_link_libraries(cyprisme_perf_guard PRIVATE Cyprisme::Cyprisme)
    target_include_directories(cyprisme_perf_guard PRIVATE src tests)
    cyprisme_apply_strict_warnings(cyprisme_perf_guard)
endif()

# ---------------------------------------------------------------------------
# Examples (opt-in)
# ---------------------------------------------------------------------------
if(CYPRISME_BUILD_EXAMPLES)
    foreach(ex_name IN ITEMS
        CookAndInspect
        StreamingDagSimulation
        SkeletalBoundsRefit
        ExtractForCollisionAndVisibility)
        add_executable(cyprisme_example_${ex_name} examples/${ex_name}.cpp)
        target_link_libraries(cyprisme_example_${ex_name} PRIVATE Cyprisme::Cyprisme)
        cyprisme_apply_strict_warnings(cyprisme_example_${ex_name})
        cyprisme_apply_sanitizer(cyprisme_example_${ex_name})
    endforeach()
endif()
