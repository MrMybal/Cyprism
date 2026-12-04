# One SDK/runtime for all Cyprisme components, reusable by an enclosing application.
option(CYPRISME_TRACE "Compile CyInsightLib instrumentation into Cyprisme" OFF)

# Instrumented sources include src/trace/CyprismeInsight.h. With tracing OFF it compiles the
# macros to nothing: no CyInsightLib package is searched for and nothing is downloaded.
add_library(CyprismeTrace INTERFACE)
target_include_directories(CyprismeTrace INTERFACE "${PROJECT_SOURCE_DIR}/src/trace")
if(CYPRISME_TRACE)
    if(NOT TARGET CyInsightLib::Headers)
        find_package(CyInsightLib 0.1.1 CONFIG QUIET)
    endif()
    if(NOT TARGET CyInsightLib::Headers)
        include(FetchContent)
        FetchContent_Declare(CyInsightLib
            GIT_REPOSITORY https://github.com/MrMybal/CyInsightLib.git
            GIT_TAG bc844721f2c1be0d037cc506be4f7d0d921329a4 # v0.1.1
            GIT_SUBMODULES "")
        function(cyprisme_provide_cyinsightlib)
            set(BUILD_SHARED_LIBS ON)
            set(CYINSIGHTLIB_ENABLED ON)
            set(CYINSIGHTLIB_BUILD_TESTS OFF)
            set(CYINSIGHTLIB_BUILD_EXAMPLE OFF)
            set(CYINSIGHTLIB_BUILD_BENCHMARK OFF)
            # A traced static-library export references the common runtime. Export
            # its package as well, so the installed Cyprisme package stays usable.
            set(CYINSIGHTLIB_INSTALL ON)
            FetchContent_MakeAvailable(CyInsightLib)
        endfunction()
        cyprisme_provide_cyinsightlib()
    endif()
    if(NOT TARGET CyInsightLib::CyInsightLib)
        message(FATAL_ERROR "CYPRISME_TRACE needs the common CyInsightLib runtime target")
    endif()
    get_target_property(_cyp_trace_type CyInsightLib::CyInsightLib TYPE)
    if(NOT _cyp_trace_type STREQUAL "SHARED_LIBRARY")
        message(FATAL_ERROR "Cyprisme tracing requires a shared CyInsightLib runtime common to the process")
    endif()
    target_link_libraries(CyprismeTrace INTERFACE CyInsightLib::Headers CyInsightLib::CyInsightLib)
    target_compile_definitions(CyprismeTrace INTERFACE CYPRISME_TRACE_ENABLED=1)
else()
    target_compile_definitions(CyprismeTrace INTERFACE CYPRISME_TRACE_ENABLED=0)
endif()

function(cyprisme_instrument target)
    # Keep this build-only rules target out of installed exports. No public header
    # contains instrumentation, so consumers need no tracing compile definitions.
    target_link_libraries(${target} PRIVATE $<BUILD_INTERFACE:CyprismeTrace>)
    if(CYPRISME_TRACE)
        target_link_libraries(${target} PRIVATE $<INSTALL_INTERFACE:CyInsightLib::CyInsightLib>)
    endif()
endfunction()

function(cyprisme_trace_application target)
    cyprisme_instrument(${target})
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/tools)
endfunction()
