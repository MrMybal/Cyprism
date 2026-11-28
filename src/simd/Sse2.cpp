#include "simd/SimdDispatch.h"

#if defined(CYPRISME_HAS_SSE2) && CYPRISME_HAS_SSE2
#include <cmath>
#include <emmintrin.h>

namespace cyprisme::simd {
namespace {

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
        minX = _mm_min_ps(minX, vx);
        maxX = _mm_max_ps(maxX, vx);
        minY = _mm_min_ps(minY, vy);
        maxY = _mm_max_ps(maxY, vy);
        minZ = _mm_min_ps(minZ, vz);
        maxZ = _mm_max_ps(maxZ, vz);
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
        bestV = _mm_max_ps(bestV, d2);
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

    std::size_t i = 0;
    for (; i + 4 <= count; i += 4) {
        alignas(16) float cxA[4], cyA[4], czA[4], rA[4];
        alignas(16) float axA[4], ayA[4], azA[4], coA[4];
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

        const __m128 cx = _mm_load_ps(cxA);
        const __m128 cy = _mm_load_ps(cyA);
        const __m128 cz = _mm_load_ps(czA);
        const __m128 r = _mm_load_ps(rA);
        const __m128 negR = _mm_sub_ps(zeroV, r);

        __m128 visMask = _mm_cmpeq_ps(zeroV, zeroV); // all 1s
        for (int p = 0; p < 6; ++p) {
            const __m128 px = _mm_set1_ps(planes24[p * 4 + 0]);
            const __m128 py = _mm_set1_ps(planes24[p * 4 + 1]);
            const __m128 pz = _mm_set1_ps(planes24[p * 4 + 2]);
            const __m128 pw = _mm_set1_ps(planes24[p * 4 + 3]);
            const __m128 dist =
                _mm_add_ps(_mm_add_ps(_mm_mul_ps(px, cx), _mm_mul_ps(py, cy)),
                           _mm_add_ps(_mm_mul_ps(pz, cz), pw));
            visMask = _mm_and_ps(visMask, _mm_cmpge_ps(dist, negR));
        }

        if (enableConeCull != 0u) {
            const __m128 ax = _mm_load_ps(axA);
            const __m128 ay = _mm_load_ps(ayA);
            const __m128 az = _mm_load_ps(azA);
            const __m128 co = _mm_load_ps(coA);
            const __m128 dx = _mm_sub_ps(cx, camX);
            const __m128 dy = _mm_sub_ps(cy, camY);
            const __m128 dz = _mm_sub_ps(cz, camZ);
            const __m128 dist = _mm_sqrt_ps(
                _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz)));
            const __m128 dotV =
                _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, ax), _mm_mul_ps(dy, ay)), _mm_mul_ps(dz, az));
            const __m128 rhs = _mm_add_ps(_mm_mul_ps(co, dist), r);
            const __m128 validCone = _mm_cmplt_ps(co, oneV);
            const __m128 culled = _mm_and_ps(validCone, _mm_cmpge_ps(dotV, rhs));
            visMask = _mm_andnot_ps(culled, visMask);
        }

        const int bits = _mm_movemask_ps(visMask);
        for (int k = 0; k < 4; ++k) {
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
