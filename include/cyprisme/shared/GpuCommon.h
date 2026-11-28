#ifndef CYPRISME_SHARED_GPU_COMMON_H
#define CYPRISME_SHARED_GPU_COMMON_H

#if defined(__SLANG__)
    #define CYPRISME_SHARED_NAMESPACE_BEGIN namespace cyprisme { namespace gpu {
    #define CYPRISME_SHARED_NAMESPACE_END } }
    #define CYPRISME_ALIGN16
    #define CYPRISME_U32 uint
    #define CYPRISME_I32 int
    #define CYPRISME_F32 float
    #define CYPRISME_FLOAT2 float2
    #define CYPRISME_FLOAT3 float3
    #define CYPRISME_FLOAT4 float4
    #define CYPRISME_UINT2 uint2
    #define CYPRISME_UINT4 uint4
    #define CYPRISME_STATIC_ASSERT(cond, msg)
#else
    #include <cstddef>
    #include <cstdint>

    #define CYPRISME_SHARED_NAMESPACE_BEGIN namespace cyprisme::gpu {
    #define CYPRISME_SHARED_NAMESPACE_END }
    #define CYPRISME_ALIGN16 alignas(16)
    #define CYPRISME_U32 std::uint32_t
    #define CYPRISME_I32 std::int32_t
    #define CYPRISME_F32 float

    namespace cyprisme::gpu {
    struct Float2 {
        float x;
        float y;
    };
    struct Float3 {
        float x;
        float y;
        float z;
    };
    struct alignas(16) Float4 {
        float x;
        float y;
        float z;
        float w;
    };
    struct Uint2 {
        std::uint32_t x;
        std::uint32_t y;
    };
    struct alignas(16) Uint4 {
        std::uint32_t x;
        std::uint32_t y;
        std::uint32_t z;
        std::uint32_t w;
    };
    } // namespace cyprisme::gpu

    #define CYPRISME_FLOAT2 Float2
    #define CYPRISME_FLOAT3 Float3
    #define CYPRISME_FLOAT4 Float4
    #define CYPRISME_UINT2 Uint2
    #define CYPRISME_UINT4 Uint4
    #define CYPRISME_STATIC_ASSERT(cond, msg) static_assert((cond), msg)
#endif

#endif // CYPRISME_SHARED_GPU_COMMON_H
