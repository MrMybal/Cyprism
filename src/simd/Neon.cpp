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
