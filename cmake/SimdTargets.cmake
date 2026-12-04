# Cyprisme SIMD per-source-file configuration (no global -march=native)

function(cyprisme_configure_simd target_name)
    if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
        string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" cyprisme_processor)
    else()
        string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" cyprisme_processor)
    endif()

    set(cyprisme_sse2 0)
    set(cyprisme_avx2 0)
    set(cyprisme_avx512 0)
    set(cyprisme_neon 0)
    set(cyprisme_sve 0)

    target_sources(${target_name} PRIVATE
        src/simd/Scalar.cpp
        src/simd/SimdDispatch.cpp
    )

    if(CYPRISME_ENABLE_SIMD)
        if(cyprisme_processor MATCHES "^(amd64|x86_64|x64|x86|i[3-6]86)$")
            set(cyprisme_sse2 1)
            set(cyprisme_avx2 1)
            target_sources(${target_name} PRIVATE
                src/simd/Sse2.cpp
                src/simd/Avx2.cpp
            )
            if(CYPRISME_ENABLE_AVX512 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
                set(cyprisme_avx512 1)
                target_sources(${target_name} PRIVATE src/simd/Avx512.cpp)
                if(MSVC)
                    set_source_files_properties(src/simd/Avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
                else()
                    set_source_files_properties(src/simd/Avx512.cpp PROPERTIES COMPILE_OPTIONS "-mavx512f;-mavx512dq;-mavx512cd;-mavx512bw;-mavx512vl")
                endif()
            endif()
            if(MSVC)
                set_source_files_properties(src/simd/Avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
                if(CMAKE_SIZEOF_VOID_P EQUAL 4)
                    set_source_files_properties(src/simd/Sse2.cpp PROPERTIES COMPILE_OPTIONS "/arch:SSE2")
                endif()
            else()
                set_source_files_properties(src/simd/Sse2.cpp PROPERTIES COMPILE_OPTIONS "-msse2")
                set_source_files_properties(src/simd/Avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mno-fma")
            endif()
        elseif(cyprisme_processor MATCHES "^(arm64|aarch64|armv[7-8].*|arm)$")
            set(cyprisme_neon 1)
            target_sources(${target_name} PRIVATE src/simd/Neon.cpp)
            if(CYPRISME_ENABLE_SVE AND NOT MSVC AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$" AND cyprisme_processor MATCHES "^(arm64|aarch64)$")
                set(cyprisme_sve 1)
                target_sources(${target_name} PRIVATE src/simd/Sve.cpp)
                set_source_files_properties(src/simd/Sve.cpp PROPERTIES COMPILE_OPTIONS "-march=armv8-a+sve;-msve-vector-bits=scalable")
            endif()
            if(NOT MSVC AND NOT cyprisme_processor MATCHES "^(arm64|aarch64)$")
                set_source_files_properties(src/simd/Neon.cpp PROPERTIES COMPILE_OPTIONS "-mfpu=neon")
            endif()
        endif()
    endif()

    # Kernel files are never grouped by a unity build: each has options of its own and defines the
    # same kernel names as the others (docs/BuildManifest.md).
    set_source_files_properties(src/simd/Sse2.cpp src/simd/Avx2.cpp src/simd/Avx512.cpp
        src/simd/Neon.cpp src/simd/Sve.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

    target_compile_definitions(${target_name} PRIVATE
        CYPRISME_HAS_SSE2=${cyprisme_sse2}
        CYPRISME_HAS_AVX2=${cyprisme_avx2}
        CYPRISME_HAS_AVX512=${cyprisme_avx512}
        CYPRISME_HAS_NEON=${cyprisme_neon}
        CYPRISME_HAS_SVE=${cyprisme_sve}
    )

    set(CYPRISME_COMPILED_SSE2 ${cyprisme_sse2} PARENT_SCOPE)
    set(CYPRISME_COMPILED_AVX2 ${cyprisme_avx2} PARENT_SCOPE)
    set(CYPRISME_COMPILED_AVX512 ${cyprisme_avx512} PARENT_SCOPE)
    set(CYPRISME_COMPILED_NEON ${cyprisme_neon} PARENT_SCOPE)
    set(CYPRISME_COMPILED_SVE ${cyprisme_sve} PARENT_SCOPE)
endfunction()
