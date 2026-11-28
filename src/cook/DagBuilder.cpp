#include "cyprisme/cook/DagBuilder.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace cyprisme {
namespace {

struct DagClusterRecord {
    BuiltCluster cluster;
    u32 globalClusterId = 0;
    u32 createdByGroup = kInvalidId; // group whose simplification produced this cluster (kInvalidId for LOD0)
    u32 parentGroup = kInvalidId;    // group containing this cluster as a child
    BoundingSphere creationSphere{};
    float creationError = 0.0f;
    BoundingSphere parentSphere{};
    float parentError = std::numeric_limits<float>::max();
    u32 pageIndex = 0;
    u32 localMeshletIndex = 0;
};

struct DagGroupRecord {
    u32 groupIndex = 0;
    u32 lodLevel = 0;
    u32 materialIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    BoundingSphere boundingSphere{};
    float groupError = 0.0f;
    std::vector<u32> childClusters;  // clusters at lodLevel grouped together
    std::vector<u32> parentClusters; // simplified clusters produced at lodLevel + 1
};

[[nodiscard]] BoundingSphere computeStrictEnclosingSphere(
    const std::vector<BoundingSphere>& spheres) noexcept {
    if (spheres.empty()) {
        return {};
    }
    if (spheres.size() == 1u) {
        return spheres[0];
    }

    std::vector<float> centers(spheres.size() * 3u);
    std::vector<float> radii(spheres.size());
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        centers[i * 3u + 0u] = spheres[i].center.x;
        centers[i * 3u + 1u] = spheres[i].center.y;
        centers[i * 3u + 2u] = spheres[i].center.z;
        radii[i] = spheres[i].radius;
    }

    const meshopt_Bounds mb = meshopt_computeSphereBounds(
        centers.data(), spheres.size(), sizeof(float) * 3u, radii.data(), sizeof(float));

    BoundingSphere out{{mb.center[0], mb.center[1], mb.center[2]}, mb.radius};
    // Guarantee mathematically strict containment of every child sphere (no float rounding shortfall)
    for (const auto& s : spheres) {
        const float req = length(s.center - out.center) + s.radius;
        if (req > out.radius) {
            out.radius = req;
        }
    }
    return out;
}

[[nodiscard]] std::size_t estimateClusterBytes(const BuiltCluster& c,
                                               PositionQuantizationMode posMode,
                                               bool hasAttr, bool hasExtra, bool hasSkin) noexcept {
    const std::size_t posStride = (posMode == PositionQuantizationMode::Float32) ? 16u : 8u;
    const std::size_t attrStride = (hasAttr ? 16u : 0u) + (hasExtra ? 8u : 0u) + (hasSkin ? 16u : 0u);
    return sizeof(gpu::GpuMeshlet) + c.meshletVertices.size() * (posStride + attrStride + 4u) +
           c.meshletTriangles.size();
}

} // namespace

Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, const BuiltMeshletSet& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings) {
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || lod0Meshlets.clusters.empty()) {
        return Result<BuiltDagResult>::error(StatusCode::EmptyInput,
                                             "Cannot build Cluster DAG from empty meshlets");
    }

    const u32 maxVerts = std::clamp(settings.meshlet.maxVertices, 3u, 256u);
    const u32 maxTris = std::clamp(settings.meshlet.maxTriangles, 1u, 512u);
    const u32 targetGroupSize = std::max(2u, settings.targetGroupSize);
    const u32 maxLodLevels = std::max(1u, settings.maxLodLevels);

    // Position-only remap so seam vertices sharing the exact same 3D coordinate are treated as shared.
    std::vector<unsigned int> posRemap(mesh.positions.size());
    meshopt_generatePositionRemap(posRemap.data(), &mesh.positions[0].x, mesh.positions.size(),
                                  sizeof(Vec3));

    // Optional attribute buffer for attribute-aware simplification (normals + uv0)
    const bool hasNormals = !mesh.normals.empty();
    const bool hasUv0 = !mesh.uv0.empty();
    const std::size_t attrFloatCount = (hasNormals ? 3u : 0u) + (hasUv0 ? 2u : 0u);
    std::vector<float> attrFloats;
    std::vector<float> attrWeights;
    if (attrFloatCount > 0u) {
        attrFloats.resize(mesh.positions.size() * attrFloatCount);
        for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
            std::size_t off = v * attrFloatCount;
            if (hasNormals) {
                attrFloats[off++] = mesh.normals[v].x;
                attrFloats[off++] = mesh.normals[v].y;
                attrFloats[off++] = mesh.normals[v].z;
            }
            if (hasUv0) {
                attrFloats[off++] = mesh.uv0[v].x;
                attrFloats[off++] = mesh.uv0[v].y;
            }
        }
        if (hasNormals) {
            attrWeights.push_back(0.5f);
            attrWeights.push_back(0.5f);
            attrWeights.push_back(0.5f);
        }
        if (hasUv0) {
            attrWeights.push_back(0.5f);
            attrWeights.push_back(0.5f);
        }
    }

    std::vector<DagClusterRecord> allClusters;
    std::vector<DagGroupRecord> allGroups;

    // Seed LOD 0 clusters
    std::vector<u32> currentLevelIds;
    currentLevelIds.reserve(lod0Meshlets.clusters.size());
    for (const auto& c : lod0Meshlets.clusters) {
        DagClusterRecord rec{};
        rec.cluster = c;
        rec.cluster.lodLevel = 0u;
        rec.globalClusterId = static_cast<u32>(allClusters.size());
        rec.creationSphere = c.boundingSphere;
        rec.creationError = 0.0f;
        rec.parentSphere = c.boundingSphere;
        rec.parentError = std::numeric_limits<float>::max();
        currentLevelIds.push_back(rec.globalClusterId);
        allClusters.push_back(std::move(rec));
    }

    u32 maxLodReached = 0u;

    // Reusable deterministic tables for boundary-locking
    std::vector<u32> posOwnerGroup(mesh.positions.size(), kInvalidId);
    std::vector<u8> posIsSharedAcrossGroups(mesh.positions.size(), 0u);
    std::vector<u8> vertexLock(mesh.positions.size(), 0u);

    for (u32 lod = 0; lod < maxLodLevels; ++lod) {
        if (currentLevelIds.size() <= 1u) {
            break;
        }

        // Partition clusters per material so materials & surface flags never mix across groups.
        std::vector<u32> materialIds;
        for (u32 cid : currentLevelIds) {
            const u32 m = allClusters[cid].cluster.materialIndex;
            if (std::find(materialIds.begin(), materialIds.end(), m) == materialIds.end()) {
                materialIds.push_back(m);
            }
        }
        std::sort(materialIds.begin(), materialIds.end());

        // Step 1: Partition each material's clusters into groups of ~targetGroupSize
        const std::size_t levelGroupStart = allGroups.size();
        for (u32 matId : materialIds) {
            std::vector<u32> matClusters;
            for (u32 cid : currentLevelIds) {
                if (allClusters[cid].cluster.materialIndex == matId) {
                    matClusters.push_back(cid);
                }
            }
            if (matClusters.size() <= 1u) {
                continue;
            }

            std::vector<unsigned int> clusterPosIndices;
            std::vector<unsigned int> clusterIndexCounts;
            clusterIndexCounts.reserve(matClusters.size());
            for (u32 cid : matClusters) {
                const auto& c = allClusters[cid].cluster;
                clusterIndexCounts.push_back(static_cast<unsigned int>(c.meshletVertices.size()));
                for (u32 vi : c.meshletVertices) {
                    clusterPosIndices.push_back(posRemap[vi]);
                }
            }

            std::vector<unsigned int> partIds(matClusters.size(), 0u);
            const std::size_t partCount = meshopt_partitionClusters(
                partIds.data(), clusterPosIndices.data(), clusterPosIndices.size(),
                clusterIndexCounts.data(), matClusters.size(), &mesh.positions[0].x,
                mesh.positions.size(), sizeof(Vec3), targetGroupSize);

            std::vector<std::vector<u32>> buckets(partCount);
            for (std::size_t i = 0; i < matClusters.size(); ++i) {
                buckets[partIds[i]].push_back(matClusters[i]);
            }

            for (auto& bucket : buckets) {
                if (bucket.empty()) {
                    continue;
                }
                DagGroupRecord grp{};
                grp.groupIndex = static_cast<u32>(allGroups.size());
                grp.lodLevel = lod;
                grp.materialIndex = matId;
                grp.surfaceFlags = allClusters[bucket[0]].cluster.surfaceFlags;
                grp.childClusters = std::move(bucket);
                allGroups.push_back(std::move(grp));
            }
        }

        const std::size_t levelGroupEnd = allGroups.size();
        if (levelGroupEnd == levelGroupStart) {
            break;
        }

        // Step 2: Detect all positional vertices shared by >1 group (or ungrouped clusters) at this LOD.
        // Every such vertex MUST be locked during simplification so group boundaries stay 100% crack-free!
        std::fill(posOwnerGroup.begin(), posOwnerGroup.end(), kInvalidId);
        std::fill(posIsSharedAcrossGroups.begin(), posIsSharedAcrossGroups.end(), static_cast<u8>(0u));

        // Mark group membership on currentLevelIds
        for (std::size_t gi = levelGroupStart; gi < levelGroupEnd; ++gi) {
            const u32 groupId = allGroups[gi].groupIndex;
            for (u32 cid : allGroups[gi].childClusters) {
                for (u32 vi : allClusters[cid].cluster.meshletVertices) {
                    const u32 pv = posRemap[vi];
                    if (posOwnerGroup[pv] == kInvalidId) {
                        posOwnerGroup[pv] = groupId;
                    } else if (posOwnerGroup[pv] != groupId) {
                        posIsSharedAcrossGroups[pv] = 1u;
                    }
                }
            }
        }
        // Also check any singleton ungrouped clusters at this LOD (e.g. a material with only 1 cluster)
        for (u32 cid : currentLevelIds) {
            bool inGroup = false;
            for (std::size_t gi = levelGroupStart; gi < levelGroupEnd; ++gi) {
                const auto& ch = allGroups[gi].childClusters;
                if (std::find(ch.begin(), ch.end(), cid) != ch.end()) {
                    inGroup = true;
                    break;
                }
            }
            if (!inGroup) {
                const u32 sentinel = 0xFFFFFFFEu - cid;
                for (u32 vi : allClusters[cid].cluster.meshletVertices) {
                    const u32 pv = posRemap[vi];
                    if (posOwnerGroup[pv] == kInvalidId) {
                        posOwnerGroup[pv] = sentinel;
                    } else if (posOwnerGroup[pv] != sentinel) {
                        posIsSharedAcrossGroups[pv] = 1u;
                    }
                }
            }
        }

        // Populate per-vertex lock mask for meshopt_simplifyWithAttributes
        for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
            vertexLock[v] = posIsSharedAcrossGroups[posRemap[v]] ? meshopt_SimplifyVertex_Lock : 0u;
        }

        // Step 3: Simplify each group with locked outer boundaries & split into LOD+1 parent clusters
        std::vector<u32> nextLevelIds;
        bool anyProgress = false;

        for (std::size_t gi = levelGroupStart; gi < levelGroupEnd; ++gi) {
            auto& grp = allGroups[gi];

            // Compute strict enclosing sphere and max child error
            std::vector<BoundingSphere> childSpheres;
            childSpheres.reserve(grp.childClusters.size());
            float maxChildError = 0.0f;
            std::vector<u32> mergedIndices;

            for (u32 cid : grp.childClusters) {
                const auto& rec = allClusters[cid];
                childSpheres.push_back(rec.creationSphere);
                if (rec.creationError > maxChildError) {
                    maxChildError = rec.creationError;
                }
                for (std::size_t t = 0; t < rec.cluster.meshletTriangles.size(); ++t) {
                    const u8 lv = rec.cluster.meshletTriangles[t];
                    mergedIndices.push_back(rec.cluster.meshletVertices[lv]);
                }
            }

            grp.boundingSphere = computeStrictEnclosingSphere(childSpheres);

            const std::size_t mergedTriCount = mergedIndices.size() / 3u;
            const std::size_t targetTris =
                std::max<std::size_t>(1u, static_cast<std::size_t>(
                                              std::floor(static_cast<float>(mergedTriCount) *
                                                         settings.simplifyTargetRatio)));
            const std::size_t targetIndexCount = targetTris * 3u;

            std::vector<u32> simplified(mergedIndices.size());
            float resultError = 0.0f;
            const unsigned int simplifyOpts =
                meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute |
                meshopt_SimplifySparse | meshopt_SimplifyRegularizeLight;

            std::size_t simplifiedCount = 0;
            if (attrFloatCount > 0u) {
                simplifiedCount = meshopt_simplifyWithAttributes(
                    simplified.data(), mergedIndices.data(), mergedIndices.size(),
                    &mesh.positions[0].x, mesh.positions.size(), sizeof(Vec3),
                    attrFloats.data(), attrFloatCount * sizeof(float), attrWeights.data(),
                    attrFloatCount, vertexLock.data(), targetIndexCount,
                    std::numeric_limits<float>::max(), simplifyOpts, &resultError);
            } else {
                simplifiedCount = meshopt_simplifyWithAttributes(
                    simplified.data(), mergedIndices.data(), mergedIndices.size(),
                    &mesh.positions[0].x, mesh.positions.size(), sizeof(Vec3), nullptr, 0, nullptr,
                    0, vertexLock.data(), targetIndexCount, std::numeric_limits<float>::max(),
                    simplifyOpts, &resultError);
            }
            simplified.resize(simplifiedCount);

            // Check if simplification actually reduced geometry (and kept non-empty valid mesh)
            if (simplifiedCount == 0u || simplifiedCount >= mergedIndices.size()) {
                // Could not simplify this group (e.g. heavily locked seam); keep child clusters as roots
                continue;
            }

            anyProgress = true;
            const float absErr = std::isfinite(resultError) ? std::max(0.0f, resultError) : 0.0f;
            // Strictly monotonic error guarantee
            const float eps = std::max(1e-6f, maxChildError * 1e-4f);
            grp.groupError = std::max(maxChildError + eps, maxChildError + absErr);

            // Update child clusters to point to this parent group
            for (u32 cid : grp.childClusters) {
                allClusters[cid].parentGroup = grp.groupIndex;
                allClusters[cid].parentSphere = grp.boundingSphere;
                allClusters[cid].parentError = grp.groupError;
            }

            // Re-split simplified triangles into LOD+1 parent clusters
            const std::size_t mBound = meshopt_buildMeshletsBound(simplifiedCount, maxVerts, maxTris);
            std::vector<meshopt_Meshlet> rawM(mBound);
            std::vector<unsigned int> rawV(simplifiedCount);
            std::vector<unsigned char> rawT(simplifiedCount);

            const std::size_t mCount = meshopt_buildMeshlets(
                rawM.data(), rawV.data(), rawT.data(), simplified.data(), simplifiedCount,
                &mesh.positions[0].x, mesh.positions.size(), sizeof(Vec3), maxVerts, maxTris,
                settings.meshlet.coneWeight);

            for (std::size_t m = 0; m < mCount; ++m) {
                const auto& rm = rawM[m];
                unsigned int* vPtr = rawV.data() + rm.vertex_offset;
                unsigned char* tPtr = rawT.data() + rm.triangle_offset;
                meshopt_optimizeMeshletLevel(
                    vPtr, rm.vertex_count, tPtr, rm.triangle_count,
                    std::clamp(settings.meshlet.meshletOptimizeLevel, 0, 9));

                const meshopt_Bounds mb = meshopt_computeMeshletBounds(
                    vPtr, tPtr, rm.triangle_count, &mesh.positions[0].x, mesh.positions.size(),
                    sizeof(Vec3));

                DagClusterRecord parentRec{};
                parentRec.globalClusterId = static_cast<u32>(allClusters.size());
                parentRec.createdByGroup = grp.groupIndex;
                parentRec.cluster.materialIndex = grp.materialIndex;
                parentRec.cluster.lodLevel = lod + 1u;
                parentRec.cluster.groupIndex = grp.groupIndex;
                parentRec.cluster.surfaceFlags = grp.surfaceFlags;
                parentRec.cluster.meshletVertices.assign(vPtr, vPtr + rm.vertex_count);
                parentRec.cluster.meshletTriangles.assign(tPtr, tPtr + rm.triangle_count * 3u);
                parentRec.cluster.boundingSphere = {{mb.center[0], mb.center[1], mb.center[2]},
                                                    mb.radius};
                parentRec.cluster.normalCone.apex = {mb.cone_apex[0], mb.cone_apex[1],
                                                     mb.cone_apex[2]};
                parentRec.cluster.normalCone.axis = {mb.cone_axis[0], mb.cone_axis[1],
                                                     mb.cone_axis[2]};
                parentRec.cluster.normalCone.cutoff = mb.cone_cutoff;
                parentRec.cluster.geometricError = grp.groupError;
                for (u32 vi : parentRec.cluster.meshletVertices) {
                    parentRec.cluster.localAabb.expand(mesh.positions[vi]);
                }

                // Crucial crack-free invariant: creationSphere & creationError are the group's exact values
                // so that EVERY sibling produced by `grp` evaluates identically against `grp`'s children!
                parentRec.creationSphere = grp.boundingSphere;
                parentRec.creationError = grp.groupError;
                parentRec.parentSphere = grp.boundingSphere;
                parentRec.parentError = std::numeric_limits<float>::max();

                grp.parentClusters.push_back(parentRec.globalClusterId);
                nextLevelIds.push_back(parentRec.globalClusterId);
                allClusters.push_back(std::move(parentRec));
            }
        }

        if (!anyProgress || nextLevelIds.empty()) {
            break;
        }
        maxLodReached = lod + 1u;
        currentLevelIds = std::move(nextLevelIds);
    }

    // Step 4: Paginate clusters into streaming pages.
    // Page 0 (Root Page) holds the coarsest clusters (all root clusters where parentGroup == kInvalidId,
    // plus coarsest LOD levels). Remaining finer clusters are packed deterministically from coarse to fine
    // into pages of ~targetPageSizeBytes.
    const u32 targetPageBytes = std::max(4096u, settings.targetPageSizeBytes);
    const bool hasAttr = !mesh.normals.empty() || !mesh.tangents.empty() || !mesh.uv0.empty() ||
                         !mesh.colors.empty();
    const bool hasExtra = !mesh.uv1.empty() || !mesh.tangents.empty();
    const bool hasSkin = !mesh.skinBoneIndices.empty() && !mesh.skinBoneWeights.empty();

    std::vector<u32> rootClusterIds;
    std::vector<u32> streamClusterIds;
    rootClusterIds.reserve(allClusters.size());
    streamClusterIds.reserve(allClusters.size());

    for (const auto& rec : allClusters) {
        if (rec.parentGroup == kInvalidId) {
            rootClusterIds.push_back(rec.globalClusterId);
        } else {
            streamClusterIds.push_back(rec.globalClusterId);
        }
    }

    // Sort streaming clusters from coarsest LOD to finest LOD, then by groupIndex for spatial locality
    std::stable_sort(streamClusterIds.begin(), streamClusterIds.end(),
                     [&allClusters](u32 a, u32 b) {
                         const auto& ca = allClusters[a];
                         const auto& cb = allClusters[b];
                         if (ca.cluster.lodLevel != cb.cluster.lodLevel) {
                             return ca.cluster.lodLevel > cb.cluster.lodLevel;
                         }
                         if (ca.parentGroup != cb.parentGroup) {
                             return ca.parentGroup < cb.parentGroup;
                         }
                         return ca.globalClusterId < cb.globalClusterId;
                     });

    std::vector<std::vector<u32>> pageBuckets;
    pageBuckets.push_back(std::move(rootClusterIds));

    // Pack non-root clusters into pages sized around targetPageBytes
    std::vector<u32> curBucket;
    std::size_t curBytes = 0;
    for (u32 cid : streamClusterIds) {
        const std::size_t est = estimateClusterBytes(
            allClusters[cid].cluster, quantization.positionMode, hasAttr, hasExtra, hasSkin);
        if (!curBucket.empty() && curBytes + est > targetPageBytes) {
            pageBuckets.push_back(std::move(curBucket));
            curBucket.clear();
            curBytes = 0;
        }
        curBucket.push_back(cid);
        curBytes += est;
    }
    if (!curBucket.empty()) {
        pageBuckets.push_back(std::move(curBucket));
    }

    // Build flat vector of BuiltCluster for packClustersIntoPage
    std::vector<BuiltCluster> flatBuilt;
    flatBuilt.reserve(allClusters.size());
    for (const auto& rec : allClusters) {
        flatBuilt.push_back(rec.cluster);
    }

    BuiltDagResult out{};
    out.maxLodLevel = maxLodReached;
    out.pages.reserve(pageBuckets.size());
    out.pageTable.reserve(pageBuckets.size());

    for (u32 pIdx = 0; pIdx < static_cast<u32>(pageBuckets.size()); ++pIdx) {
        const auto& bucket = pageBuckets[pIdx];
        const u32 pFlags = (pIdx == 0u) ? static_cast<u32>(StreamingPageFlags::RootPage) : 0u;

        auto pageRes = packClustersIntoPage(mesh, flatBuilt, bucket, quantization, meshFlags, pIdx,
                                            pFlags);
        if (!pageRes) {
            return pageRes.status();
        }
        MeshletPageData pageData = pageRes.takeValue();

        for (u32 localM = 0; localM < static_cast<u32>(bucket.size()); ++localM) {
            allClusters[bucket[localM]].pageIndex = pIdx;
            allClusters[bucket[localM]].localMeshletIndex = localM;
        }

        StreamingPageDesc desc{};
        desc.pageIndex = pIdx;
        desc.flags = pFlags;
        desc.lodMin = pageData.lodMin;
        desc.lodMax = pageData.lodMax;
        desc.meshletCount = static_cast<u32>(pageData.meshlets.size());
        desc.vertexCount = pageData.vertexCount;
        desc.meshletVertexRefCount = static_cast<u32>(pageData.meshletVertices.size());
        desc.meshletTriangleByteCount = static_cast<u32>(pageData.meshletTriangles.size());
        out.pageTable.push_back(desc);
        out.pages.push_back(std::move(pageData));
    }

    // Emit GPU cluster groups & DAG nodes
    out.groups.reserve(allGroups.size());
    for (const auto& grp : allGroups) {
        gpu::GpuClusterGroup gg{};
        gg.boundingSphere = {grp.boundingSphere.center.x, grp.boundingSphere.center.y,
                             grp.boundingSphere.center.z, grp.boundingSphere.radius};
        gg.groupError = grp.groupError;
        gg.parentError = std::numeric_limits<float>::max();
        gg.lodLevel = grp.lodLevel;
        gg.clusterStart = grp.childClusters.empty() ? 0u : grp.childClusters.front();
        gg.clusterCount = static_cast<u32>(grp.childClusters.size());
        gg.parentGroupIndex = kInvalidId;
        gg.pageIndex =
            grp.childClusters.empty() ? 0u : allClusters[grp.childClusters[0]].pageIndex;
        gg.flags = static_cast<u32>(grp.surfaceFlags);
        gg.aabbMinPad = {0.0f, 0.0f, 0.0f, 0.0f};
        out.groups.push_back(gg);
    }

    out.nodes.reserve(allClusters.size());
    for (const auto& rec : allClusters) {
        gpu::GpuDagNode node{};
        node.boundingSphere = {rec.creationSphere.center.x, rec.creationSphere.center.y,
                               rec.creationSphere.center.z, rec.creationSphere.radius};
        node.parentBoundingSphere = {rec.parentSphere.center.x, rec.parentSphere.center.y,
                                     rec.parentSphere.center.z, rec.parentSphere.radius};
        node.error = rec.creationError;
        node.parentError = rec.parentError;
        node.childOffset = rec.localMeshletIndex;
        node.childCount = 1u;
        node.groupIndex = rec.parentGroup;
        node.pageIndex = rec.pageIndex;
        node.lodLevel = rec.cluster.lodLevel;
        node.flags = static_cast<u32>(rec.cluster.surfaceFlags);
        out.nodes.push_back(node);
    }

    return out;
}

} // namespace cyprisme
