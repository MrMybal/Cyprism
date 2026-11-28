#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_AVX2) && CYPRISME_HAS_AVX2
#include <immintrin.h>

namespace cyprisme::simd {
namespace {

inline float hminAvx(__m256 v) noexcept {
    const __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 m = _mm_min_ps(lo, hi);
    __m128 shuf = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    m = _mm_min_ps(m, shuf);
    shuf = _mm_movehl_ps(shuf, m);
    m = _mm_min_ss(m, shuf);
    return _mm_cvtss_f32(m);
}

inline float hmaxAvx(__m256 v) noexcept {
    const __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    __m128 m = _mm_max_ps(lo, hi);
    __m128 shuf = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    m = _mm_max_ps(m, shuf);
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
        minX = _mm256_min_ps(minX, vx);
        maxX = _mm256_max_ps(maxX, vx);
        minY = _mm256_min_ps(minY, vy);
        maxY = _mm256_max_ps(maxY, vy);
        minZ = _mm256_min_ps(minZ, vz);
        maxZ = _mm256_max_ps(maxZ, vz);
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
        bestV = _mm256_max_ps(bestV, d2);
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

    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        alignas(32) float cxA[8], cyA[8], czA[8], rA[8];
        alignas(32) float axA[8], ayA[8], azA[8], coA[8];
        for (int k = 0; k < 8; ++k) {
            cxA[k] = bounds[i + k].boundingSphere.x;
            cyA[k] = bounds[i + k].boundingSphere.y;
            czA[k] = bounds[i + k].boundingSphere.z;
            rA[k] = bounds[i + k].boundingSphere.w;
            axA[k] = bounds[i + k].normalCone.x;
            ayA[k] = bounds[i + k].normalCone.y;
            azA[k] = bounds[i + k].normalCone.z;
            coA[k] = bounds[i + k].normalCone.w;
        }

        const __m256 cx = _mm256_load_ps(cxA);
        const __m256 cy = _mm256_load_ps(cyA);
        const __m256 cz = _mm256_load_ps(czA);
        const __m256 r = _mm256_load_ps(rA);
        const __m256 negR = _mm256_sub_ps(zeroV, r);

        __m256 visMask = _mm256_cmp_ps(zeroV, zeroV, _CMP_EQ_OQ);
        for (int p = 0; p < 6; ++p) {
            const __m256 px = _mm256_set1_ps(planes24[p * 4 + 0]);
            const __m256 py = _mm256_set1_ps(planes24[p * 4 + 1]);
            const __m256 pz = _mm256_set1_ps(planes24[p * 4 + 2]);
            const __m256 pw = _mm256_set1_ps(planes24[p * 4 + 3]);
            const __m256 dist =
                _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(px, cx), _mm256_mul_ps(py, cy)),
                              _mm256_add_ps(_mm256_mul_ps(pz, cz), pw));
            visMask = _mm256_and_ps(visMask, _mm256_cmp_ps(dist, negR, _CMP_GE_OQ));
        }

        if (enableConeCull != 0u) {
            const __m256 ax = _mm256_load_ps(axA);
            const __m256 ay = _mm256_load_ps(ayA);
            const __m256 az = _mm256_load_ps(azA);
            const __m256 co = _mm256_load_ps(coA);
            const __m256 dx = _mm256_sub_ps(cx, camX);
            const __m256 dy = _mm256_sub_ps(cy, camY);
            const __m256 dz = _mm256_sub_ps(cz, camZ);
            const __m256 dist = _mm256_sqrt_ps(_mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy)), _mm256_mul_ps(dz, dz)));
            const __m256 dotV = _mm256_add_ps(
                _mm256_add_ps(_mm256_mul_ps(dx, ax), _mm256_mul_ps(dy, ay)), _mm256_mul_ps(dz, az));
            const __m256 rhs = _mm256_add_ps(_mm256_mul_ps(co, dist), r);
            const __m256 validCone = _mm256_cmp_ps(co, oneV, _CMP_LT_OQ);
            const __m256 culled =
                _mm256_and_ps(validCone, _mm256_cmp_ps(dotV, rhs, _CMP_GE_OQ));
            visMask = _mm256_andnot_ps(culled, visMask);
        }

        const int bits = _mm256_movemask_ps(visMask);
        for (int k = 0; k < 8; ++k) {
            outMask[i + k] = static_cast<std::uint8_t>((bits >> k) & 1);
        }
    }

    if (i < count) {
        cullMeshletsBatchScalar(bounds + i, count - i, planes24, camPos, enableConeCull,
                                outMask + i);
    }
}

} // namespace cyprisme::simd
#endif
