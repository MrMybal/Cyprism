#include "simd/SimdDispatch.h"

#include <cstring>

#if defined(CYPRISME_HAS_AVX512) && CYPRISME_HAS_AVX512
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

inline __mmask16 cmpLt(__m512 a, __m512 b) noexcept {
    return _mm512_cmp_ps_mask(a, b, _CMP_LT_OQ);
}
inline __mmask16 cmpGe(__m512 a, __m512 b) noexcept {
    return _mm512_cmp_ps_mask(a, b, _CMP_GE_OQ);
}
inline __mmask16 orMask(__mmask16 a, __mmask16 b) noexcept {
    return static_cast<__mmask16>(a | b);
}
inline __mmask16 andMask(__mmask16 a, __mmask16 b) noexcept {
    return static_cast<__mmask16>(a & b);
}
inline unsigned maskBits(__mmask16 m) noexcept {
    return static_cast<unsigned>(m);
}

// Loads the float4 at `first` (stride = one GpuMeshletBounds) for 16 consecutive meshlets and
// transposes them into 4 SoA registers (meshlet 4j+k lands in 128-bit lane j, element k).
inline void transposeFloat4x16(const float* first, __m512& x, __m512& y, __m512& z,
                               __m512& w) noexcept {
    constexpr std::size_t kStride = sizeof(gpu::GpuMeshletBounds) / sizeof(float);
    __m512 a[4];
    for (int k = 0; k < 4; ++k) {
        __m512 v = _mm512_castps128_ps512(_mm_loadu_ps(first + k * kStride));
        v = _mm512_insertf32x4(v, _mm_loadu_ps(first + (k + 4) * kStride), 1);
        v = _mm512_insertf32x4(v, _mm_loadu_ps(first + (k + 8) * kStride), 2);
        v = _mm512_insertf32x4(v, _mm_loadu_ps(first + (k + 12) * kStride), 3);
        a[k] = v;
    }
    const __m512 t0 = _mm512_unpacklo_ps(a[0], a[1]);
    const __m512 t1 = _mm512_unpacklo_ps(a[2], a[3]);
    const __m512 t2 = _mm512_unpackhi_ps(a[0], a[1]);
    const __m512 t3 = _mm512_unpackhi_ps(a[2], a[3]);
    x = _mm512_shuffle_ps(t0, t1, _MM_SHUFFLE(1, 0, 1, 0));
    y = _mm512_shuffle_ps(t0, t1, _MM_SHUFFLE(3, 2, 3, 2));
    z = _mm512_shuffle_ps(t2, t3, _MM_SHUFFLE(1, 0, 1, 0));
    w = _mm512_shuffle_ps(t2, t3, _MM_SHUFFLE(3, 2, 3, 2));
}

inline float hminAvx512(__m512 v) noexcept {
    const __m256 lo = _mm512_castps512_ps256(v);
    const __m256 hi = _mm512_extractf32x8_ps(v, 1);
    const __m256 m256 = _mm256_min_ps(lo, hi);
    const __m128 m128 = _mm_min_ps(_mm256_castps256_ps128(m256), _mm256_extractf128_ps(m256, 1));
    __m128 shuf = _mm_shuffle_ps(m128, m128, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 m = _mm_min_ps(m128, shuf);
    shuf = _mm_movehl_ps(shuf, m);
    m = _mm_min_ss(m, shuf);
    return _mm_cvtss_f32(m);
}

inline float hmaxAvx512(__m512 v) noexcept {
    const __m256 lo = _mm512_castps512_ps256(v);
    const __m256 hi = _mm512_extractf32x8_ps(v, 1);
    const __m256 m256 = _mm256_max_ps(lo, hi);
    const __m128 m128 = _mm_max_ps(_mm256_castps256_ps128(m256), _mm256_extractf128_ps(m256, 1));
    __m128 shuf = _mm_shuffle_ps(m128, m128, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 m = _mm_max_ps(m128, shuf);
    shuf = _mm_movehl_ps(shuf, m);
    m = _mm_max_ss(m, shuf);
    return _mm_cvtss_f32(m);
}

} // namespace

void pointBoundsSoaAvx512(const float* xs, const float* ys, const float* zs, std::size_t count,
                          float outMin[3], float outMax[3]) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return;
    }
    if (count < 16) {
        pointBoundsSoaScalar(xs, ys, zs, count, outMin, outMax);
        return;
    }

    __m512 minX = _mm512_loadu_ps(xs);
    __m512 maxX = minX;
    __m512 minY = _mm512_loadu_ps(ys);
    __m512 maxY = minY;
    __m512 minZ = _mm512_loadu_ps(zs);
    __m512 maxZ = minZ;

    std::size_t i = 16;
    for (; i + 16 <= count; i += 16) {
        const __m512 vx = _mm512_loadu_ps(xs + i);
        const __m512 vy = _mm512_loadu_ps(ys + i);
        const __m512 vz = _mm512_loadu_ps(zs + i);
        minX = _mm512_min_ps(vx, minX);
        maxX = _mm512_max_ps(vx, maxX);
        minY = _mm512_min_ps(vy, minY);
        maxY = _mm512_max_ps(vy, maxY);
        minZ = _mm512_min_ps(vz, minZ);
        maxZ = _mm512_max_ps(vz, maxZ);
    }

    float rMinX = hminAvx512(minX), rMaxX = hmaxAvx512(maxX);
    float rMinY = hminAvx512(minY), rMaxY = hmaxAvx512(maxY);
    float rMinZ = hminAvx512(minZ), rMaxZ = hmaxAvx512(maxZ);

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

float maxDistSqSoaAvx512(const float* xs, const float* ys, const float* zs, std::size_t count,
                         float cx, float cy, float cz) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return 0.0f;
    }
    if (count < 16) {
        return maxDistSqSoaScalar(xs, ys, zs, count, cx, cy, cz);
    }

    const __m512 vcx = _mm512_set1_ps(cx);
    const __m512 vcy = _mm512_set1_ps(cy);
    const __m512 vcz = _mm512_set1_ps(cz);
    __m512 bestV = _mm512_setzero_ps();

    std::size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        const __m512 dx = _mm512_sub_ps(_mm512_loadu_ps(xs + i), vcx);
        const __m512 dy = _mm512_sub_ps(_mm512_loadu_ps(ys + i), vcy);
        const __m512 dz = _mm512_sub_ps(_mm512_loadu_ps(zs + i), vcz);
        const __m512 d2 = _mm512_add_ps(
            _mm512_add_ps(_mm512_mul_ps(dx, dx), _mm512_mul_ps(dy, dy)), _mm512_mul_ps(dz, dz));
        bestV = _mm512_max_ps(d2, bestV);
    }

    float best = hmaxAvx512(bestV);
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

void cullMeshletsBatchAvx512(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                           const float planes24[24], const float camPos[3],
                           std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }

    const __m512 camX = _mm512_set1_ps(camPos[0]);
    const __m512 camY = _mm512_set1_ps(camPos[1]);
    const __m512 camZ = _mm512_set1_ps(camPos[2]);
    const __m512 oneV = _mm512_set1_ps(1.0f);
    const __m512 zeroV = _mm512_setzero_ps();
    __m512 pl[6][4];
    for (int p = 0; p < 6; ++p) {
        for (int c = 0; c < 4; ++c) {
            pl[p][c] = _mm512_set1_ps(planes24[p * 4 + c]);
        }
    }

    std::size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        // AoS -> SoA with in-register transposes (no stack round-trip / store-forwarding stalls).
        __m512 cx, cy, cz, r;
        transposeFloat4x16(&bounds[i].boundingSphere.x, cx, cy, cz, r);
        const __m512 negR = _mm512_sub_ps(zeroV, r);

        // Same operation order and predicate as the scalar reference: culled iff dist < -r.
        __mmask16 culled = __mmask16{0};
        for (int p = 0; p < 6; ++p) {
            __m512 dist = _mm512_add_ps(_mm512_mul_ps(pl[p][0], cx), _mm512_mul_ps(pl[p][1], cy));
            dist = _mm512_add_ps(dist, _mm512_mul_ps(pl[p][2], cz));
            dist = _mm512_add_ps(dist, pl[p][3]);
            culled = orMask(culled, cmpLt(dist, negR));
        }

        if (enableConeCull != 0u && maskBits(culled) != 0xFFFFu) {
            __m512 ax, ay, az, co;
            transposeFloat4x16(&bounds[i].normalCone.x, ax, ay, az, co);
            const __m512 dx = _mm512_sub_ps(cx, camX);
            const __m512 dy = _mm512_sub_ps(cy, camY);
            const __m512 dz = _mm512_sub_ps(cz, camZ);
            const __m512 dist = _mm512_sqrt_ps(_mm512_add_ps(
                _mm512_add_ps(_mm512_mul_ps(dx, dx), _mm512_mul_ps(dy, dy)), _mm512_mul_ps(dz, dz)));
            const __m512 dotV = _mm512_add_ps(
                _mm512_add_ps(_mm512_mul_ps(dx, ax), _mm512_mul_ps(dy, ay)), _mm512_mul_ps(dz, az));
            const __m512 rhs = _mm512_add_ps(_mm512_mul_ps(co, dist), r);
            culled = orMask(culled, andMask(cmpLt(co, oneV), cmpGe(dotV, rhs)));
        }

        storeMaskBytes(outMask + i, static_cast<unsigned>(~maskBits(culled)) & 0xFFFFu, 16);
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
