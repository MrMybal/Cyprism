#include "cyprisme/runtime/DynamicRefit.h"
#include "simd/SimdDispatch.h"

#include <algorithm>
#include <cmath>

namespace cyprisme {

void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const Mat4> boneSkinMatrices,
                          std::span<Vec3> outPositions) noexcept {
    const std::size_t count = std::min<std::size_t>(page.vertexCount, outPositions.size());
    const bool hasSkin = page.hasSkinning && page.skinWeights.size() >= count &&
                         !boneSkinMatrices.empty();

    for (std::size_t v = 0; v < count; ++v) {
        const Vec3 basePos = asset.decodePosition(page, static_cast<u32>(v));
        if (!hasSkin) {
            outPositions[v] = basePos;
            continue;
        }
        const auto& sw = page.skinWeights[v];
        const u16 bi[4] = {
            static_cast<u16>(sw.boneIndices01 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices01 >> 16u) & 0xFFFFu),
            static_cast<u16>(sw.boneIndices23 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices23 >> 16u) & 0xFFFFu),
        };
        const float bw[4] = {
            static_cast<float>(sw.weights01 & 0xFFFFu) / 65535.0f,
            static_cast<float>((sw.weights01 >> 16u) & 0xFFFFu) / 65535.0f,
            static_cast<float>(sw.weights23 & 0xFFFFu) / 65535.0f,
            static_cast<float>((sw.weights23 >> 16u) & 0xFFFFu) / 65535.0f,
        };

        Vec3 skinned{0.0f, 0.0f, 0.0f};
        float totalW = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (bw[k] <= 0.0f) {
                continue;
            }
            const u16 boneIdx = bi[k];
            const Vec3 tp = (boneIdx < boneSkinMatrices.size())
                                ? transformPoint(boneSkinMatrices[boneIdx], basePos)
                                : basePos;
            skinned += tp * bw[k];
            totalW += bw[k];
        }
        outPositions[v] = (totalW > 0.0f) ? skinned : basePos;
    }
}

void applyMorphTargets(std::span<const MorphTargetData> morphTargets,
                       std::span<const float> weights, std::span<Vec3> positions) noexcept {
    const std::size_t count = std::min(morphTargets.size(), weights.size());
    for (std::size_t i = 0; i < count; ++i) {
        const float w = weights[i];
        if (w == 0.0f || !std::isfinite(w)) {
            continue;
        }
        for (const auto& d : morphTargets[i].deltas) {
            if (d.vertexIndex < positions.size()) {
                positions[d.vertexIndex] += d.positionDelta * w;
            }
        }
    }
}

void refitMeshletBounds(const MeshletPageData& page, std::span<const Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<Aabb3f> outAabbs, DynamicRefitScratch& scratch,
                        CpuBackend backend) noexcept {
    const auto kernels = simd::getKernelTable(backend);
    const std::size_t meshletCount = page.meshlets.size();

    for (std::size_t mi = 0; mi < meshletCount; ++mi) {
        const auto& m = page.meshlets[mi];
        const std::size_t vc = m.vertexCount;
        if (vc == 0u || m.vertexOffset + vc > page.meshletVertices.size()) {
            continue;
        }
        if (scratch.tmpX.size() < vc) {
            scratch.tmpX.resize(vc);
            scratch.tmpY.resize(vc);
            scratch.tmpZ.resize(vc);
        }

        std::size_t validCount = 0;
        for (std::size_t v = 0; v < vc; ++v) {
            const u32 pv = page.meshletVertices[m.vertexOffset + v];
            if (pv < deformedPositions.size()) {
                const Vec3& p = deformedPositions[pv];
                scratch.tmpX[validCount] = p.x;
                scratch.tmpY[validCount] = p.y;
                scratch.tmpZ[validCount] = p.z;
                ++validCount;
            }
        }
        if (validCount == 0u) {
            continue;
        }

        float bMin[3]{}, bMax[3]{};
        kernels.pointBoundsSoa(scratch.tmpX.data(), scratch.tmpY.data(), scratch.tmpZ.data(),
                               validCount, bMin, bMax);

        const Vec3 center{
            (bMin[0] + bMax[0]) * 0.5f,
            (bMin[1] + bMax[1]) * 0.5f,
            (bMin[2] + bMax[2]) * 0.5f,
        };
        const float maxDistSq = kernels.maxDistSqSoa(
            scratch.tmpX.data(), scratch.tmpY.data(), scratch.tmpZ.data(), validCount, center.x,
            center.y, center.z);
        const float radius = std::sqrt(std::max(0.0f, maxDistSq));

        if (mi < outAabbs.size()) {
            outAabbs[mi].min = {bMin[0], bMin[1], bMin[2]};
            outAabbs[mi].max = {bMax[0], bMax[1], bMax[2]};
        }
        if (mi < outBounds.size()) {
            outBounds[mi].boundingSphere = {center.x, center.y, center.z, radius};
            // After arbitrary non-rigid deformation, preserve cone axis or disable backface cone culling
            outBounds[mi].normalCone = {0.0f, 0.0f, 1.0f, 1.0f};
        }
    }
}

void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const FrustumPlanes& frustum,
                       const Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask, CpuBackend backend) noexcept {
    const std::size_t count = std::min(bounds.size(), outVisibleMask.size());
    if (count == 0u) {
        return;
    }
    const auto kernels = simd::getKernelTable(backend);
    float planesFlat[24]{};
    for (int p = 0; p < 6; ++p) {
        planesFlat[p * 4 + 0] = frustum.planes[p].x;
        planesFlat[p * 4 + 1] = frustum.planes[p].y;
        planesFlat[p * 4 + 2] = frustum.planes[p].z;
        planesFlat[p * 4 + 3] = frustum.planes[p].w;
    }
    const float cam[3] = {cameraLocalPos.x, cameraLocalPos.y, cameraLocalPos.z};
    kernels.cullMeshletsBatch(bounds.data(), count, planesFlat, cam, enableConeCull ? 1u : 0u,
                              outVisibleMask.data());
}

} // namespace cyprisme
