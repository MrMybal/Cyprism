#pragma once

#include "cyprisme/core/Cpu.h"
#include "cyprisme/shared/GpuMeshlet.h"
#include <cstddef>
#include <cstdint>

namespace cyprisme::simd {

/// Computes AABB min/max over SoA float arrays (x, y, z) of length `count`.
using PointBoundsSoaFn = void (*)(const float* xs, const float* ys, const float* zs,
                                  std::size_t count, float outMin[3], float outMax[3]) noexcept;

/// Computes maximum squared distance from `(cx, cy, cz)` to all SoA points `(xs, ys, zs)`.
using MaxDistSqSoaFn = float (*)(const float* xs, const float* ys, const float* zs,
                                 std::size_t count, float cx, float cy, float cz) noexcept;

/// Batch frustum + optional normal-cone culling over `GpuMeshletBounds`.
/// `planes24` stores 6 planes as `(nx, ny, nz, d)`. Writes 1 (visible) or 0 (culled) to `outMask`.
using CullMeshletsBatchFn = void (*)(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                                     const float planes24[24], const float camPos[3],
                                     std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;

struct KernelTable {
    PointBoundsSoaFn pointBoundsSoa = nullptr;
    MaxDistSqSoaFn maxDistSqSoa = nullptr;
    CullMeshletsBatchFn cullMeshletsBatch = nullptr;
};

void pointBoundsSoaScalar(const float* xs, const float* ys, const float* zs, std::size_t count,
                          float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaScalar(const float* xs, const float* ys, const float* zs, std::size_t count,
                         float cx, float cy, float cz) noexcept;
void cullMeshletsBatchScalar(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                             const float planes24[24], const float camPos[3],
                             std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;

#if defined(CYPRISME_HAS_SSE2) && CYPRISME_HAS_SSE2
void pointBoundsSoaSse2(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaSse2(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept;
void cullMeshletsBatchSse2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_AVX2) && CYPRISME_HAS_AVX2
void pointBoundsSoaAvx2(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaAvx2(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept;
void cullMeshletsBatchAvx2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_AVX512) && CYPRISME_HAS_AVX512
void pointBoundsSoaAvx512(const float* xs, const float* ys, const float* zs, std::size_t count,
                          float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaAvx512(const float* xs, const float* ys, const float* zs, std::size_t count,
                         float cx, float cy, float cz) noexcept;
void cullMeshletsBatchAvx512(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                             const float planes24[24], const float camPos[3],
                             std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_NEON) && CYPRISME_HAS_NEON
void pointBoundsSoaNeon(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaNeon(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept;
void cullMeshletsBatchNeon(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_SVE) && CYPRISME_HAS_SVE
void pointBoundsSoaSve(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float outMin[3], float outMax[3]) noexcept;
float maxDistSqSoaSve(const float* xs, const float* ys, const float* zs, std::size_t count,
                      float cx, float cy, float cz) noexcept;
void cullMeshletsBatchSve(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                          const float planes24[24], const float camPos[3],
                          std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

[[nodiscard]] KernelTable getKernelTable(CpuBackend requested = CpuBackend::automatic) noexcept;

} // namespace cyprisme::simd
