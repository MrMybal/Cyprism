#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_SVE) && CYPRISME_HAS_SVE
#include <arm_sve.h>

namespace cyprisme::simd {

void cullMeshletsBatchSve(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                          const float planes24[24], const float camPos[3],
                          std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }

    const std::size_t vl = svcntw();
    const svfloat32_t camX = svdup_n_f32(camPos[0]);
    const svfloat32_t camY = svdup_n_f32(camPos[1]);
    const svfloat32_t camZ = svdup_n_f32(camPos[2]);
    const svfloat32_t oneV = svdup_n_f32(1.0f);

    // Gather/scatter offsets for AoS GpuMeshletBounds (32 bytes = 8 floats stride)
    const svuint32_t idxBase = svmul_n_u32_x(svptrue_b32(), svindex_u32(0u, 1u), 32u);
    const auto* byteBase = reinterpret_cast<const std::uint8_t*>(bounds);

    for (std::size_t i = 0; i < count; i += vl) {
        const svbool_t pg = svwhilelt_b32(i, count);
        const auto* chunkBase = byteBase + i * 32u;

        const svfloat32_t cx = svld1_gather_u32offset_f32(
            pg, reinterpret_cast<const float*>(chunkBase + 0), idxBase);
        const svfloat32_t cy = svld1_gather_u32offset_f32(
            pg, reinterpret_cast<const float*>(chunkBase + 4), idxBase);
        const svfloat32_t cz = svld1_gather_u32offset_f32(
            pg, reinterpret_cast<const float*>(chunkBase + 8), idxBase);
        const svfloat32_t r = svld1_gather_u32offset_f32(
            pg, reinterpret_cast<const float*>(chunkBase + 12), idxBase);
        const svfloat32_t negR = svneg_f32_x(pg, r);

        svbool_t vis = pg;
        for (int p = 0; p < 6; ++p) {
            const svfloat32_t px = svdup_n_f32(planes24[p * 4 + 0]);
            const svfloat32_t py = svdup_n_f32(planes24[p * 4 + 1]);
            const svfloat32_t pz = svdup_n_f32(planes24[p * 4 + 2]);
            const svfloat32_t pw = svdup_n_f32(planes24[p * 4 + 3]);
            // Same operation order and predicate as the scalar reference: culled iff dist < -r.
            svfloat32_t dist =
                svadd_f32_x(pg, svmul_f32_x(pg, px, cx), svmul_f32_x(pg, py, cy));
            dist = svadd_f32_x(pg, dist, svmul_f32_x(pg, pz, cz));
            dist = svadd_f32_x(pg, dist, pw);
            vis = svbic_b_z(pg, vis, svcmplt_f32(pg, dist, negR));
        }

        if (enableConeCull != 0u) {
            const svfloat32_t ax = svld1_gather_u32offset_f32(
                pg, reinterpret_cast<const float*>(chunkBase + 16), idxBase);
            const svfloat32_t ay = svld1_gather_u32offset_f32(
                pg, reinterpret_cast<const float*>(chunkBase + 20), idxBase);
            const svfloat32_t az = svld1_gather_u32offset_f32(
                pg, reinterpret_cast<const float*>(chunkBase + 24), idxBase);
            const svfloat32_t co = svld1_gather_u32offset_f32(
                pg, reinterpret_cast<const float*>(chunkBase + 28), idxBase);

            const svfloat32_t dx = svsub_f32_x(pg, cx, camX);
            const svfloat32_t dy = svsub_f32_x(pg, cy, camY);
            const svfloat32_t dz = svsub_f32_x(pg, cz, camZ);
            const svfloat32_t dist = svsqrt_f32_x(
                pg, svadd_f32_x(pg, svadd_f32_x(pg, svmul_f32_x(pg, dx, dx), svmul_f32_x(pg, dy, dy)),
                                svmul_f32_x(pg, dz, dz)));
            const svfloat32_t dotV = svadd_f32_x(
                pg, svadd_f32_x(pg, svmul_f32_x(pg, dx, ax), svmul_f32_x(pg, dy, ay)),
                svmul_f32_x(pg, dz, az));
            const svfloat32_t rhs = svadd_f32_x(pg, svmul_f32_x(pg, co, dist), r);
            const svbool_t validCone = svcmplt_f32(pg, co, oneV);
            const svbool_t culled = svand_b_z(pg, validCone, svcmpge_f32(pg, dotV, rhs));
            vis = svbic_b_z(pg, vis, culled);
        }

        const svuint32_t mask32 = svsel_u32(vis, svdup_n_u32(1u), svdup_n_u32(0u));
        svst1b_u32(pg, outMask + i, mask32);
    }
}

} // namespace cyprisme::simd
#endif
