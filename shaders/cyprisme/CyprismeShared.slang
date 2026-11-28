// Cyprisme Slang shared entry point
// Compile with -I <cyprisme>/include/cyprisme/shared

#include "GpuCommon.h"
#include "GpuVertex.h"
#include "GpuMeshlet.h"
#include "GpuSkinning.h"

namespace cyprisme {
namespace gpu {

float3 decodePositionQuantized16(GpuPositionQuantized p, float3 origin, float3 scale) {
    uint qx = p.xyPacked & 0xFFFFu;
    uint qy = (p.xyPacked >> 16u) & 0xFFFFu;
    uint qz = p.zFlagsPacked & 0xFFFFu;
    float3 norm = float3(qx, qy, qz) * (1.0f / 65535.0f);
    return origin + norm * scale;
}

float3 decodePositionQuantized21(GpuPositionQuantized21 p, float3 origin, float3 scale) {
    uint qx = p.lo & 0x1FFFFFu;
    uint qy = ((p.lo >> 21u) & 0x7FFu) | ((p.hi & 0x3FFu) << 11u);
    uint qz = (p.hi >> 10u) & 0x1FFFFFu;
    float3 norm = float3(qx, qy, qz) * (1.0f / 2097151.0f);
    return origin + norm * scale;
}

float3 decodeOctahedralSnorm16(uint packed) {
    int sx = int(packed << 16u) >> 16;
    int sy = int(packed) >> 16;
    float2 f = clamp(float2(sx, sy) * (1.0f / 32767.0f), -1.0f, 1.0f);
    float3 n = float3(f.x, f.y, 1.0f - abs(f.x) - abs(f.y));
    float t = max(-n.z, 0.0f);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return normalize(n);
}

bool isMeshletBackfaceCulled(GpuMeshlet m, float3 cameraPosLocal) {
    float3 delta = m.boundingSphere.xyz - cameraPosLocal;
    float dist = length(delta);
    return dot(delta, m.normalCone.xyz) >= m.normalCone.w * dist + m.boundingSphere.w;
}

} // namespace gpu
} // namespace cyprisme
