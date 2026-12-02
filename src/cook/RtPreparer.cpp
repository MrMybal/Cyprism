#include "detail/Trace.h"
#include "cyprisme/cook/RtPreparer.h"

#include <algorithm>

namespace cyprisme {

Status prepareRtMetadata(CyprismeAsset& asset, const RtPrepareSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.RayTracing");
    asset.rtMetadata.clusterGroups.clear();
    asset.rtMetadata.fallbackLodLevel = std::min(settings.preferredFallbackLod, asset.maxLodLevel);
    asset.rtMetadata.allowDynamicUpdate =
        (hasFlag(asset.meshFlags, MeshFlags::DynamicPositions) ||
         hasFlag(asset.meshFlags, MeshFlags::HasSkinning) ||
         hasFlag(asset.meshFlags, MeshFlags::HasMorphTargets))
            ? 1u
            : 0u;

    const u32 groupSpan = std::max(1u, settings.meshletsPerClusterGroup);
    u32 groupCounter = 0;

    for (const auto& page : asset.pages) {
        const u32 mCount = static_cast<u32>(page.meshlets.size());
        u32 cursor = 0;
        while (cursor < mCount) {
            const u32 startFlags = page.meshlets[cursor].flags;
            u32 len = 0;
            cyskalyr::Aabb groupBox = cyskalyr::Aabb{};

            while (cursor + len < mCount && len < groupSpan &&
                   page.meshlets[cursor + len].flags == startFlags) {
                const auto& m = page.meshlets[cursor + len];
                for (u32 v = 0; v < m.vertexCount; ++v) {
                    const u32 pv = page.meshletVertices[m.vertexOffset + v];
                    groupBox.expand(asset.decodePosition(page, pv));
                }
                ++len;
            }

            RtClusterGroupRange range{};
            range.groupIndex = groupCounter++;
            range.firstMeshlet = cursor;
            range.meshletCount = len;
            range.pageIndex = page.pageIndex;
            range.surfaceFlags = static_cast<SurfaceFlags>(startFlags);
            range.localAabb = groupBox;
            asset.rtMetadata.clusterGroups.push_back(range);

            cursor += len;
        }
    }

    asset.meshFlags |= MeshFlags::HasRtMetadata;
    return Status::ok();
}

} // namespace cyprisme
