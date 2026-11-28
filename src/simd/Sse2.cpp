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

inline float hminSse(__m128 v) noexcept {
    __m128 shuf = _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 mins = _mm_min_ps(v, shuf);
    shuf = _mm_movehl_ps(shuf, mins);
    mins = _mm_min_ss(mins, shuf);
    return _mm_cvtss_f32(mins);
}

inline float hmaxSse(__m128 v) noexcept {
    __m128 shuf = _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 maxs = _mm_max_ps(v, shuf);
    shuf = _mm_movehl_ps(shuf, maxs);
    maxs = _mm_max_ss(maxs, shuf);
    return _mm_cvtss_f32(maxs);
}

} // namespace

void pointBoundsSoaSse2(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return;
    }
    if (count < 4) {
        pointBoundsSoaScalar(xs, ys, zs, count, outMin, outMax);
        return;
    }

    __m128 minX = _mm_loadu_ps(xs);
    __m128 maxX = minX;
    __m128 minY = _mm_loadu_ps(ys);
    __m128 maxY = minY;
    __m128 minZ = _mm_loadu_ps(zs);
    __m128 maxZ = minZ;

    std::size_t i = 4;
    for (; i + 4 <= count; i += 4) {
        const __m128 vx = _mm_loadu_ps(xs + i);
        const __m128 vy = _mm_loadu_ps(ys + i);
        const __m128 vz = _mm_loadu_ps(zs + i);
        minX = _mm_min_ps(vx, minX);
        maxX = _mm_max_ps(vx, maxX);
        minY = _mm_min_ps(vy, minY);
        maxY = _mm_max_ps(vy, maxY);
        minZ = _mm_min_ps(vz, minZ);
        maxZ = _mm_max_ps(vz, maxZ);
    }

    float rMinX = hminSse(minX), rMaxX = hmaxSse(maxX);
    float rMinY = hminSse(minY), rMaxY = hmaxSse(maxY);
    float rMinZ = hminSse(minZ), rMaxZ = hmaxSse(maxZ);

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

float maxDistSqSoaSse2(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return 0.0f;
    }
    if (count < 4) {
        return maxDistSqSoaScalar(xs, ys, zs, count, cx, cy, cz);
    }

    const __m128 vcx = _mm_set1_ps(cx);
    const __m128 vcy = _mm_set1_ps(cy);
    const __m128 vcz = _mm_set1_ps(cz);
    __m128 bestV = _mm_setzero_ps();

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        const __m128 dx = _mm_sub_ps(_mm_loadu_ps(xs + i), vcx);
        const __m128 dy = _mm_sub_ps(_mm_loadu_ps(ys + i), vcy);
        const __m128 dz = _mm_sub_ps(_mm_loadu_ps(zs + i), vcz);
        const __m128 d2 =
            _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));
        bestV = _mm_max_ps(d2, bestV);
    }

    float best = hmaxSse(bestV);
    for (; i < count; ++i) {
        const float dx = xs[i] - cx;
        const float dy = ys[i] - cy;
        const float dz = zs[i] - cz;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > best) {
            best = d2;
        }
    }
    return best;
}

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
