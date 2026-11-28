#include "simd/SimdDispatch.h"

#include <cmath>

namespace cyprisme::simd {

void pointBoundsSoaScalar(const float* xs, const float* ys, const float* zs, std::size_t count,
                          float outMin[3], float outMax[3]) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return;
    }
    float minX = xs[0], maxX = xs[0];
    float minY = ys[0], maxY = ys[0];
    float minZ = zs[0], maxZ = zs[0];
    for (std::size_t i = 1; i < count; ++i) {
        const float x = xs[i];
        const float y = ys[i];
        const float z = zs[i];
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
        if (z < minZ) minZ = z;
        if (z > maxZ) maxZ = z;
    }
    outMin[0] = minX;
    outMin[1] = minY;
    outMin[2] = minZ;
    outMax[0] = maxX;
    outMax[1] = maxY;
    outMax[2] = maxZ;
}

float maxDistSqSoaScalar(const float* xs, const float* ys, const float* zs, std::size_t count,
                         float cx, float cy, float cz) noexcept {
    if (count == 0 || !xs || !ys || !zs) {
        return 0.0f;
    }
    float best = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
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

void cullMeshletsBatchScalar(const gpu::GpuMeshletBounds* bounds, std::size_t count,
                             const float planes24[24], const float camPos[3],
                             std::uint32_t enableConeCull, std::uint8_t* outMask) noexcept {
    if (!bounds || !outMask) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& b = bounds[i];
        const float cx = b.boundingSphere.x;
        const float cy = b.boundingSphere.y;
        const float cz = b.boundingSphere.z;
        const float r = b.boundingSphere.w;

        bool visible = true;
        for (int p = 0; p < 6; ++p) {
            const float dist = planes24[p * 4 + 0] * cx + planes24[p * 4 + 1] * cy +
                               planes24[p * 4 + 2] * cz + planes24[p * 4 + 3];
            if (dist < -r) {
                visible = false;
                break;
            }
        }

        if (visible && enableConeCull != 0u && b.normalCone.w < 1.0f) {
            const float dx = cx - camPos[0];
            const float dy = cy - camPos[1];
            const float dz = cz - camPos[2];
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float d = dx * b.normalCone.x + dy * b.normalCone.y + dz * b.normalCone.z;
            if (d >= b.normalCone.w * dist + r) {
                visible = false;
            }
        }

        outMask[i] = visible ? 1u : 0u;
    }
}

} // namespace cyprisme::simd
