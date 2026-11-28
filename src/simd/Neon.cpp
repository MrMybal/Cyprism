#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_NEON) && CYPRISME_HAS_NEON
#include <arm_neon.h>
#include <cmath>

namespace cyprisme::simd {

void pointBoundsSoaNeon(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return;
    }
    if (count < 4) {
        pointBoundsSoaScalar(xs, ys, zs, count, outMin, outMax);
        return;
    }

    float32x4_t minX = vld1q_f32(xs);
    float32x4_t maxX = minX;
    float32x4_t minY = vld1q_f32(ys);
    float32x4_t maxY = minY;
    float32x4_t minZ = vld1q_f32(zs);
    float32x4_t maxZ = minZ;

    std::size_t i = 4;
    for (; i + 4 <= count; i += 4) {
        const float32x4_t vx = vld1q_f32(xs + i);
        const float32x4_t vy = vld1q_f32(ys + i);
        const float32x4_t vz = vld1q_f32(zs + i);
        minX = vminq_f32(minX, vx);
        maxX = vmaxq_f32(maxX, vx);
        minY = vminq_f32(minY, vy);
        maxY = vmaxq_f32(maxY, vy);
        minZ = vminq_f32(minZ, vz);
        maxZ = vmaxq_f32(maxZ, vz);
    }

    float tmpMinX[4], tmpMaxX[4], tmpMinY[4], tmpMaxY[4], tmpMinZ[4], tmpMaxZ[4];
    vst1q_f32(tmpMinX, minX);
    vst1q_f32(tmpMaxX, maxX);
    vst1q_f32(tmpMinY, minY);
    vst1q_f32(tmpMaxY, maxY);
    vst1q_f32(tmpMinZ, minZ);
    vst1q_f32(tmpMaxZ, maxZ);

    float rMinX = tmpMinX[0], rMaxX = tmpMaxX[0];
    float rMinY = tmpMinY[0], rMaxY = tmpMaxY[0];
    float rMinZ = tmpMinZ[0], rMaxZ = tmpMaxZ[0];
    for (int lane = 1; lane < 4; ++lane) {
        if (tmpMinX[lane] < rMinX) rMinX = tmpMinX[lane];
        if (tmpMaxX[lane] > rMaxX) rMaxX = tmpMaxX[lane];
        if (tmpMinY[lane] < rMinY) rMinY = tmpMinY[lane];
        if (tmpMaxY[lane] > rMaxY) rMaxY = tmpMaxY[lane];
        if (tmpMinZ[lane] < rMinZ) rMinZ = tmpMinZ[lane];
        if (tmpMaxZ[lane] > rMaxZ) rMaxZ = tmpMaxZ[lane];
    }

    for (; i < count; ++i) {
        if (xs[i] < rMinX) rMinX = xs[i];
        if (xs[i] > rMaxX) rMaxX = xs[i];
        if (ys[i] < rMinY) rMinY = ys[i];
        if (ys[i] > rMaxY) rMaxY = ys[i];
        if (zs[i] < rMinZ) rMinZ = zs[i];
        if (zs[i] > rMaxZ) rMaxZ = zs[i];
    }

    outMin[0] = rMinX;
    outMin[1] = rMinY;
    outMin[2] = rMinZ;
    outMax[0] = rMaxX;
    outMax[1] = rMaxY;
    outMax[2] = rMaxZ;
}

float maxDistSqSoaNeon(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return 0.0f;
    }
    if (count < 4) {
        return maxDistSqSoaScalar(xs, ys, zs, count, cx, cy, cz);
    }

    const float32x4_t vcx = vdupq_n_f32(cx);
    const float32x4_t vcy = vdupq_n_f32(cy);
    const float32x4_t vcz = vdupq_n_f32(cz);
    float32x4_t bestV = vdupq_n_f32(0.0f);

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        const float32x4_t dx = vsubq_f32(vld1q_f32(xs + i), vcx);
        const float32x4_t dy = vsubq_f32(vld1q_f32(ys + i), vcy);
        const float32x4_t dz = vsubq_f32(vld1q_f32(zs + i), vcz);
        const float32x4_t d2 =
            vaddq_f32(vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(dy, dy)), vmulq_f32(dz, dz));
        bestV = vmaxq_f32(bestV, d2);
    }

    float lanes[4];
    vst1q_f32(lanes, bestV);
    float best = lanes[0];
    for (int lane = 1; lane < 4; ++lane) {
        if (lanes[lane] > best) best = lanes[lane];
    }
    for (; i < count; ++i) {
        const float dx = xs[i] - cx;
        const float dy = ys[i] - cy;
        const float dz = zs[i] - cz;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > best) best = d2;
    }
    return best;
}

void cullMeshletsBatchNeon(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }

    const float32x4_t camX = vdupq_n_f32(camPos[0]);
    const float32x4_t camY = vdupq_n_f32(camPos[1]);
    const float32x4_t camZ = vdupq_n_f32(camPos[2]);
    const float32x4_t oneV = vdupq_n_f32(1.0f);

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        float cxA[4], cyA[4], czA[4], rA[4];
        float axA[4], ayA[4], azA[4], coA[4];
        for (int k = 0; k < 4; ++k) {
            cxA[k] = bounds[i + k].boundingSphere.x;
            cyA[k] = bounds[i + k].boundingSphere.y;
            czA[k] = bounds[i + k].boundingSphere.z;
            rA[k] = bounds[i + k].boundingSphere.w;
            axA[k] = bounds[i + k].normalCone.x;
            ayA[k] = bounds[i + k].normalCone.y;
            azA[k] = bounds[i + k].normalCone.z;
            coA[k] = bounds[i + k].normalCone.w;
        }
        const float32x4_t cx = vld1q_f32(cxA);
        const float32x4_t cy = vld1q_f32(cyA);
        const float32x4_t cz = vld1q_f32(czA);
        const float32x4_t r = vld1q_f32(rA);
        const float32x4_t negR = vnegq_f32(r);

        uint32x4_t vis = vdupq_n_u32(0xFFFFFFFFu);
        for (int p = 0; p < 6; ++p) {
            const float32x4_t px = vdupq_n_f32(planes24[p * 4 + 0]);
            const float32x4_t py = vdupq_n_f32(planes24[p * 4 + 1]);
            const float32x4_t pz = vdupq_n_f32(planes24[p * 4 + 2]);
            const float32x4_t pw = vdupq_n_f32(planes24[p * 4 + 3]);
            const float32x4_t dist =
                vaddq_f32(vaddq_f32(vmulq_f32(px, cx), vmulq_f32(py, cy)),
                          vaddq_f32(vmulq_f32(pz, cz), pw));
            vis = vandq_u32(vis, vcgeq_f32(dist, negR));
        }

        if (enableConeCull != 0u) {
            const float32x4_t ax = vld1q_f32(axA);
            const float32x4_t ay = vld1q_f32(ayA);
            const float32x4_t az = vld1q_f32(azA);
            const float32x4_t co = vld1q_f32(coA);
            const float32x4_t dx = vsubq_f32(cx, camX);
            const float32x4_t dy = vsubq_f32(cy, camY);
            const float32x4_t dz = vsubq_f32(cz, camZ);
            float distSqA[4];
            vst1q_f32(distSqA,
                      vaddq_f32(vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(dy, dy)),
                                vmulq_f32(dz, dz)));
            float distA[4] = {std::sqrt(distSqA[0]), std::sqrt(distSqA[1]), std::sqrt(distSqA[2]),
                              std::sqrt(distSqA[3])};
            const float32x4_t dist = vld1q_f32(distA);
            const float32x4_t dotV =
                vaddq_f32(vaddq_f32(vmulq_f32(dx, ax), vmulq_f32(dy, ay)), vmulq_f32(dz, az));
            const float32x4_t rhs = vaddq_f32(vmulq_f32(co, dist), r);
            const uint32x4_t validCone = vcltq_f32(co, oneV);
            const uint32x4_t culled = vandq_u32(validCone, vcgeq_f32(dotV, rhs));
            vis = vbicq_u32(vis, culled);
        }

        uint32_t outLanes[4];
        vst1q_u32(outLanes, vis);
        for (int k = 0; k < 4; ++k) {
            outMask[i + k] = (outLanes[k] != 0u) ? 1u : 0u;
        }
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
