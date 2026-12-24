#include "detail/Trace.h"
#include "cyprisme/runtime/DynamicRefit.h"
#include <cyskalyr/CySkalyr.h>
#include "simd/SimdDispatch.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace cyprisme {
namespace sk = cyskalyr;

void evaluatePageSkinning(const CyprismeAsset& asset, const MeshletPageData& page,
                          std::span<const cyskalyr::Mat4> boneSkinMatrices,
                          std::span<cyskalyr::Vec3> outPositions) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.Skinning");
    const std::size_t count = std::min<std::size_t>(page.vertexCount, outPositions.size());
    const bool hasSkin = page.hasSkinning && page.skinWeights.size() >= count &&
                         !boneSkinMatrices.empty();

    // Batch-decode bind-pose positions first (mode dispatch hoisted), then skin in place.
    asset.decodePositions(page, outPositions.first(count));
    if (!hasSkin) {
        return;
    }

    const cyskalyr::Mat4* bones = boneSkinMatrices.data();
    const std::size_t boneCount = boneSkinMatrices.size();
    for (std::size_t v = 0; v < count; ++v) {
        const cyskalyr::Vec3 basePos = outPositions[v];
        const auto& sw = page.skinWeights[v];
        const u16 bi[4] = {
            static_cast<u16>(sw.boneIndices01 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices01 >> 16u) & 0xFFFFu),
            static_cast<u16>(sw.boneIndices23 & 0xFFFFu),
            static_cast<u16>((sw.boneIndices23 >> 16u) & 0xFFFFu),
        };
        const u32 wq[4] = {sw.weights01 & 0xFFFFu, (sw.weights01 >> 16u) & 0xFFFFu,
                           sw.weights23 & 0xFFFFu, (sw.weights23 >> 16u) & 0xFFFFu};

        cyskalyr::Vec3 skinned{0.0f, 0.0f, 0.0f};
        float totalW = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (wq[k] == 0u) {
                continue;
            }
            const float w = static_cast<float>(wq[k]) / 65535.0f;
            const u16 boneIdx = bi[k];
            const cyskalyr::Vec3 tp = (boneIdx < boneCount)
                                ? sk::transformPoint(bones[boneIdx], basePos)
                                : basePos;
            skinned += tp * w;
            totalW += w;
        }
        if (v < page.skinWeightsMore.size()) { // the bones after the fourth
            const auto& more = page.skinWeightsMore[v];
            const u32 bones2[2] = {more.boneIndices01, more.boneIndices23};
            const u32 weights2[2] = {more.weights01, more.weights23};
            for (u32 k = 0; k < 4u; ++k) {
                const u32 wm = (weights2[k / 2u] >> (16u * (k % 2u))) & 0xFFFFu;
                if (wm == 0u) {
                    continue;
                }
                const float w = static_cast<float>(wm) / 65535.0f;
                const u32 boneIdx = (bones2[k / 2u] >> (16u * (k % 2u))) & 0xFFFFu;
                skinned += ((boneIdx < boneCount) ? sk::transformPoint(bones[boneIdx], basePos) : basePos) * w;
                totalW += w;
            }
        }
        outPositions[v] = (totalW > 0.0f) ? skinned : basePos;
    }
}

void applyMorphTargets(std::span<const MorphTargetData> morphTargets,
                       std::span<const float> weights, std::span<cyskalyr::Vec3> positions) noexcept {
    const std::size_t count = std::min(morphTargets.size(), weights.size());
    for (std::size_t i = 0; i < count; ++i) {
        const float w = weights[i];
        if (w == 0.0f || !sk::isFinite(w)) {
            continue;
        }
        for (const auto& d : morphTargets[i].deltas) {
            if (d.vertexIndex < positions.size()) {
                positions[d.vertexIndex] += d.positionDelta * w;
            }
        }
    }
}

void applyPageMorphTargets(std::span<const MorphTargetData> morphTargets,
                           std::span<const float> weights, u32 pageIndex,
                           std::span<cyskalyr::Vec3> positions) noexcept {
    const std::size_t count = std::min(morphTargets.size(), weights.size());
    const std::size_t vertexCount = positions.size();
    cyskalyr::Vec3* const out = positions.data();
    for (std::size_t i = 0; i < count; ++i) {
        const float w = weights[i];
        if (w == 0.0f || !sk::isFinite(w)) {
            continue;
        }
        for (const auto& d : morphTargets[i].pageDeltas(pageIndex)) {
            if (d.vertexIndex < vertexCount) {
                out[d.vertexIndex] += d.positionDelta * w;
            }
        }
    }
}

namespace {

/// Backface cone of a deformed meshlet, in the cooker's convention (meshoptimizer): culled when
/// `dot(center - camera, axis) >= cutoff * |center - camera| + radius`. `{0,0,1,1}` = disabled.
///
/// `x/y/z` are the meshlet's gathered vertex positions (local order). The axis is the normalized
/// sum of the face cross products (area weighted); the half-angle comes from the smallest
/// cos(normal, axis) = d / |c|, tracked as d^2 / |c|^2 so the loop has no square root. Any axis
/// gives a conservative cone as long as every face normal is inside it.
gpu::Float4 computeDeformedNormalCone(const MeshletPageData& page, const gpu::GpuMeshlet& m,
                                      const float* x, const float* y, const float* z,
                                      DynamicRefitScratch& scratch) noexcept {
    constexpr gpu::Float4 kDisabled{0.0f, 0.0f, 1.0f, 1.0f};
    const std::size_t tc = m.triangleCount;
    const u32 vc = m.vertexCount;
    if (tc == 0u || hasFlag(static_cast<SurfaceFlags>(m.flags), SurfaceFlags::DoubleSided) ||
        m.triangleOffset + tc * 3u > page.meshletTriangles.size()) {
        return kDisabled;
    }
    if (scratch.tmpN.size() < tc * 3u) {
        scratch.tmpN.resize(tc * 3u);
    }
    float* const nx = scratch.tmpN.data();
    float* const ny = nx + tc;
    float* const nz = ny + tc;
    const u8* const tri = page.meshletTriangles.data() + m.triangleOffset;
    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
    for (std::size_t t = 0; t < tc; ++t) {
        const u32 l0 = tri[t * 3u + 0u];
        const u32 l1 = tri[t * 3u + 1u];
        const u32 l2 = tri[t * 3u + 2u];
        if (l0 >= vc || l1 >= vc || l2 >= vc) {
            return kDisabled;
        }
        const float e1x = x[l1] - x[l0], e1y = y[l1] - y[l0], e1z = z[l1] - z[l0];
        const float e2x = x[l2] - x[l0], e2y = y[l2] - y[l0], e2z = z[l2] - z[l0];
        const float cx = e1y * e2z - e1z * e2y;
        const float cy = e1z * e2x - e1x * e2z;
        const float cz = e1x * e2y - e1y * e2x;
        nx[t] = cx;
        ny[t] = cy;
        nz[t] = cz;
        sx += cx;
        sy += cy;
        sz += cz;
    }
    const float slen2 = sx * sx + sy * sy + sz * sz;
    if (!(slen2 > 0.0f) || !sk::isFinite(slen2)) {
        return kDisabled;
    }
    const float inv = 1.0f / sk::sqrt(slen2);
    const float ax = sx * inv, ay = sy * inv, az = sz * inv;
    // min over faces of cos^2(normal, axis) = d^2 / l2, kept as the fraction bestD2 / bestL2 and
    // compared by cross-multiplication in double (no division, no overflow).
    double bestD2 = 1.0;
    double bestL2 = 1.0;
    for (std::size_t t = 0; t < tc; ++t) {
        const float l2 = nx[t] * nx[t] + ny[t] * ny[t] + nz[t] * nz[t];
        if (!(l2 > 0.0f)) {
            continue; // degenerate triangle: invisible, does not constrain the cone
        }
        const float d = nx[t] * ax + ny[t] * ay + nz[t] * az;
        if (!(d > 0.0f)) {
            return kDisabled; // a face at >= 90 degrees from the axis (or NaN)
        }
        const double d2 = static_cast<double>(d) * static_cast<double>(d);
        if (d2 * bestL2 < bestD2 * static_cast<double>(l2)) {
            bestD2 = d2;
            bestL2 = static_cast<double>(l2);
        }
    }
    if (!sk::isFinite(bestD2) || !sk::isFinite(bestL2)) {
        return kDisabled;
    }
    // Same threshold as meshoptimizer: wider cones almost never cull; margin for rounding.
    const float mindp = static_cast<float>(sk::sqrt(bestD2 / bestL2)) - 1e-4f;
    if (!(mindp > 0.1f)) {
        return kDisabled;
    }
    return {ax, ay, az, sk::sqrt(1.0f - mindp * mindp)};
}

} // namespace

void refitMeshletBounds(const MeshletPageData& page, std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs, DynamicRefitScratch& scratch,
                        bool recomputeNormalCones) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.RefitBounds");
    const std::size_t meshletCount = page.meshlets.size();

    // 1. Gather the valid vertices of every meshlet into one page-wide structure of arrays:
    //    range mi is meshlet mi (count 0: no valid vertex, nothing is written for it).
    scratch.rangeOffsets.resize(meshletCount);
    scratch.rangeCounts.resize(meshletCount);
    std::size_t total = 0;
    for (std::size_t mi = 0; mi < meshletCount; ++mi) {
        const auto& m = page.meshlets[mi];
        const bool inRange =
            static_cast<std::size_t>(m.vertexOffset) + m.vertexCount <= page.meshletVertices.size();
        scratch.rangeOffsets[mi] = static_cast<u32>(total);
        scratch.rangeCounts[mi] = inRange ? m.vertexCount : 0u;
        total += scratch.rangeCounts[mi];
    }
    if (scratch.tmpX.size() < total) {
        scratch.tmpX.resize(total);
        scratch.tmpY.resize(total);
        scratch.tmpZ.resize(total);
    }
    for (std::size_t mi = 0; mi < meshletCount; ++mi) {
        const u32 first = page.meshlets[mi].vertexOffset;
        const u32 base = scratch.rangeOffsets[mi];
        u32 valid = 0;
        for (u32 v = 0; v < scratch.rangeCounts[mi]; ++v) {
            const u32 pv = page.meshletVertices[first + v];
            if (pv < deformedPositions.size()) {
                const cyskalyr::Vec3& p = deformedPositions[pv];
                scratch.tmpX[base + valid] = p.x;
                scratch.tmpY[base + valid] = p.y;
                scratch.tmpZ[base + valid] = p.z;
                ++valid;
            }
        }
        scratch.rangeCounts[mi] = valid;
    }

    // 2. Every box and squared radius of the page in one call (CySkalyr's batch kernel).
    scratch.rangeBoxes.resize(meshletCount);
    scratch.rangeRadiiSquared.resize(meshletCount);
    cyskalyr::boundsOfPointRanges(
        cyskalyr::ConstVec3Soa{scratch.tmpX.data(), scratch.tmpY.data(), scratch.tmpZ.data()},
        scratch.rangeOffsets.data(), scratch.rangeCounts.data(), meshletCount, scratch.rangeBoxes.data(),
        scratch.rangeRadiiSquared.data());

    // 3. Outputs.
    for (std::size_t mi = 0; mi < meshletCount; ++mi) {
        const u32 validCount = scratch.rangeCounts[mi];
        if (validCount == 0u) {
            continue;
        }
        const auto& m = page.meshlets[mi];
        const cyskalyr::Aabb& box = scratch.rangeBoxes[mi];
        const cyskalyr::Vec3 center = box.center();
        // NaN gives 0, as std::max(0, NaN) did.
        const float radius = sk::sqrt(sk::max(scratch.rangeRadiiSquared[mi], 0.0f));
        if (mi < outAabbs.size()) {
            outAabbs[mi] = box;
        }
        if (mi < outBounds.size()) {
            outBounds[mi].boundingSphere = {center.x, center.y, center.z, radius};
            // Cones need every vertex (local indices); otherwise disable cone culling.
            const u32 base = scratch.rangeOffsets[mi];
            outBounds[mi].normalCone =
                (recomputeNormalCones && validCount == m.vertexCount)
                    ? computeDeformedNormalCone(page, m, scratch.tmpX.data() + base,
                                                scratch.tmpY.data() + base, scratch.tmpZ.data() + base,
                                                scratch)
                    : gpu::Float4{0.0f, 0.0f, 1.0f, 1.0f};
        }
    }
}

namespace {

void flattenPlanes(const cyskalyr::Frustum& frustum, float planesFlat[24]) noexcept {
    for (int p = 0; p < 6; ++p) {
        planesFlat[p * 4 + 0] = frustum.planes[p].normal.x;
        planesFlat[p * 4 + 1] = frustum.planes[p].normal.y;
        planesFlat[p * 4 + 2] = frustum.planes[p].normal.z;
        planesFlat[p * 4 + 3] = frustum.planes[p].d;
    }
}

} // namespace

std::size_t cullMeshletsBatchCompact(std::span<const gpu::GpuMeshletBounds> bounds,
                                     const cyskalyr::Frustum& frustum, const cyskalyr::Vec3& cameraLocalPos,
                                     bool enableConeCull, std::span<u32> outVisibleIndices,
                                     CpuBackend backend) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.CullMeshletsCompact");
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

void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds, const cyskalyr::Frustum& frustum,
                       const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask, CpuBackend backend) noexcept {
    CYI_SCOPE("Cyprisme.Runtime.CullMeshlets");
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
