#include "simd/SimdDispatch.h"

#include <cstring>

#if defined(CYPRISME_HAS_AVX2) && CYPRISME_HAS_AVX2
#include <immintrin.h>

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

inline __m256 cmpLt(__m256 a, __m256 b) noexcept {
    return _mm256_cmp_ps(a, b, _CMP_LT_OQ);
}
inline __m256 cmpGe(__m256 a, __m256 b) noexcept {
    return _mm256_cmp_ps(a, b, _CMP_GE_OQ);
}

// Loads the float4 at `first` (stride = one GpuMeshletBounds) for 8 consecutive meshlets and
// transposes them into 4 SoA registers (meshlets 0..3 in the low lane, 4..7 in the high one).
inline void transposeFloat4x8(const float* first, __m256& x, __m256& y, __m256& z,
                              __m256& w) noexcept {
    constexpr std::size_t kStride = sizeof(gpu::GpuMeshletBounds) / sizeof(float);
    __m256 a[4];
    for (int k = 0; k < 4; ++k) {
        a[k] = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(first + k * kStride)),
                                    _mm_loadu_ps(first + (k + 4) * kStride), 1);
    }
    const __m256 t0 = _mm256_unpacklo_ps(a[0], a[1]);
    const __m256 t1 = _mm256_unpacklo_ps(a[2], a[3]);
    const __m256 t2 = _mm256_unpackhi_ps(a[0], a[1]);
    const __m256 t3 = _mm256_unpackhi_ps(a[2], a[3]);
    x = _mm256_shuffle_ps(t0, t1, _MM_SHUFFLE(1, 0, 1, 0));
    y = _mm256_shuffle_ps(t0, t1, _MM_SHUFFLE(3, 2, 3, 2));
    z = _mm256_shuffle_ps(t2, t3, _MM_SHUFFLE(1, 0, 1, 0));
    w = _mm256_shuffle_ps(t2, t3, _MM_SHUFFLE(3, 2, 3, 2));
}

inline float hminAvx(__m256 v) noexcept {
    const __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 m = _mm_min_ps(lo, hi);
    __m128 shuf = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    m = _mm_min_ps(shuf, m);
    shuf = _mm_movehl_ps(shuf, m);
    m = _mm_min_ss(m, shuf);
    return _mm_cvtss_f32(m);
}

inline float hmaxAvx(__m256 v) noexcept {
    const __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 m = _mm_max_ps(lo, hi);
    __m128 shuf = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    m = _mm_max_ps(shuf, m);
    shuf = _mm_movehl_ps(shuf, m);
    m = _mm_max_ss(m, shuf);
    return _mm_cvtss_f32(m);
}

} // namespace

void pointBoundsSoaAvx2(const float* xs, const float* ys, const float* zs, std::size_t count,
                        float outMin[3], float outMax[3]) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return;
    }
    if (count < 8) {
        pointBoundsSoaScalar(xs, ys, zs, count, outMin, outMax);
        return;
    }

    __m256 minX = _mm256_loadu_ps(xs);
    __m256 maxX = minX;
    __m256 minY = _mm256_loadu_ps(ys);
    __m256 maxY = minY;
    __m256 minZ = _mm256_loadu_ps(zs);
    __m256 maxZ = minZ;

    std::size_t i = 8;
    for (; i + 8 <= count; i += 8) {
        const __m256 vx = _mm256_loadu_ps(xs + i);
        const __m256 vy = _mm256_loadu_ps(ys + i);
        const __m256 vz = _mm256_loadu_ps(zs + i);
        minX = _mm256_min_ps(vx, minX);
        maxX = _mm256_max_ps(vx, maxX);
        minY = _mm256_min_ps(vy, minY);
        maxY = _mm256_max_ps(vy, maxY);
        minZ = _mm256_min_ps(vz, minZ);
        maxZ = _mm256_max_ps(vz, maxZ);
    }

    float rMinX = hminAvx(minX), rMaxX = hmaxAvx(maxX);
    float rMinY = hminAvx(minY), rMaxY = hmaxAvx(maxY);
    float rMinZ = hminAvx(minZ), rMaxZ = hmaxAvx(maxZ);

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

float maxDistSqSoaAvx2(const float* xs, const float* ys, const float* zs, std::size_t count,
                       float cx, float cy, float cz) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return 0.0f;
    }
    if (count < 8) {
        return maxDistSqSoaScalar(xs, ys, zs, count, cx, cy, cz);
    }

    const __m256 vcx = _mm256_set1_ps(cx);
    const __m256 vcy = _mm256_set1_ps(cy);
    const __m256 vcz = _mm256_set1_ps(cz);
    __m256 bestV = _mm256_setzero_ps();

    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        const __m256 dx = _mm256_sub_ps(_mm256_loadu_ps(xs + i), vcx);
        const __m256 dy = _mm256_sub_ps(_mm256_loadu_ps(ys + i), vcy);
        const __m256 dz = _mm256_sub_ps(_mm256_loadu_ps(zs + i), vcz);
        const __m256 d2 = _mm256_add_ps(
            _mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy)), _mm256_mul_ps(dz, dz));
        bestV = _mm256_max_ps(d2, bestV);
    }

    float best = hmaxAvx(bestV);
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

void cullMeshletsBatchAvx2(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }

    const __m256 camX = _mm256_set1_ps(camPos[0]);
    const __m256 camY = _mm256_set1_ps(camPos[1]);
    const __m256 camZ = _mm256_set1_ps(camPos[2]);
    const __m256 oneV = _mm256_set1_ps(1.0f);
    const __m256 zeroV = _mm256_setzero_ps();
    __m256 pl[6][4];
    for (int p = 0; p < 6; ++p) {
        for (int c = 0; c < 4; ++c) {
            pl[p][c] = _mm256_set1_ps(planes24[p * 4 + c]);
        }
    }

    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        // AoS -> SoA with in-register transposes (no stack round-trip / store-forwarding stalls).
        __m256 cx, cy, cz, r;
        transposeFloat4x8(&bounds[i].boundingSphere.x, cx, cy, cz, r);
        const __m256 negR = _mm256_sub_ps(zeroV, r);

        // Same operation order and predicate as the scalar reference: culled iff dist < -r.
        __m256 culled = _mm256_setzero_ps();
        for (int p = 0; p < 6; ++p) {
            __m256 dist = _mm256_add_ps(_mm256_mul_ps(pl[p][0], cx), _mm256_mul_ps(pl[p][1], cy));
            dist = _mm256_add_ps(dist, _mm256_mul_ps(pl[p][2], cz));
            dist = _mm256_add_ps(dist, pl[p][3]);
            culled = _mm256_or_ps(culled, cmpLt(dist, negR));
        }

        if (enableConeCull != 0u && _mm256_movemask_ps(culled) != 0xFFu) {
            __m256 ax, ay, az, co;
            transposeFloat4x8(&bounds[i].normalCone.x, ax, ay, az, co);
            const __m256 dx = _mm256_sub_ps(cx, camX);
            const __m256 dy = _mm256_sub_ps(cy, camY);
            const __m256 dz = _mm256_sub_ps(cz, camZ);
            const __m256 dist = _mm256_sqrt_ps(_mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy)), _mm256_mul_ps(dz, dz)));
            const __m256 dotV = _mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(dx, ax), _mm256_mul_ps(dy, ay)), _mm256_mul_ps(dz, az));
            const __m256 rhs = _mm256_add_ps(_mm256_mul_ps(co, dist), r);
            culled = _mm256_or_ps(culled, _mm256_and_ps(cmpLt(co, oneV), cmpGe(dotV, rhs)));
        }

        storeMaskBytes(outMask + i, static_cast<unsigned>(~_mm256_movemask_ps(culled)) & 0xFFu, 8);
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
