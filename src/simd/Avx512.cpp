#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_AVX512) && CYPRISME_HAS_AVX512
#include <immintrin.h>

namespace cyprisme::simd {
namespace {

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
        minX = _mm512_min_ps(minX, vx);
        maxX = _mm512_max_ps(maxX, vx);
        minY = _mm512_min_ps(minY, vy);
        maxY = _mm512_max_ps(maxY, vy);
        minZ = _mm512_min_ps(minZ, vz);
        maxZ = _mm512_max_ps(maxZ, vz);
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
        bestV = _mm512_max_ps(bestV, d2);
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

    std::size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        alignas(64) float cxA[16], cyA[16], czA[16], rA[16];
        alignas(64) float axA[16], ayA[16], azA[16], coA[16];
        for (int k = 0; k < 16; ++k) {
            cxA[k] = bounds[i + k].boundingSphere.x;
            cyA[k] = bounds[i + k].boundingSphere.y;
            czA[k] = bounds[i + k].boundingSphere.z;
            rA[k] = bounds[i + k].boundingSphere.w;
            axA[k] = bounds[i + k].normalCone.x;
            ayA[k] = bounds[i + k].normalCone.y;
            azA[k] = bounds[i + k].normalCone.z;
            coA[k] = bounds[i + k].normalCone.w;
        }

        const __m512 cx = _mm512_load_ps(cxA);
        const __m512 cy = _mm512_load_ps(cyA);
        const __m512 cz = _mm512_load_ps(czA);
        const __m512 r = _mm512_load_ps(rA);
        const __m512 negR = _mm512_sub_ps(zeroV, r);

        __mmask16 vis = 0xFFFFu;
        for (int p = 0; p < 6; ++p) {
            const __m512 px = _mm512_set1_ps(planes24[p * 4 + 0]);
            const __m512 py = _mm512_set1_ps(planes24[p * 4 + 1]);
            const __m512 pz = _mm512_set1_ps(planes24[p * 4 + 2]);
            const __m512 pw = _mm512_set1_ps(planes24[p * 4 + 3]);
            const __m512 dist =
                _mm512_add_ps(_mm512_add_ps(_mm512_mul_ps(px, cx), _mm512_mul_ps(py, cy)),
                              _mm512_add_ps(_mm512_mul_ps(pz, cz), pw));
            vis = static_cast<__mmask16>(vis & _mm512_cmp_ps_mask(dist, negR, _CMP_GE_OQ));
        }

        if (enableConeCull != 0u) {
            const __m512 ax = _mm512_load_ps(axA);
            const __m512 ay = _mm512_load_ps(ayA);
            const __m512 az = _mm512_load_ps(azA);
            const __m512 co = _mm512_load_ps(coA);
            const __m512 dx = _mm512_sub_ps(cx, camX);
            const __m512 dy = _mm512_sub_ps(cy, camY);
            const __m512 dz = _mm512_sub_ps(cz, camZ);
            const __m512 dist = _mm512_sqrt_ps(_mm512_add_ps(
                _mm512_add_ps(_mm512_mul_ps(dx, dx), _mm512_mul_ps(dy, dy)), _mm512_mul_ps(dz, dz)));
            const __m512 dotV = _mm512_add_ps(
                _mm512_add_ps(_mm512_mul_ps(dx, ax), _mm512_mul_ps(dy, ay)), _mm512_mul_ps(dz, az));
            const __m512 rhs = _mm512_add_ps(_mm512_mul_ps(co, dist), r);
            const __mmask16 validCone = _mm512_cmp_ps_mask(co, oneV, _CMP_LT_OQ);
            const __mmask16 culled =
                static_cast<__mmask16>(validCone & _mm512_cmp_ps_mask(dotV, rhs, _CMP_GE_OQ));
            vis = static_cast<__mmask16>(vis & static_cast<__mmask16>(~culled));
        }

        for (int k = 0; k < 16; ++k) {
            outMask[i + k] = static_cast<std::uint8_t>((vis >> k) & 1u);
        }
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
