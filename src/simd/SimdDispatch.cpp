#include "simd/SimdDispatch.h"

namespace cyprisme::simd {

KernelTable getKernelTable(CpuBackend requested) noexcept {
    const CpuBackend active = resolveBackend(requested);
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

} // namespace cyprisme::simd
