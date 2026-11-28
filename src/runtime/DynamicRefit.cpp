#include "cyprisme/runtime/DynamicRefit.h"
#include "simd/SimdDispatch.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <cmath>

namespace cyprisme {

void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const Mat4> boneSkinMatrices,
                          std::span<Vec3> outPositions) noexcept {
    const std::size_t count = std::min<std::size_t>(page.vertexCount, outPositions.size());
    const bool hasSkin = page.hasSkinning && page.skinWeights.size() >= count &&
                         !boneSkinMatrices.empty();

    // Batch-decode bind-pose positions first (mode dispatch hoisted), then skin in place.
    asset.decodePositions(page, outPositions.first(count));
    if (!hasSkin) {
        return;
    }

    const Mat4* bones = boneSkinMatrices.data();
    const std::size_t boneCount = boneSkinMatrices.size();
    for (std::size_t v = 0; v < count; ++v) {
        const Vec3 basePos = outPositions[v];
        const auto& sw = page.skinWeights[v];
        const u16 bi[4] = {
            static_cast<u16>(sw.boneIndices01 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices01 >> 16u) & 0xFFFFu),
            static_cast<u16>(sw.boneIndices23 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices23 >> 16u) & 0xFFFFu),
        };
        const u32 wq[4] = {sw.weights01 & 0xFFFFu, (sw.weights01 >> 16u) & 0xFFFFu,
                           sw.weights23 & 0xFFFFu, (sw.weights23 >> 16u) & 0xFFFFu};

        Vec3 skinned{0.0f, 0.0f, 0.0f};
        float totalW = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (wq[k] == 0u) {
                continue;
            }
            const float w = static_cast<float>(wq[k]) / 65535.0f;
            const u16 boneIdx = bi[k];
            const Vec3 tp = (boneIdx < boneCount) ? transformPoint(bones[boneIdx], basePos) : basePos;
            skinned += tp * w;
            totalW += w;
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

namespace {

void flattenPlanes(const FrustumPlanes& frustum, float planesFlat[24]) noexcept {
    for (int p = 0; p < 6; ++p) {
        planesFlat[p * 4 + 0] = frustum.planes[p].x;
        planesFlat[p * 4 + 1] = frustum.planes[p].y;
        planesFlat[p * 4 + 2] = frustum.planes[p].z;
        planesFlat[p * 4 + 3] = frustum.planes[p].w;
    }
}

} // namespace

std::size_t cullMeshletsBatchCompact(std::span<const gpu::GpuMeshletBounds> bounds,
                                     const FrustumPlanes& frustum, const Vec3& cameraLocalPos,
                                     bool enableConeCull, std::span<u32> outVisibleIndices,
                                     CpuBackend backend) noexcept {
    const std::size_t count = std::min(bounds.size(), outVisibleIndices.size());
    if (count == 0u) {
        return 0u;
    }
    const auto kernels = simd::getKernelTable(backend);
    float planesFlat[24];
    flattenPlanes(frustum, planesFlat);
    const float cam[3] = {cameraLocalPos.x, cameraLocalPos.y, cameraLocalPos.z};

    // Cull in L1-sized chunks into a stack mask, then compact 8 lanes at a time.
    constexpr std::size_t kChunk = 512u;
    alignas(16) u8 mask[kChunk];
    std::size_t written = 0;
    for (std::size_t base = 0; base < count; base += kChunk) {
        const std::size_t n = std::min(kChunk, count - base);
        kernels.cullMeshletsBatch(bounds.data() + base, n, planesFlat, cam,
                                  enableConeCull ? 1u : 0u, mask);
        std::size_t i = 0;
        for (; i + 8u <= n; i += 8u) {
            u64 lanes = 0;
            std::memcpy(&lanes, mask + i, sizeof(lanes));
            while (lanes != 0u) {
                const unsigned byte = static_cast<unsigned>(std::countr_zero(lanes)) >> 3u;
                outVisibleIndices[written++] = static_cast<u32>(base + i + byte);
                lanes &= ~(0xFFull << (byte * 8u));
            }
        }
        for (; i < n; ++i) {
            if (mask[i] != 0u) {
                outVisibleIndices[written++] = static_cast<u32>(base + i);
            }
        }
    }
    return written;
}

void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const FrustumPlanes& frustum,
                       const Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask, CpuBackend backend) noexcept {
    const std::size_t count = std::min(bounds.size(), outVisibleMask.size());
    if (count == 0u) {
        return;
    }
    const auto kernels = simd::getKernelTable(backend);
    float planesFlat[24];
    flattenPlanes(frustum, planesFlat);
    const float cam[3] = {cameraLocalPos.x, cameraLocalPos.y, cameraLocalPos.z};
    kernels.cullMeshletsBatch(bounds.data(), count, planesFlat, cam, enableConeCull ? 1u : 0u,
                              outVisibleMask.data());
}

} // namespace cyprisme
