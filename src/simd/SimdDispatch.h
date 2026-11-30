#pragma once

#include "cyprisme/core/Cpu.h"
#include "cyprisme/shared/GpuMeshlet.h"
#include <cstddef>
#include <cstdint>

namespace cyprisme::simd {



/// Batch frustum + optional normal-cone culling over `GpuMeshletBounds`.
/// `planes24` stores 6 planes as `(nx, ny, nz, d)`. Writes 1 (visible) or 0 (culled) to `outMask`.
using CullMeshletsBatchFn = void (*)(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                                     const float planes24[24], const float camPos[3],
                                     std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;

struct KernelTable {
    CullMeshletsBatchFn cullMeshletsBatch = nullptr;
};

void cullMeshletsBatchScalar(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                             const float planes24[24], const float camPos[3],
                             std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;

#if defined(CYPRISME_HAS_SSE2) && CYPRISME_HAS_SSE2
void cullMeshletsBatchSse2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_AVX2) && CYPRISME_HAS_AVX2
void cullMeshletsBatchAvx2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_AVX512) && CYPRISME_HAS_AVX512
void cullMeshletsBatchAvx512(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                             const float planes24[24], const float camPos[3],
                             std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_NEON) && CYPRISME_HAS_NEON
void cullMeshletsBatchNeon(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

#if defined(CYPRISME_HAS_SVE) && CYPRISME_HAS_SVE
void cullMeshletsBatchSve(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                          const float planes24[24], const float camPos[3],
                          std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept;
#endif

[[nodiscard]] KernelTable getKernelTable(CpuBackend requested = CpuBackend::automatic) noexcept;

} // namespace cyprisme::simd
