#include "detail/Trace.h"
#include "cyprisme/cook/SkeletalCooker.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace cyprisme {
namespace {

/// Normal deltas shorter than this are dropped (unit-less: normals are directions).
constexpr float kMorphNormalDeltaEpsilon = 1.0e-6f;

/// Rewrites every morph target in page-local vertex space, grouped by page (see
/// `MorphTargetData::pageDeltaOffsets`). O(page vertices + emitted deltas) per asset/target.
Status remapMorphTargetsToPages(CyprismeAsset& asset, std::size_t sourceVertexCount,
                                std::span<const std::vector<u32>> pageVertexMaps) {
    const std::size_t pageCount = asset.pageTable.size();
    if (pageVertexMaps.size() < pageCount) {
        return Status::error(StatusCode::InvalidArgument, "Missing page vertex maps for morphs");
    }
    // CSR: source vertex -> (page, local) occurrences, in ascending page order.
    std::vector<u32> occStart(sourceVertexCount + 1u, 0u);
    for (std::size_t p = 0; p < pageCount; ++p) {
        for (u32 g : pageVertexMaps[p]) {
            if (g >= sourceVertexCount) {
                return Status::error(StatusCode::OutOfBounds, "Page vertex map out of range");
            }
            ++occStart[g + 1u];
        }
    }
    for (std::size_t v = 0; v < sourceVertexCount; ++v) {
        occStart[v + 1u] += occStart[v];
    }
    std::vector<u32> occPage(occStart[sourceVertexCount]);
    std::vector<u32> occLocal(occStart[sourceVertexCount]);
    {
        std::vector<u32> cursor(occStart.begin(), occStart.end() - 1);
        for (std::size_t p = 0; p < pageCount; ++p) {
            const auto& map = pageVertexMaps[p];
            for (u32 l = 0; l < static_cast<u32>(map.size()); ++l) {
                const u32 slot = cursor[map[l]]++;
                occPage[slot] = static_cast<u32>(p);
                occLocal[slot] = l;
            }
        }
    }

    std::vector<u32> pageCounts;
    std::vector<MorphTargetDelta> remapped;
    for (auto& mt : asset.morphTargets) {
        // Counting sort by page, then ascending local index within each page.
        pageCounts.assign(pageCount + 1u, 0u);
        for (const auto& d : mt.deltas) {
            if (d.vertexIndex >= sourceVertexCount) {
                continue;
            }
            for (u32 o = occStart[d.vertexIndex]; o < occStart[d.vertexIndex + 1u]; ++o) {
                ++pageCounts[occPage[o] + 1u];
            }
        }
        for (std::size_t p = 0; p < pageCount; ++p) {
            pageCounts[p + 1u] += pageCounts[p];
        }
        remapped.resize(pageCounts[pageCount]);
        mt.pageDeltaOffsets = pageCounts;
        for (const auto& d : mt.deltas) {
            if (d.vertexIndex >= sourceVertexCount) {
                continue;
            }
            for (u32 o = occStart[d.vertexIndex]; o < occStart[d.vertexIndex + 1u]; ++o) {
                MorphTargetDelta& out = remapped[pageCounts[occPage[o]]++];
                out = d;
                out.vertexIndex = occLocal[o];
            }
        }
        for (std::size_t p = 0; p < pageCount; ++p) {
            std::sort(remapped.begin() + mt.pageDeltaOffsets[p],
                      remapped.begin() + mt.pageDeltaOffsets[p + 1u],
                      [](const MorphTargetDelta& a, const MorphTargetDelta& b) {
                          return a.vertexIndex < b.vertexIndex;
                      });
        }
        mt.deltas.swap(remapped);
    }
    return Status::ok();
}

} // namespace

Status cookSkeletalAndMorphs(const CleanedMesh& cleaned, CyprismeAsset& asset,
                             const SkeletalCookSettings& settings,
                             std::span<const std::vector<u32>> pageVertexMaps) {
    CYI_SCOPE("Cyprisme.Cook.Skeletal");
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

                cyskalyr::Aabb box = cyskalyr::Aabb{};
                for (u32 v = 0; v < m.vertexCount; ++v) {
                    const u32 pv = page.meshletVertices[m.vertexOffset + v];
                    box.expand(asset.decodePosition(page, pv));

                    // The first four bones, then those after them.
                    for (const auto* stream : {&page.skinWeights, &page.skinWeightsMore}) {
                        if (pv >= stream->size()) {
                            continue;
                        }
                        const auto& sw = (*stream)[pv];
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
                const cyskalyr::Sphere tight = (box.isEmpty() ? cyskalyr::Sphere{} : cyskalyr::Sphere::fromAabb(box));
                const float r = cyskalyr::max(tight.radius, m.boundingSphere.w) *
                                cyskalyr::max(1.0f, settings.envelopeMarginScale);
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
        // Position deltas are lengths (settings.morphDeltaEpsilon); normal deltas have no unit.
        const float epsSq = settings.morphDeltaEpsilon * settings.morphDeltaEpsilon;
        const float normalEpsSq = kMorphNormalDeltaEpsilon * kMorphNormalDeltaEpsilon;
        asset.morphTargets.reserve(mesh.morphTargets.size());

        for (const auto& srcMt : mesh.morphTargets) {
            MorphTargetData dstMt{};
            dstMt.name = srcMt.name;
            dstMt.defaultWeight = srcMt.defaultWeight;
            dstMt.deltas.reserve(srcMt.deltas.size());
            for (const auto& d : srcMt.deltas) {
                if (cyskalyr::lengthSquared(d.positionDelta) > epsSq ||
                    cyskalyr::lengthSquared(d.normalDelta) > normalEpsSq) {
                    dstMt.deltas.push_back(d);
                }
            }
            std::stable_sort(dstMt.deltas.begin(), dstMt.deltas.end(),
                             [](const MorphTargetDelta& a, const MorphTargetDelta& b) {
                                 return a.vertexIndex < b.vertexIndex;
                             });
            asset.morphTargets.push_back(std::move(dstMt));
        }

        if (!pageVertexMaps.empty()) {
            const Status st = remapMorphTargetsToPages(asset, mesh.positions.size(), pageVertexMaps);
            if (!st) {
                return st;
            }
        }
    }

    return Status::ok();
}

} // namespace cyprisme
