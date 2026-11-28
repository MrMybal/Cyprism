#include "cyprisme/cook/SkeletalCooker.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace cyprisme {

Status cookSkeletalAndMorphs(const CleanedMesh& cleaned, CyprismeAsset& asset,
                             const SkeletalCookSettings& settings) {
    const auto& mesh = cleaned.mesh;

    // 1. Copy skeleton hierarchy
    asset.skeletal.bones = mesh.skeleton;
    asset.skeletal.meshletSkinInfos.clear();
    asset.skeletal.meshletBoneIndices.clear();

    const bool hasSkin = !mesh.skinBoneIndices.empty() && !mesh.skinBoneWeights.empty();
    if (hasSkin || !mesh.skeleton.empty()) {
        asset.meshFlags |= MeshFlags::HasSkinning;

        // Compute per-meshlet bone lists and conservative envelopes across all pages
        for (const auto& page : asset.pages) {
            if (!page.hasSkinning || page.skinWeights.empty()) {
                continue;
            }
            for (const auto& m : page.meshlets) {
                std::vector<u16> bonesUsed;
                bonesUsed.reserve(16);

                Aabb3f box = Aabb3f::empty();
                for (u32 v = 0; v < m.vertexCount; ++v) {
                    const u32 pv = page.meshletVertices[m.vertexOffset + v];
                    box.expand(asset.decodePosition(page, pv));

                    if (pv < page.skinWeights.size()) {
                        const auto& sw = page.skinWeights[pv];
                        const u16 bi[4] = {
                            static_cast<u16>(sw.boneIndices01 & 0xFFFFu),
                            static_cast<u16>((sw.boneIndices01 >> 16u) & 0xFFFFu),
                            static_cast<u16>(sw.boneIndices23 & 0xFFFFu),
                            static_cast<u16>((sw.boneIndices23 >> 16u) & 0xFFFFu),
                        };
                        const u16 bw[4] = {
                            static_cast<u16>(sw.weights01 & 0xFFFFu),
                            static_cast<u16>((sw.weights01 >> 16u) & 0xFFFFu),
                            static_cast<u16>(sw.weights23 & 0xFFFFu),
                            static_cast<u16>((sw.weights23 >> 16u) & 0xFFFFu),
                        };
                        for (int k = 0; k < 4; ++k) {
                            const float wf = static_cast<float>(bw[k]) / 65535.0f;
                            if (wf >= settings.minBoneWeight) {
                                bonesUsed.push_back(bi[k]);
                            }
                        }
                    }
                }

                std::sort(bonesUsed.begin(), bonesUsed.end());
                bonesUsed.erase(std::unique(bonesUsed.begin(), bonesUsed.end()), bonesUsed.end());

                gpu::GpuMeshletSkinInfo info{};
                info.boneListOffset = static_cast<u32>(asset.skeletal.meshletBoneIndices.size());
                info.boneCount = static_cast<u32>(bonesUsed.size());
                info.firstBoneIndex = bonesUsed.empty() ? 0u : static_cast<u32>(bonesUsed.front());
                info.lastBoneIndex = bonesUsed.empty() ? 0u : static_cast<u32>(bonesUsed.back());

                // Conservative envelope sphere enclosing the bind-pose meshlet
                const BoundingSphere tight = BoundingSphere::fromAabb(box);
                const float r = std::max(tight.radius, m.boundingSphere.w) *
                                std::max(1.0f, settings.envelopeMarginScale);
                info.envelopeSphere = {tight.center.x, tight.center.y, tight.center.z, r};

                asset.skeletal.meshletBoneIndices.insert(asset.skeletal.meshletBoneIndices.end(),
                                                         bonesUsed.begin(), bonesUsed.end());
                asset.skeletal.meshletSkinInfos.push_back(info);
            }
        }
    }

    // 2. Compact sparse morph targets deterministically
    asset.morphTargets.clear();
    if (!mesh.morphTargets.empty()) {
        asset.meshFlags |= MeshFlags::HasMorphTargets;
        const float epsSq = settings.morphDeltaEpsilon * settings.morphDeltaEpsilon;
        asset.morphTargets.reserve(mesh.morphTargets.size());

        for (const auto& srcMt : mesh.morphTargets) {
            MorphTargetData dstMt{};
            dstMt.name = srcMt.name;
            dstMt.defaultWeight = srcMt.defaultWeight;
            dstMt.deltas.reserve(srcMt.deltas.size());
            for (const auto& d : srcMt.deltas) {
                if (lengthSq(d.positionDelta) > epsSq || lengthSq(d.normalDelta) > epsSq) {
                    dstMt.deltas.push_back(d);
                }
            }
            std::stable_sort(dstMt.deltas.begin(), dstMt.deltas.end(),
                             [](const MorphTargetDelta& a, const MorphTargetDelta& b) {
                                 return a.vertexIndex < b.vertexIndex;
                             });
            asset.morphTargets.push_back(std::move(dstMt));
        }
    }

    return Status::ok();
}

} // namespace cyprisme
