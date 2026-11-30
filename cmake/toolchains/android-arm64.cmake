# Android ARM64 NDK toolchain wrapper for Cyprisme
if(NOT DEFINED ANDROID_NDK_HOME AND DEFINED ENV{ANDROID_NDK_HOME})
    set(ANDROID_NDK_HOME "$ENV{ANDROID_NDK_HOME}")
endif()

if(NOT ANDROID_NDK_HOME)
    message(FATAL_ERROR "Set ANDROID_NDK_HOME to your Android NDK installation path.")
endif()
# CMake's compiler checks re-read this file in a fresh project: hand them the NDK given with -D.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ANDROID_NDK_HOME)

set(ANDROID_ABI "arm64-v8a" CACHE STRING "Android ABI")
set(ANDROID_PLATFORM "android-26" CACHE STRING "Android API level")
set(ANDROID_STL "c++_static" CACHE STRING "Android C++ STL")

include("${ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake")
