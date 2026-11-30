#include "simd/SimdDispatch.h"

#include <cmath>

namespace cyprisme::simd {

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
