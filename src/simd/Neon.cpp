#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_NEON) && CYPRISME_HAS_NEON
#include <arm_neon.h>
#include <cmath>
#include <cstring>

#if defined(__aarch64__) || defined(_M_ARM64)
#define CYPRISME_NEON_MIN(a, b) vminnmq_f32(a, b)
#define CYPRISME_NEON_MAX(a, b) vmaxnmq_f32(a, b)
#else
// AArch32 has no vminnm/vmaxnm: keep the accumulator `b` when the new value `a` is NaN, which is
// the x86 `_mm_min_ps(a, b)` / `_mm_max_ps(a, b)` behaviour used by the other backends.
#define CYPRISME_NEON_MIN(a, b) vbslq_f32(vcltq_f32(a, b), a, b)
#define CYPRISME_NEON_MAX(a, b) vbslq_f32(vcgtq_f32(a, b), a, b)
#endif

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
        minX = CYPRISME_NEON_MIN(vx, minX);
        maxX = CYPRISME_NEON_MAX(vx, maxX);
        minY = CYPRISME_NEON_MIN(vy, minY);
        maxY = CYPRISME_NEON_MAX(vy, maxY);
        minZ = CYPRISME_NEON_MIN(vz, minZ);
        maxZ = CYPRISME_NEON_MAX(vz, maxZ);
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
        bestV = CYPRISME_NEON_MAX(d2, bestV);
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

namespace {

// Loads the float4 at `first` (stride = one GpuMeshletBounds) for 4 consecutive meshlets and
// transposes them into 4 SoA registers (AArch32 + AArch64 compatible).
inline void transposeFloat4x4(const float* first, float32x4_t& x, float32x4_t& y,
                              float32x4_t& z, float32x4_t& w) noexcept {
    constexpr std::size_t kStride = sizeof(gpu::GpuMeshletBounds) / sizeof(float);
    const float32x4x2_t t01 = vtrnq_f32(vld1q_f32(first), vld1q_f32(first + kStride));
    const float32x4x2_t t23 =
        vtrnq_f32(vld1q_f32(first + 2 * kStride), vld1q_f32(first + 3 * kStride));
    x = vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0]));
    y = vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1]));
    z = vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0]));
    w = vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1]));
}

inline float32x4_t sqrtQ(float32x4_t v) noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
    return vsqrtq_f32(v);
#else
    float a[4];
    vst1q_f32(a, v);
    a[0] = std::sqrt(a[0]);
    a[1] = std::sqrt(a[1]);
    a[2] = std::sqrt(a[2]);
    a[3] = std::sqrt(a[3]);
    return vld1q_f32(a);
#endif
}

} // namespace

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
    float32x4_t pl[6][4];
    for (int p = 0; p < 6; ++p) {
        for (int c = 0; c < 4; ++c) {
            pl[p][c] = vdupq_n_f32(planes24[p * 4 + c]);
        }
    }

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        float32x4_t cx, cy, cz, r;
        transposeFloat4x4(&bounds[i].boundingSphere.x, cx, cy, cz, r);
        const float32x4_t negR = vnegq_f32(r);

        // Same operation order and predicate as the scalar reference: culled iff dist < -r.
        uint32x4_t culled = vdupq_n_u32(0u);
        for (int p = 0; p < 6; ++p) {
            float32x4_t dist = vaddq_f32(vmulq_f32(pl[p][0], cx), vmulq_f32(pl[p][1], cy));
            dist = vaddq_f32(dist, vmulq_f32(pl[p][2], cz));
            dist = vaddq_f32(dist, pl[p][3]);
            culled = vorrq_u32(culled, vcltq_f32(dist, negR));
        }

        if (enableConeCull != 0u) {
            float32x4_t ax, ay, az, co;
            transposeFloat4x4(&bounds[i].normalCone.x, ax, ay, az, co);
            const float32x4_t dx = vsubq_f32(cx, camX);
            const float32x4_t dy = vsubq_f32(cy, camY);
            const float32x4_t dz = vsubq_f32(cz, camZ);
            const float32x4_t dist = sqrtQ(
                vaddq_f32(vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(dy, dy)), vmulq_f32(dz, dz)));
            const float32x4_t dotV =
                vaddq_f32(vaddq_f32(vmulq_f32(dx, ax), vmulq_f32(dy, ay)), vmulq_f32(dz, az));
            const float32x4_t rhs = vaddq_f32(vmulq_f32(co, dist), r);
            culled = vorrq_u32(culled, vandq_u32(vcltq_f32(co, oneV), vcgeq_f32(dotV, rhs)));
        }

        // Narrow the 4 lane masks to 4 bytes of 0/1.
        const uint16x4_t vis16 = vmovn_u32(vmvnq_u32(culled));
        const uint8x8_t vis8 = vand_u8(vmovn_u16(vcombine_u16(vis16, vis16)), vdup_n_u8(1u));
        const std::uint32_t packed = vget_lane_u32(vreinterpret_u32_u8(vis8), 0);
        std::memcpy(outMask + i, &packed, sizeof(packed));
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
