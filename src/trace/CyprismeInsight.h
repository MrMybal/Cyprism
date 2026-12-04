#pragma once

// CyInsightLib instrumentation macros for Cyprisme sources and tools.
//
// CYPRISME_TRACE_ENABLED decides. The CMake build defines it (CYPRISME_TRACE). When it is not
// defined (a build that compiles the sources itself, as Cyngine does), it follows
// CYINSIGHTLIB_ENABLED: the trace is on or off for the whole build.
//
// On, the macros come from the SDK. Off, they compile to nothing here, so the build needs neither
// the SDK headers nor a download; the definitions match the SDK's compiled-out ones token for token.
#ifndef CYPRISME_TRACE_ENABLED
#if defined(CYINSIGHTLIB_ENABLED)
#define CYPRISME_TRACE_ENABLED CYINSIGHTLIB_ENABLED
#else
#define CYPRISME_TRACE_ENABLED 0
#endif
#endif

#if CYPRISME_TRACE_ENABLED
#include <CyInsightLib/Macros.hpp>
#else
#define CYI_SCOPE(...) ((void)0)
#define CYI_FUNCTION(...) ((void)0)
#define CYI_COUNTER_DEFINE(...) static_assert(true, "")
#define CYI_VALUE_DEFINE(...) static_assert(true, "")
#define CYI_COUNTER_ADD(...) ((void)0)
#define CYI_COUNTER_SET(...) ((void)0)
#define CYI_VALUE_SET(...) ((void)0)
#define CYI_FRAME_BEGIN(...) ((void)0)
#define CYI_FRAME_END(...) ((void)0)
#define CYI_THREAD_NAME(...) ((void)0)
#define CYI_EVENT(...) ((void)0)
#define CYI_GPU_ZONE(...) ((void)0)
#define CYI_LOG(...) ((void)0)
#define CYI_TYPE_DEFINE(...) static_assert(true, "")
#define CYI_EVENT_DATA(...) ((void)0)
#define CYI_LOG_DATA(...) ((void)0)
#endif
