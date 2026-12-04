#pragma once

// Third-party headers (meshoptimizer, cgltf) are compiled with Cyprisme's own warnings, or with
// Cyngine's (/W4 /WX, -Wall -Wextra -Wpedantic -Werror), where they are not system headers. Include
// them between CYPRISME_THIRD_PARTY_BEGIN and CYPRISME_THIRD_PARTY_END. clang-cl defines _MSC_VER
// but takes its warnings from the clang pragmas, so Clang is tested first.
#if defined(__clang__)
#define CYPRISME_THIRD_PARTY_BEGIN                                                                 \
    _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Weverything\"")
#define CYPRISME_THIRD_PARTY_END _Pragma("clang diagnostic pop")
#elif defined(_MSC_VER)
#define CYPRISME_THIRD_PARTY_BEGIN __pragma(warning(push, 0))
#define CYPRISME_THIRD_PARTY_END __pragma(warning(pop))
#elif defined(__GNUC__)
#define CYPRISME_THIRD_PARTY_BEGIN                                                                 \
    _Pragma("GCC diagnostic push") _Pragma("GCC diagnostic ignored \"-Wall\"")                     \
        _Pragma("GCC diagnostic ignored \"-Wextra\"") _Pragma("GCC diagnostic ignored \"-Wpedantic\"") \
            _Pragma("GCC diagnostic ignored \"-Wconversion\"")                                     \
                _Pragma("GCC diagnostic ignored \"-Wsign-conversion\"")                            \
                    _Pragma("GCC diagnostic ignored \"-Wshadow\"")                                 \
                        _Pragma("GCC diagnostic ignored \"-Wcast-qual\"")                          \
                            _Pragma("GCC diagnostic ignored \"-Wold-style-cast\"")
#define CYPRISME_THIRD_PARTY_END _Pragma("GCC diagnostic pop")
#else
#define CYPRISME_THIRD_PARTY_BEGIN
#define CYPRISME_THIRD_PARTY_END
#endif
