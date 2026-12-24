#include "detail/Trace.h"
#include "cyprisme/cook/DagBuilder.h"
#include "cyprisme/cook/ParallelFor.h"
#include <cyskalyr/CySkalyr.h>
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace cyprisme {
namespace {

/// A parent group's error exceeds its children's by at least this length (1e-4 cm = 1 micron).
constexpr float kMinErrorStep = 1.0e-4f;

// Per-cluster DAG metadata. Geometry lives in a parallel `std::vector<BuiltCluster>` so it can be
// handed to the page packer without a deep copy.
struct DagClusterRecord {
    u32 globalClusterId = 0;
    u32 createdByGroup = kInvalidId; // group whose simplification produced this cluster (kInvalidId for LOD0)
    u32 parentGroup = kInvalidId;    // group containing this cluster as a child
    cyskalyr::Sphere creationSphere{};
    float creationError = 0.0f;
    cyskalyr::Sphere parentSphere{};
    float parentError = std::numeric_limits<float>::max();
    u32 pageIndex = 0;
    u32 localMeshletIndex = 0;
};

struct DagGroupRecord {
    u32 groupIndex = 0;
    u32 lodLevel = 0;
    u32 materialIndex = 0;
    SurfaceFlags surfaceFlags = SurfaceFlags::DefaultOpaque;
    cyskalyr::Sphere boundingSphere{};
    float groupError = 0.0f;
    std::vector<u32> childClusters;  // clusters at lodLevel grouped together
    std::vector<u32> parentClusters; // simplified clusters produced at lodLevel + 1
};

[[nodiscard]] cyskalyr::Sphere computeStrictEnclosingSphere(
    const std::vector<cyskalyr::Sphere>& spheres, std::vector<float>& centers,
    std::vector<float>& radii) noexcept {
    if (spheres.empty()) {
        return {};
    }
    if (spheres.size() == 1u) {
        return spheres[0];
    }

    centers.resize(spheres.size() * 3u);
    radii.resize(spheres.size());
    for (std::size_t i = 0; i < spheres.size(); ++i) {
        centers[i * 3u + 0u] = spheres[i].center.x;
        centers[i * 3u + 1u] = spheres[i].center.y;
        centers[i * 3u + 2u] = spheres[i].center.z;
        radii[i] = spheres[i].radius;
    }

    const meshopt_Bounds mb = meshopt_computeSphereBounds(
        centers.data(), spheres.size(), sizeof(float) * 3u, radii.data(), sizeof(float));

    cyskalyr::Sphere out{{mb.center[0], mb.center[1], mb.center[2]}, mb.radius};
    // Guarantee mathematically strict containment of every child sphere (no float rounding shortfall)
    for (const auto& s : spheres) {
        const float req = cyskalyr::length(s.center - out.center) + s.radius;
        if (req > out.radius) {
            out.radius = req;
        }
    }
    return out;
}

[[nodiscard]] std::size_t estimateClusterBytes(const BuiltCluster& c,
                                               PositionQuantizationMode posMode,
                                               bool hasAttr, bool hasExtra, std::size_t skinStride) noexcept {
    const std::size_t posStride = (posMode == PositionQuantizationMode::Float32) ? 16u : 8u;
    const std::size_t attrStride = (hasAttr ? 16u : 0u) + (hasExtra ? 8u : 0u) + skinStride;
    return sizeof(gpu::GpuMeshlet) + c.meshletVertices.size() * (posStride + attrStride + 4u) +
           c.meshletTriangles.size();
}

/// Per-worker scratch reused across groups (no allocation proportional to the mesh vertex count).
struct GroupScratch {
    std::vector<cyskalyr::Sphere> childSpheres;
    std::vector<float> sphereCenters;
    std::vector<float> sphereRadii;
    std::vector<u32> mergedIndices;
    std::vector<u32> simplified;
    std::vector<u32> localToGlobal;
    std::vector<u32> localIndices;
    std::vector<float> localPositions;
    std::vector<meshopt_Meshlet> rawM;
    std::vector<unsigned int> rawV;
    std::vector<unsigned char> rawT;
};

/// Result of simplifying one group; committed serially in group order (deterministic).
struct GroupResult {
    cyskalyr::Sphere sphere{};
    bool progress = false;
    float groupError = 0.0f;
    std::vector<BuiltCluster> parents;
};

struct SimplifyContext {
    const RawMesh* mesh = nullptr;
    const std::vector<BuiltCluster>* clusters = nullptr;
    const std::vector<DagClusterRecord>* records = nullptr;
    const float* attrFloats = nullptr;
    const float* attrWeights = nullptr;
    std::size_t attrFloatCount = 0;
    const unsigned char* vertexLock = nullptr;
    u32 maxVerts = 64;
    u32 maxTris = 64;
    float simplifyTargetRatio = 0.5f;
    float coneWeight = 0.25f;
    int meshletOptimizeLevel = 3;
    u32 lod = 0;
};

void simplifyGroup(const SimplifyContext& ctx, const DagGroupRecord& grp, GroupScratch& s,
                   GroupResult& out) {
    const RawMesh& mesh = *ctx.mesh;
    const auto& clusters = *ctx.clusters;
    const auto& records = *ctx.records;

    // Strict enclosing sphere, max child error and merged global index list.
    s.childSpheres.clear();
    s.mergedIndices.clear();
    float maxChildError = 0.0f;
    std::size_t mergedReserve = 0;
    for (u32 cid : grp.childClusters) {
        mergedReserve += clusters[cid].meshletTriangles.size();
    }
    s.mergedIndices.reserve(mergedReserve);
    for (u32 cid : grp.childClusters) {
        const auto& rec = records[cid];
        const auto& c = clusters[cid];
        s.childSpheres.push_back(rec.creationSphere);
        if (rec.creationError > maxChildError) {
            maxChildError = rec.creationError;
        }
        for (const u8 lv : c.meshletTriangles) {
            s.mergedIndices.push_back(c.meshletVertices[lv]);
        }
    }
    out.sphere = computeStrictEnclosingSphere(s.childSpheres, s.sphereCenters, s.sphereRadii);

    const std::size_t mergedCount = s.mergedIndices.size();
    const std::size_t mergedTriCount = mergedCount / 3u;
    const std::size_t targetTris = std::max<std::size_t>(
        1u, static_cast<std::size_t>(cyskalyr::floor(static_cast<float>(mergedTriCount) *
                                                ctx.simplifyTargetRatio)));
    const std::size_t targetIndexCount = targetTris * 3u;

    s.simplified.resize(mergedCount);
    float resultError = 0.0f;
    const unsigned int simplifyOpts = meshopt_SimplifyLockBorder | meshopt_SimplifyErrorAbsolute |
                                      meshopt_SimplifySparse | meshopt_SimplifyRegularizeLight;
    const std::size_t simplifiedCount = meshopt_simplifyWithAttributes(
        s.simplified.data(), s.mergedIndices.data(), mergedCount, &mesh.positions[0].x,
        mesh.positions.size(), sizeof(cyskalyr::Vec3), ctx.attrFloatCount > 0u ? ctx.attrFloats : nullptr,
        ctx.attrFloatCount * sizeof(float), ctx.attrFloatCount > 0u ? ctx.attrWeights : nullptr,
        ctx.attrFloatCount, ctx.vertexLock, targetIndexCount, std::numeric_limits<float>::max(),
        simplifyOpts, &resultError);

    // Could not simplify this group (e.g. heavily locked seam); keep child clusters as roots
    if (simplifiedCount == 0u || simplifiedCount >= mergedCount) {
        return;
    }

    out.progress = true;
    const float absErr = cyskalyr::isFinite(resultError) ? cyskalyr::max(resultError, 0.0f) : 0.0f;
    // Strictly monotonic error guarantee: at least kMinErrorStep (a length) above every child.
    const float eps = cyskalyr::max(kMinErrorStep, maxChildError * 1e-4f);
    out.groupError = cyskalyr::max(maxChildError + eps, maxChildError + absErr);

    // Compact the simplified triangles into a dense local vertex space (sorted, so the mapping is
    // monotonic) so meshopt temporaries scale with the group size instead of the mesh size.
    s.localToGlobal.assign(s.simplified.begin(), s.simplified.begin() + simplifiedCount);
    std::sort(s.localToGlobal.begin(), s.localToGlobal.end());
    s.localToGlobal.erase(std::unique(s.localToGlobal.begin(), s.localToGlobal.end()),
                          s.localToGlobal.end());
    const std::size_t localVertexCount = s.localToGlobal.size();
    s.localPositions.resize(localVertexCount * 3u);
    for (std::size_t l = 0; l < localVertexCount; ++l) {
        const cyskalyr::Vec3& p = mesh.positions[s.localToGlobal[l]];
        s.localPositions[l * 3u + 0u] = p.x;
        s.localPositions[l * 3u + 1u] = p.y;
        s.localPositions[l * 3u + 2u] = p.z;
    }
    s.localIndices.resize(simplifiedCount);
    for (std::size_t i = 0; i < simplifiedCount; ++i) {
        const auto it =
            std::lower_bound(s.localToGlobal.begin(), s.localToGlobal.end(), s.simplified[i]);
        s.localIndices[i] = static_cast<u32>(it - s.localToGlobal.begin());
    }

    // Re-split simplified triangles into LOD+1 parent clusters
    const std::size_t mBound =
        meshopt_buildMeshletsBound(simplifiedCount, ctx.maxVerts, ctx.maxTris);
    s.rawM.resize(mBound);
    s.rawV.resize(simplifiedCount);
    s.rawT.resize(simplifiedCount);

    const std::size_t mCount = meshopt_buildMeshlets(
        s.rawM.data(), s.rawV.data(), s.rawT.data(), s.localIndices.data(), simplifiedCount,
        s.localPositions.data(), localVertexCount, sizeof(float) * 3u, ctx.maxVerts, ctx.maxTris,
        ctx.coneWeight);

    out.parents.resize(mCount);
    for (std::size_t m = 0; m < mCount; ++m) {
        const auto& rm = s.rawM[m];
        unsigned int* vPtr = s.rawV.data() + rm.vertex_offset;
        unsigned char* tPtr = s.rawT.data() + rm.triangle_offset;
        meshopt_optimizeMeshletLevel(vPtr, rm.vertex_count, tPtr, rm.triangle_count,
                                     std::clamp(ctx.meshletOptimizeLevel, 0, 9));

        const meshopt_Bounds mb =
            meshopt_computeMeshletBounds(vPtr, tPtr, rm.triangle_count, s.localPositions.data(),
                                         localVertexCount, sizeof(float) * 3u);

        BuiltCluster& pc = out.parents[m];
        pc.materialIndex = grp.materialIndex;
        pc.lodLevel = ctx.lod + 1u;
        pc.groupIndex = grp.groupIndex;
        pc.surfaceFlags = grp.surfaceFlags;
        pc.meshletVertices.resize(rm.vertex_count);
        for (u32 i = 0; i < rm.vertex_count; ++i) {
            pc.meshletVertices[i] = s.localToGlobal[vPtr[i]];
        }
        pc.meshletTriangles.assign(tPtr, tPtr + rm.triangle_count * 3u);
        pc.boundingSphere = {{mb.center[0], mb.center[1], mb.center[2]}, mb.radius};
        pc.normalCone.axis = {mb.cone_axis[0], mb.cone_axis[1], mb.cone_axis[2]};
        pc.normalCone.cutoff = mb.cone_cutoff;
        pc.geometricError = out.groupError;
        for (u32 vi : pc.meshletVertices) {
            pc.localAabb.expand(mesh.positions[vi]);
        }
    }
}

Result<BuiltDagResult> buildClusterDagImpl(const CleanedMesh& cleaned,
                                           std::vector<BuiltCluster> clusterData,
                                           const QuantizationConfig& quantization,
                                           MeshFlags meshFlags, const DagBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.Dag");
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || clusterData.empty()) {
        return Result<BuiltDagResult>::error(StatusCode::EmptyInput,
                                             "Cannot build Cluster DAG from empty meshlets");
    }

    const u32 maxVerts = std::clamp(settings.meshlet.maxVertices, 3u, 256u);
    const u32 maxTris = std::clamp(settings.meshlet.maxTriangles, 1u, 512u);
    const u32 targetGroupSize = std::max(2u, settings.targetGroupSize);
    const u32 maxLodLevels = std::max(1u, settings.maxLodLevels);
    const cookdetail::JobsScope cookPool(settings.jobs, settings.workerThreadCount);
    const u32 workers = cookPool.workers();
    const std::size_t vertexCount = mesh.positions.size();

    // Position-only remap so seam vertices sharing the exact same 3D coordinate are treated as shared.
    std::vector<unsigned int> posRemap(vertexCount);
    meshopt_generatePositionRemap(posRemap.data(), &mesh.positions[0].x, vertexCount, sizeof(cyskalyr::Vec3));

    // Optional attribute buffer for attribute-aware simplification (normals + uv0)
    const bool hasNormals = !mesh.normals.empty();
    const bool hasUv0 = !mesh.uv0.empty();
    const std::size_t attrFloatCount = (hasNormals ? 3u : 0u) + (hasUv0 ? 2u : 0u);
    std::vector<float> attrFloats;
    std::vector<float> attrWeights;
    if (attrFloatCount > 0u) {
        attrFloats.resize(vertexCount * attrFloatCount);
        for (std::size_t v = 0; v < vertexCount; ++v) {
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

    // Geometric series bound (~0.5 reduction per level) to avoid repeated reallocation.
    std::vector<DagClusterRecord> records;
    records.reserve(clusterData.size() * 2u + 16u);
    clusterData.reserve(clusterData.size() * 2u + 16u);
    std::vector<DagGroupRecord> allGroups;
    allGroups.reserve(clusterData.size() / 2u + 16u);

    // Seed LOD 0 clusters
    std::vector<u32> currentLevelIds;
    currentLevelIds.reserve(clusterData.size());
    for (std::size_t i = 0; i < clusterData.size(); ++i) {
        auto& c = clusterData[i];
        c.lodLevel = 0u;
        DagClusterRecord rec{};
        rec.globalClusterId = static_cast<u32>(i);
        rec.creationSphere = c.boundingSphere;
        rec.creationError = 0.0f;
        rec.parentSphere = c.boundingSphere;
        rec.parentError = std::numeric_limits<float>::max();
        currentLevelIds.push_back(rec.globalClusterId);
        records.push_back(rec);
    }

    u32 maxLodReached = 0u;

    // Reusable deterministic tables for boundary-locking
    std::vector<u32> posOwnerGroup(vertexCount, kInvalidId);
    std::vector<u8> posIsSharedAcrossGroups(vertexCount, 0u);
    std::vector<u8> vertexLock(vertexCount, 0u);
    // Reusable dense-remap table for per-material partitioning (always restored to kInvalidId).
    std::vector<u32> partLocal(vertexCount, kInvalidId);
    std::vector<u8> clusterGrouped;

    std::vector<u32> levelSorted;
    std::vector<unsigned int> clusterPosIndices;
    std::vector<unsigned int> clusterIndexCounts;
    std::vector<float> partPositions;
    std::vector<u32> partTouched;
    std::vector<unsigned int> partIds;
    std::vector<GroupScratch> scratch;
    std::vector<GroupResult> groupResults;

    for (u32 lod = 0; lod < maxLodLevels; ++lod) {
        if (currentLevelIds.size() <= 1u) {
            break;
        }

        // Step 1: Partition each material's clusters into groups of ~targetGroupSize.
        // Materials (and therefore surface flags) never mix across groups. Clusters are bucketed by
        // material once (stable, so per-material order matches the level order), ascending.
        levelSorted = currentLevelIds;
        std::stable_sort(levelSorted.begin(), levelSorted.end(), [&clusterData](u32 a, u32 b) {
            return clusterData[a].materialIndex < clusterData[b].materialIndex;
        });

        const std::size_t levelGroupStart = allGroups.size();
        for (std::size_t runBegin = 0; runBegin < levelSorted.size();) {
            const u32 matId = clusterData[levelSorted[runBegin]].materialIndex;
            std::size_t runEnd = runBegin + 1u;
            while (runEnd < levelSorted.size() &&
                   clusterData[levelSorted[runEnd]].materialIndex == matId) {
                ++runEnd;
            }
            const u32* matClusters = levelSorted.data() + runBegin;
            const std::size_t matCount = runEnd - runBegin;
            runBegin = runEnd;
            if (matCount <= 1u) {
                continue;
            }

            // Compact referenced position-canonical vertices into a dense local space so
            // meshopt_partitionClusters does O(material) instead of O(mesh) work per call.
            clusterPosIndices.clear();
            clusterIndexCounts.clear();
            clusterIndexCounts.reserve(matCount);
            partPositions.clear();
            partTouched.clear();
            for (std::size_t k = 0; k < matCount; ++k) {
                const auto& c = clusterData[matClusters[k]];
                clusterIndexCounts.push_back(static_cast<unsigned int>(c.meshletVertices.size()));
                for (u32 vi : c.meshletVertices) {
                    const u32 pv = posRemap[vi];
                    u32 local = partLocal[pv];
                    if (local == kInvalidId) {
                        local = static_cast<u32>(partTouched.size());
                        partLocal[pv] = local;
                        partTouched.push_back(pv);
                        partPositions.push_back(mesh.positions[pv].x);
                        partPositions.push_back(mesh.positions[pv].y);
                        partPositions.push_back(mesh.positions[pv].z);
                    }
                    clusterPosIndices.push_back(local);
                }
            }
            for (u32 pv : partTouched) {
                partLocal[pv] = kInvalidId;
            }

            partIds.assign(matCount, 0u);
            const std::size_t partCount = meshopt_partitionClusters(
                partIds.data(), clusterPosIndices.data(), clusterPosIndices.size(),
                clusterIndexCounts.data(), matCount, partPositions.data(), partTouched.size(),
                sizeof(float) * 3u, targetGroupSize);

            std::vector<std::vector<u32>> buckets(partCount);
            for (std::size_t i = 0; i < matCount; ++i) {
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
                grp.surfaceFlags = clusterData[bucket[0]].surfaceFlags;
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
        clusterGrouped.assign(clusterData.size(), 0u);

        // Mark group membership on currentLevelIds
        for (std::size_t gi = levelGroupStart; gi < levelGroupEnd; ++gi) {
            const u32 groupId = allGroups[gi].groupIndex;
            for (u32 cid : allGroups[gi].childClusters) {
                clusterGrouped[cid] = 1u;
                for (u32 vi : clusterData[cid].meshletVertices) {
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
            if (clusterGrouped[cid] == 0u) {
                const u32 sentinel = 0xFFFFFFFEu - cid;
                for (u32 vi : clusterData[cid].meshletVertices) {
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
        for (std::size_t v = 0; v < vertexCount; ++v) {
            vertexLock[v] = posIsSharedAcrossGroups[posRemap[v]] ? static_cast<u8>(meshopt_SimplifyVertex_Lock) : u8{0};
        }

        // Step 3a (parallel): simplify each group with locked outer boundaries and split the result
        // into LOD+1 parent clusters. Groups only read shared state and write their own slot.
        const std::size_t levelGroupCount = levelGroupEnd - levelGroupStart;
        SimplifyContext ctx{};
        ctx.mesh = &mesh;
        ctx.clusters = &clusterData;
        ctx.records = &records;
        ctx.attrFloats = attrFloats.data();
        ctx.attrWeights = attrWeights.data();
        ctx.attrFloatCount = attrFloatCount;
        ctx.vertexLock = vertexLock.data();
        ctx.maxVerts = maxVerts;
        ctx.maxTris = maxTris;
        ctx.simplifyTargetRatio = settings.simplifyTargetRatio;
        ctx.coneWeight = settings.meshlet.coneWeight;
        ctx.meshletOptimizeLevel = settings.meshlet.meshletOptimizeLevel;
        ctx.lod = lod;

        groupResults.clear();
        groupResults.resize(levelGroupCount);
        const u32 slots = cookdetail::parallelSlotCount(levelGroupCount, workers);
        if (scratch.size() < slots) {
            scratch.resize(slots);
        }
        cookdetail::parallelFor(cookPool.jobs(), levelGroupCount, workers, [&](std::size_t k, u32 worker) {
            simplifyGroup(ctx, allGroups[levelGroupStart + k], scratch[worker], groupResults[k]);
        });

        // Step 3b (serial, group order): commit results so cluster ids are thread-count independent.
        std::vector<u32> nextLevelIds;
        bool anyProgress = false;
        for (std::size_t k = 0; k < levelGroupCount; ++k) {
            auto& grp = allGroups[levelGroupStart + k];
            GroupResult& res = groupResults[k];
            grp.boundingSphere = res.sphere;
            if (!res.progress) {
                continue;
            }

            anyProgress = true;
            grp.groupError = res.groupError;

            // Update child clusters to point to this parent group
            for (u32 cid : grp.childClusters) {
                records[cid].parentGroup = grp.groupIndex;
                records[cid].parentSphere = grp.boundingSphere;
                records[cid].parentError = grp.groupError;
            }

            grp.parentClusters.reserve(res.parents.size());
            for (auto& pc : res.parents) {
                DagClusterRecord parentRec{};
                parentRec.globalClusterId = static_cast<u32>(records.size());
                parentRec.createdByGroup = grp.groupIndex;
                // Crucial crack-free invariant: creationSphere & creationError are the group's exact values
                // so that EVERY sibling produced by `grp` evaluates identically against `grp`'s children!
                parentRec.creationSphere = grp.boundingSphere;
                parentRec.creationError = grp.groupError;
                parentRec.parentSphere = grp.boundingSphere;
                parentRec.parentError = std::numeric_limits<float>::max();

                grp.parentClusters.push_back(parentRec.globalClusterId);
                nextLevelIds.push_back(parentRec.globalClusterId);
                records.push_back(parentRec);
                clusterData.push_back(std::move(pc));
            }
            res.parents.clear();
        }

        if (!anyProgress || nextLevelIds.empty()) {
            break;
        }
        maxLodReached = lod + 1u;
        currentLevelIds = std::move(nextLevelIds);
    }

    // Release LOD-loop scratch before page packing.
    groupResults = {};
    scratch = {};
    posOwnerGroup = {};
    posIsSharedAcrossGroups = {};
    vertexLock = {};
    partLocal = {};
    attrFloats = {};

    // Step 4: Paginate clusters into streaming pages.
    // Page 0 (Root Page) holds the coarsest clusters (all root clusters where parentGroup == kInvalidId,
    // plus coarsest LOD levels). Remaining finer clusters are packed deterministically from coarse to fine
    // into pages of ~targetPageSizeBytes.
    const u32 targetPageBytes = std::max(4096u, settings.targetPageSizeBytes);
    const bool hasAttr = !mesh.normals.empty() || !mesh.tangents.empty() || !mesh.uv0.empty() ||
                         !mesh.colors.empty();
    const bool hasExtra = !mesh.uv1.empty() || !mesh.tangents.empty();
    const bool hasSkin = !mesh.skinBoneIndices.empty() && !mesh.skinBoneWeights.empty();
    // 16 bytes for four bones, as much for those after them.
    const std::size_t skinStride = !hasSkin ? 0u : mesh.skinBoneIndicesMore.empty() ? 16u : 32u;

    std::vector<u32> rootClusterIds;
    std::vector<u32> streamClusterIds;
    rootClusterIds.reserve(records.size());
    streamClusterIds.reserve(records.size());

    for (const auto& rec : records) {
        if (rec.parentGroup == kInvalidId) {
            rootClusterIds.push_back(rec.globalClusterId);
        } else {
            streamClusterIds.push_back(rec.globalClusterId);
        }
    }

    // Sort streaming clusters from coarsest LOD to finest LOD, then by groupIndex for spatial locality
    std::stable_sort(streamClusterIds.begin(), streamClusterIds.end(),
                     [&records, &clusterData](u32 a, u32 b) {
                         const auto& ca = clusterData[a];
                         const auto& cb = clusterData[b];
                         if (ca.lodLevel != cb.lodLevel) {
                             return ca.lodLevel > cb.lodLevel;
                         }
                         const auto& ra = records[a];
                         const auto& rb = records[b];
                         if (ra.parentGroup != rb.parentGroup) {
                             return ra.parentGroup < rb.parentGroup;
                         }
                         return ra.globalClusterId < rb.globalClusterId;
                     });

    std::vector<std::vector<u32>> pageBuckets;
    pageBuckets.push_back(std::move(rootClusterIds));

    // Pack non-root clusters into pages sized around targetPageBytes
    std::vector<u32> curBucket;
    std::size_t curBytes = 0;
    for (u32 cid : streamClusterIds) {
        const std::size_t est = estimateClusterBytes(clusterData[cid], quantization.positionMode,
                                                     hasAttr, hasExtra, skinStride);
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

    const std::size_t pageCount = pageBuckets.size();
    BuiltDagResult out{};
    out.maxLodLevel = maxLodReached;
    out.pages.resize(pageCount);
    out.pageTable.resize(pageCount);
    if (settings.keepPageVertexMaps) {
        out.pageVertexMaps.resize(pageCount);
    }

    // Pages are independent: pack in parallel into per-page slots.
    std::vector<Status> pageStatus(pageCount, Status::ok());
    cookdetail::parallelFor(cookPool.jobs(), pageCount, workers, [&](std::size_t p, u32) {
        const u32 pIdx = static_cast<u32>(p);
        const u32 pFlags = (pIdx == 0u) ? static_cast<u32>(StreamingPageFlags::RootPage) : 0u;
        auto pageRes = packClustersIntoPage(
            mesh, clusterData, pageBuckets[p], quantization, meshFlags, pIdx, pFlags,
            settings.keepPageVertexMaps ? &out.pageVertexMaps[p] : nullptr);
        if (!pageRes) {
            pageStatus[p] = pageRes.status();
            return;
        }
        MeshletPageData& pageData = out.pages[p];
        pageData = pageRes.takeValue();

        StreamingPageDesc desc{};
        desc.pageIndex = pIdx;
        desc.flags = pFlags;
        desc.lodMin = pageData.lodMin;
        desc.lodMax = pageData.lodMax;
        desc.meshletCount = static_cast<u32>(pageData.meshlets.size());
        desc.vertexCount = pageData.vertexCount;
        desc.meshletVertexRefCount = static_cast<u32>(pageData.meshletVertices.size());
        desc.meshletTriangleByteCount = static_cast<u32>(pageData.meshletTriangles.size());
        out.pageTable[p] = desc;
    }, /*minItemsPerWorker=*/4u);
    for (std::size_t p = 0; p < pageCount; ++p) {
        if (!pageStatus[p]) {
            return pageStatus[p];
        }
    }
    for (u32 pIdx = 0; pIdx < static_cast<u32>(pageCount); ++pIdx) {
        const auto& bucket = pageBuckets[pIdx];
        for (u32 localM = 0; localM < static_cast<u32>(bucket.size()); ++localM) {
            records[bucket[localM]].pageIndex = pIdx;
            records[bucket[localM]].localMeshletIndex = localM;
        }
    }

    // Node order (traversal contract, see `DagTraversalData`): the children of each group are
    // contiguous (ascending group index), root clusters come last; stable by cluster id within a
    // group. Counting sort: O(nodes + groups).
    const std::size_t nodeCount = records.size();
    const std::size_t groupCount = allGroups.size();
    std::vector<u32> groupFirst(groupCount + 1u, 0u);
    for (const auto& rec : records) {
        if (rec.parentGroup != kInvalidId) {
            ++groupFirst[rec.parentGroup + 1u];
        }
    }
    for (std::size_t g = 0; g < groupCount; ++g) {
        groupFirst[g + 1u] += groupFirst[g];
    }
    const u32 rootStart = groupFirst[groupCount];
    std::vector<u32> nodeOrder(nodeCount); // new node index -> cluster id
    {
        std::vector<u32> cursor(groupFirst.begin(), groupFirst.end() - 1);
        u32 rootCursor = rootStart;
        for (u32 cid = 0; cid < static_cast<u32>(nodeCount); ++cid) {
            const u32 pg = records[cid].parentGroup;
            nodeOrder[pg != kInvalidId ? cursor[pg]++ : rootCursor++] = cid;
        }
    }

    // Subtree cull spheres, bottom-up (a child's creating group always precedes the group).
    std::vector<cyskalyr::Sphere> cullSpheres(groupCount);
    {
        std::vector<cyskalyr::Sphere> spheres;
        std::vector<float> centers;
        std::vector<float> radii;
        for (std::size_t g = 0; g < groupCount; ++g) {
            spheres.clear();
            for (u32 cid : allGroups[g].childClusters) {
                spheres.push_back(clusterData[cid].boundingSphere);
                const u32 cg = records[cid].createdByGroup;
                if (cg != kInvalidId && cg < g) {
                    spheres.push_back(cullSpheres[cg]);
                }
            }
            cullSpheres[g] = computeStrictEnclosingSphere(spheres, centers, radii);
        }
    }

    // Emit GPU cluster groups & DAG nodes
    out.groups.reserve(groupCount);
    for (std::size_t g = 0; g < groupCount; ++g) {
        const auto& grp = allGroups[g];
        gpu::GpuClusterGroup gg{};
        gg.boundingSphere = {grp.boundingSphere.center.x, grp.boundingSphere.center.y,
                             grp.boundingSphere.center.z, grp.boundingSphere.radius};
        gg.groupError = grp.groupError;
        float maxChildError = 0.0f;
        for (u32 cid : grp.childClusters) {
            maxChildError = std::max(maxChildError, records[cid].creationError);
        }
        gg.parentError = maxChildError;
        gg.lodLevel = grp.lodLevel;
        // Children range in `dagNodes` (empty when the group could not be simplified: its
        // clusters then stay roots).
        gg.clusterStart = groupFirst[g];
        gg.clusterCount = groupFirst[g + 1u] - groupFirst[g];
        // A group feeds several parent groups in a DAG; use `DagTraversalData` to walk it.
        gg.parentGroupIndex = kInvalidId;
        gg.pageIndex = grp.childClusters.empty() ? 0u : records[grp.childClusters[0]].pageIndex;
        gg.flags = static_cast<u32>(grp.surfaceFlags);
        gg.aabbMinPad = {0.0f, 0.0f, 0.0f, 0.0f};
        out.groups.push_back(gg);
    }

    out.nodes.reserve(nodeCount);
    out.traversal.nodeCreatedByGroup.reserve(nodeCount);
    for (u32 cid : nodeOrder) {
        const auto& rec = records[cid];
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
        node.lodLevel = clusterData[cid].lodLevel;
        node.flags = static_cast<u32>(clusterData[cid].surfaceFlags);
        out.nodes.push_back(node);
        out.traversal.nodeCreatedByGroup.push_back(rec.createdByGroup);
    }
    out.traversal.groupCullSpheres = std::move(cullSpheres);
    out.traversal.rootNodeStart = rootStart;

    return out;
}

} // namespace

Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, const BuiltMeshletSet& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings) {
    return buildClusterDagImpl(cleaned, lod0Meshlets.clusters, quantization, meshFlags, settings);
}

Result<BuiltDagResult> buildClusterDag(
    const CleanedMesh& cleaned, BuiltMeshletSet&& lod0Meshlets,
    const QuantizationConfig& quantization, MeshFlags meshFlags,
    const DagBuildSettings& settings) {
    return buildClusterDagImpl(cleaned, std::move(lod0Meshlets.clusters), quantization, meshFlags,
                               settings);
}

} // namespace cyprisme
