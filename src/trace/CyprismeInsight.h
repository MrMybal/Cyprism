#pragma once

// CyInsightLib instrumentation macros for Cyprisme sources and tools. A traced build
// (CYPRISME_TRACE=ON) gets them from the SDK, whose target defines CYINSIGHTLIB_ENABLED=1.
// Any other build compiles them to nothing here, so it needs neither the SDK headers
// nor a download. The definitions match the SDK's compiled-out ones token for token.
#if defined(CYINSIGHTLIB_ENABLED) && CYINSIGHTLIB_ENABLED
#include <CyInsightLib/Macros.hpp>
#else
#undef CYINSIGHTLIB_ENABLED
#define CYINSIGHTLIB_ENABLED 0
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
