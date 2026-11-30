#include "simd/SimdDispatch.h"

#include <cstring>

#if defined(CYPRISME_HAS_SSE2) && CYPRISME_HAS_SSE2
#include <cmath>
#include <emmintrin.h>

namespace cyprisme::simd {
namespace {

// Expands 4 visibility bits into 4 bytes of 0/1 (little-endian byte order).
constexpr std::uint32_t kNibbleToBytes[16] = {
    0x00000000u, 0x00000001u, 0x00000100u, 0x00000101u, 0x00010000u, 0x00010001u,
    0x00010100u, 0x00010101u, 0x01000000u, 0x01000001u, 0x01000100u, 0x01000101u,
    0x01010000u, 0x01010001u, 0x01010100u, 0x01010101u,
};

inline void storeMaskBytes(std::uint8_t* dst, unsigned bits, int count) noexcept {
    for (int k = 0; k < count; k += 4) {
        const std::uint32_t v = kNibbleToBytes[(bits >> k) & 0xFu];
        std::memcpy(dst + k, &v, sizeof(v));
    }
}

// Loads the float4 at `first` (stride = one GpuMeshletBounds) for 4 consecutive meshlets and
// transposes them into 4 SoA registers.
inline void transposeFloat4x4(const float* first, __m128& x, __m128& y, __m128& z,
                              __m128& w) noexcept {
    constexpr std::size_t kStride = sizeof(gpu::GpuMeshletBounds) / sizeof(float);
    x = _mm_loadu_ps(first);
    y = _mm_loadu_ps(first + kStride);
    z = _mm_loadu_ps(first + 2 * kStride);
    w = _mm_loadu_ps(first + 3 * kStride);
    _MM_TRANSPOSE4_PS(x, y, z, w);
}

} // namespace

void cullMeshletsBatchSse2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }

    const __m128 camX = _mm_set1_ps(camPos[0]);
    const __m128 camY = _mm_set1_ps(camPos[1]);
    const __m128 camZ = _mm_set1_ps(camPos[2]);
    const __m128 oneV = _mm_set1_ps(1.0f);
    const __m128 zeroV = _mm_setzero_ps();
    __m128 pl[6][4];
    for (int p = 0; p < 6; ++p) {
        for (int c = 0; c < 4; ++c) {
            pl[p][c] = _mm_set1_ps(planes24[p * 4 + c]);
        }
    }

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        // AoS -> SoA with in-register transposes (no stack round-trip / store-forwarding stalls).
        __m128 cx, cy, cz, r;
        transposeFloat4x4(&bounds[i].boundingSphere.x, cx, cy, cz, r);
        const __m128 negR = _mm_sub_ps(zeroV, r);

        // Same operation order and predicate as the scalar reference: culled iff dist < -r.
        __m128 culled = _mm_setzero_ps();
        for (int p = 0; p < 6; ++p) {
            __m128 dist = _mm_add_ps(_mm_mul_ps(pl[p][0], cx), _mm_mul_ps(pl[p][1], cy));
            dist = _mm_add_ps(dist, _mm_mul_ps(pl[p][2], cz));
            dist = _mm_add_ps(dist, pl[p][3]);
            culled = _mm_or_ps(culled, _mm_cmplt_ps(dist, negR));
        }

        if (enableConeCull != 0u && _mm_movemask_ps(culled) != 0xFu) {
            __m128 ax, ay, az, co;
            transposeFloat4x4(&bounds[i].normalCone.x, ax, ay, az, co);
            const __m128 dx = _mm_sub_ps(cx, camX);
            const __m128 dy = _mm_sub_ps(cy, camY);
            const __m128 dz = _mm_sub_ps(cz, camZ);
            const __m128 dist = _mm_sqrt_ps(_mm_add_ps(
                _mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz)));
            const __m128 dotV = _mm_add_ps(
                _mm_add_ps(_mm_mul_ps(dx, ax), _mm_mul_ps(dy, ay)), _mm_mul_ps(dz, az));
            const __m128 rhs = _mm_add_ps(_mm_mul_ps(co, dist), r);
            culled = _mm_or_ps(culled, _mm_and_ps(_mm_cmplt_ps(co, oneV), _mm_cmpge_ps(dotV, rhs)));
        }

        storeMaskBytes(outMask + i, static_cast<unsigned>(~_mm_movemask_ps(culled)) & 0xFu, 4);
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
