#include "simd/SimdDispatch.h"

namespace cyprisme::simd {

namespace {

KernelTable buildKernelTable(CpuBackend active) noexcept {
    KernelTable table{};
    table.pointBoundsSoa = &pointBoundsSoaScalar;
    table.maxDistSqSoa = &maxDistSqSoaScalar;
    table.cullMeshletsBatch = &cullMeshletsBatchScalar;

    switch (active) {
#if defined(CYPRISME_HAS_AVX512) && CYPRISME_HAS_AVX512
    case CpuBackend::avx512:
        table.pointBoundsSoa = &pointBoundsSoaAvx512;
        table.maxDistSqSoa = &maxDistSqSoaAvx512;
        table.cullMeshletsBatch = &cullMeshletsBatchAvx512;
        break;
#endif
#if defined(CYPRISME_HAS_AVX2) && CYPRISME_HAS_AVX2
    case CpuBackend::avx2:
        table.pointBoundsSoa = &pointBoundsSoaAvx2;
        table.maxDistSqSoa = &maxDistSqSoaAvx2;
        table.cullMeshletsBatch = &cullMeshletsBatchAvx2;
        break;
#endif
#if defined(CYPRISME_HAS_SSE2) && CYPRISME_HAS_SSE2
    case CpuBackend::sse2:
        table.pointBoundsSoa = &pointBoundsSoaSse2;
        table.maxDistSqSoa = &maxDistSqSoaSse2;
        table.cullMeshletsBatch = &cullMeshletsBatchSse2;
        break;
#endif
#if defined(CYPRISME_HAS_SVE) && CYPRISME_HAS_SVE
    case CpuBackend::sve:
        table.pointBoundsSoa = &pointBoundsSoaSve;
        table.maxDistSqSoa = &maxDistSqSoaSve;
        table.cullMeshletsBatch = &cullMeshletsBatchSve;
        break;
#endif
#if defined(CYPRISME_HAS_NEON) && CYPRISME_HAS_NEON
    case CpuBackend::neon:
        table.pointBoundsSoa = &pointBoundsSoaNeon;
        table.maxDistSqSoa = &maxDistSqSoaNeon;
        table.cullMeshletsBatch = &cullMeshletsBatchNeon;
        break;
#endif
    case CpuBackend::scalar:
    default:
        break;
    }

    return table;
}

constexpr std::size_t kBackendSlots = static_cast<std::size_t>(CpuBackend::sve) + 1u;

struct KernelTableCache {
    KernelTable tables[kBackendSlots]{};
    KernelTableCache() noexcept {
        for (std::size_t i = 0; i < kBackendSlots; ++i) {
            tables[i] = buildKernelTable(resolveBackend(static_cast<CpuBackend>(i)));
        }
    }
};

} // namespace

KernelTable getKernelTable(CpuBackend requested) noexcept {
    // Resolved once per process; hot paths (refit/cull per page) only pay an array lookup.
    static const KernelTableCache cache;
    const auto slot = static_cast<std::size_t>(requested);
    return slot < kBackendSlots ? cache.tables[slot] : cache.tables[0];
}

} // namespace cyprisme::simd
