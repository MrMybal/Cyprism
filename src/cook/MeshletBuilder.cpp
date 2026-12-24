#include "detail/Trace.h"
#include "cyprisme/cook/MeshletBuilder.h"
#include "cyprisme/cook/ParallelFor.h"
#include <cyskalyr/CySkalyr.h>
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <limits>
#include <vector>

namespace cyprisme {
namespace {

[[nodiscard]] u32 packSnorm16Pair(i16 a, i16 b) noexcept {
    return static_cast<u32>(static_cast<u16>(a)) |
           (static_cast<u32>(static_cast<u16>(b)) << 16u);
}

[[nodiscard]] u32 packU16Pair(u16 a, u16 b) noexcept {
    return static_cast<u32>(a) | (static_cast<u32>(b) << 16u);
}

} // namespace

namespace {

/// One independent clusterization job: a contiguous triangle range of one submesh.
struct Lod0Task {
    u32 submeshSlot = 0;
    const u32* indices = nullptr; // global vertex indices
    std::size_t indexCount = 0;
    // Results (local vertex space, sorted unique global ids).
    std::vector<u32> localToGlobal;
    std::vector<float> localPositions;
    std::vector<meshopt_Meshlet> meshlets;
    std::vector<unsigned int> vertices;
    std::vector<unsigned char> triangles;
    std::size_t firstCluster = 0;
};

} // namespace

Result<BuiltMeshletSet> buildMeshlets(const CleanedMesh& cleaned,
                                      const MeshletBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.Meshlets");
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || mesh.indices.empty()) {
        return Result<BuiltMeshletSet>::error(StatusCode::EmptyInput, "CleanedMesh is empty");
    }

    const u32 maxVerts = std::clamp(settings.maxVertices, 3u, 256u);
    const u32 maxTris = std::clamp(settings.maxTriangles, 1u, 512u);
    const u32 minTris = std::max(1u, maxTris / 2u);
    const cookdetail::JobsScope cookPool(settings.jobs, settings.workerThreadCount);
    const u32 workers = cookPool.workers();
    const std::size_t vertexCount = mesh.positions.size();

    // 1. Task list: one per submesh, or spatially sorted chunks for very large submeshes.
    struct SubmeshInfo {
        u32 materialIndex = 0;
        SurfaceFlags flags = SurfaceFlags::DefaultOpaque;
    };
    std::vector<SubmeshInfo> subInfo;
    std::vector<std::vector<u32>> sortedIndices; // owned by chunked submeshes
    std::vector<Lod0Task> tasks;
    for (const auto& sm : mesh.submeshes) {
        if (sm.indexCount == 0u) {
            continue;
        }
        if (sm.firstIndex > mesh.indices.size() ||
            sm.indexCount > mesh.indices.size() - sm.firstIndex) {
            return Result<BuiltMeshletSet>::error(StatusCode::OutOfBounds,
                                                  "Submesh index range out of bounds");
        }
        const u32 matIdx = sm.materialIndex < mesh.materials.size() ? sm.materialIndex : 0u;
        const u32 slot = static_cast<u32>(subInfo.size());
        subInfo.push_back({matIdx, mesh.materials[matIdx].flags});

        const u32* subIndices = mesh.indices.data() + sm.firstIndex;
        const std::size_t triCount = sm.indexCount / 3u;
        const std::size_t chunkTris = settings.parallelChunkTriangles;
        if (chunkTris == 0u || triCount <= chunkTris) {
            Lod0Task t{};
            t.submeshSlot = slot;
            t.indices = subIndices;
            t.indexCount = triCount * 3u;
            tasks.push_back(std::move(t));
            continue;
        }
        auto& sorted = sortedIndices.emplace_back(triCount * 3u);
        meshopt_spatialSortTriangles(sorted.data(), subIndices, triCount * 3u,
                                     &mesh.positions[0].x, vertexCount, sizeof(cyskalyr::Vec3));
        const std::size_t chunks = (triCount + chunkTris - 1u) / chunkTris;
        for (std::size_t c = 0; c < chunks; ++c) {
            const std::size_t a = triCount * c / chunks;
            const std::size_t b = triCount * (c + 1u) / chunks;
            Lod0Task t{};
            t.submeshSlot = slot;
            t.indices = sorted.data() + a * 3u;
            t.indexCount = (b - a) * 3u;
            tasks.push_back(std::move(t));
        }
    }

    // 2. Clusterize every task in parallel, in a compact local vertex space (meshopt temporaries
    //    then scale with the task, not with the mesh).
    // Local ids are the sorted unique global ids, so the mapping is monotonic (meshopt sees the
    //    same relative vertex order as with global ids) and no O(V) table is needed per worker.
    const u32 slots = cookdetail::parallelSlotCount(tasks.size(), workers);
    std::vector<std::vector<u32>> localIndexScratch(slots);
    cookdetail::parallelFor(cookPool.jobs(), tasks.size(), workers, [&](std::size_t ti, u32 worker) {
        Lod0Task& t = tasks[ti];
        auto& localIdx = localIndexScratch[worker];
        localIdx.resize(t.indexCount);
        t.localToGlobal.assign(t.indices, t.indices + t.indexCount);
        std::sort(t.localToGlobal.begin(), t.localToGlobal.end());
        t.localToGlobal.erase(std::unique(t.localToGlobal.begin(), t.localToGlobal.end()),
                              t.localToGlobal.end());
        for (std::size_t i = 0; i < t.indexCount; ++i) {
            localIdx[i] = static_cast<u32>(
                std::lower_bound(t.localToGlobal.begin(), t.localToGlobal.end(), t.indices[i]) -
                t.localToGlobal.begin());
        }
        const std::size_t localCount = t.localToGlobal.size();
        t.localPositions.resize(localCount * 3u);
        for (std::size_t l = 0; l < localCount; ++l) {
            const cyskalyr::Vec3& pos = mesh.positions[t.localToGlobal[l]];
            t.localPositions[l * 3u + 0u] = pos.x;
            t.localPositions[l * 3u + 1u] = pos.y;
            t.localPositions[l * 3u + 2u] = pos.z;
        }

        const std::size_t bound =
            settings.spatialSplitForRt
                ? meshopt_buildMeshletsBound(t.indexCount, maxVerts, minTris)
                : meshopt_buildMeshletsBound(t.indexCount, maxVerts, maxTris);
        t.meshlets.resize(bound);
        t.vertices.resize(t.indexCount);
        t.triangles.resize(t.indexCount);
        std::size_t count = 0;
        if (settings.spatialSplitForRt) {
            count = meshopt_buildMeshletsSpatial(
                t.meshlets.data(), t.vertices.data(), t.triangles.data(), localIdx.data(),
                t.indexCount, t.localPositions.data(), localCount, sizeof(float) * 3u, maxVerts,
                minTris, maxTris, settings.spatialFillWeight);
        } else {
            count = meshopt_buildMeshlets(t.meshlets.data(), t.vertices.data(), t.triangles.data(),
                                          localIdx.data(), t.indexCount, t.localPositions.data(),
                                          localCount, sizeof(float) * 3u, maxVerts, maxTris,
                                          settings.coneWeight);
        }
        t.meshlets.resize(count);
    });

    // 3. Flatten (task order = submesh order, then chunk order) and post-process every meshlet in
    //    parallel into its final slot.
    std::size_t totalClusters = 0;
    for (auto& t : tasks) {
        t.firstCluster = totalClusters;
        totalClusters += t.meshlets.size();
    }
    BuiltMeshletSet out{};
    out.clusters.resize(totalClusters);
    std::vector<u32> clusterTask(totalClusters);
    for (u32 ti = 0; ti < static_cast<u32>(tasks.size()); ++ti) {
        std::fill_n(clusterTask.begin() + static_cast<std::ptrdiff_t>(tasks[ti].firstCluster),
                    tasks[ti].meshlets.size(), ti);
    }
    const int optimizeLevel = std::clamp(settings.meshletOptimizeLevel, 0, 9);
    cookdetail::parallelFor(cookPool.jobs(), totalClusters, workers, [&](std::size_t ci, u32) {
        Lod0Task& t = tasks[clusterTask[ci]];
        const auto& rm = t.meshlets[ci - t.firstCluster];
        unsigned int* vPtr = t.vertices.data() + rm.vertex_offset;
        unsigned char* tPtr = t.triangles.data() + rm.triangle_offset;

        meshopt_optimizeMeshletLevel(vPtr, rm.vertex_count, tPtr, rm.triangle_count,
                                     optimizeLevel);

        const meshopt_Bounds bounds =
            meshopt_computeMeshletBounds(vPtr, tPtr, rm.triangle_count, t.localPositions.data(),
                                         t.localToGlobal.size(), sizeof(float) * 3u);

        const SubmeshInfo& info = subInfo[t.submeshSlot];
        BuiltCluster& cluster = out.clusters[ci];
        cluster.materialIndex = info.materialIndex;
        cluster.lodLevel = 0u;
        cluster.groupIndex = 0u;
        cluster.surfaceFlags = info.flags;
        cluster.meshletVertices.resize(rm.vertex_count);
        for (u32 v = 0; v < rm.vertex_count; ++v) {
            cluster.meshletVertices[v] = t.localToGlobal[vPtr[v]];
        }
        cluster.meshletTriangles.assign(tPtr, tPtr + rm.triangle_count * 3u);
        cluster.boundingSphere = {{bounds.center[0], bounds.center[1], bounds.center[2]},
                                  bounds.radius};
        cluster.normalCone.axis = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]};
        cluster.normalCone.cutoff = bounds.cone_cutoff;
        cluster.geometricError = 0.0f;
        for (u32 vi : cluster.meshletVertices) {
            cluster.localAabb.expand(mesh.positions[vi]);
        }
    }, /*minItemsPerWorker=*/64u);

    // 4. Submesh ranges (serial, cluster order).
    out.submeshes.reserve(subInfo.size());
    u32 runningTriangle = 0;
    std::size_t ti = 0;
    for (u32 slot = 0; slot < static_cast<u32>(subInfo.size()); ++slot) {
        SubmeshRange range{};
        range.materialIndex = subInfo[slot].materialIndex;
        range.surfaceFlags = subInfo[slot].flags;
        range.firstMeshlet = static_cast<u32>(ti < tasks.size() ? tasks[ti].firstCluster : totalClusters);
        range.firstTriangle = runningTriangle;
        range.localAabb = cyskalyr::Aabb{};
        std::size_t clusterEnd = range.firstMeshlet;
        for (; ti < tasks.size() && tasks[ti].submeshSlot == slot; ++ti) {
            for (const auto& rm : tasks[ti].meshlets) {
                runningTriangle += rm.triangle_count;
            }
            clusterEnd = tasks[ti].firstCluster + tasks[ti].meshlets.size();
        }
        for (std::size_t c = range.firstMeshlet; c < clusterEnd; ++c) {
            range.localAabb.expand(out.clusters[c].localAabb);
        }
        range.meshletCount = static_cast<u32>(clusterEnd) - range.firstMeshlet;
        range.triangleCount = runningTriangle - range.firstTriangle;
        out.submeshes.push_back(range);
    }

    return out;
}

Result<MeshletPageData> packClustersIntoPage(
    const RawMesh& sourceMesh, const std::vector<BuiltCluster>& clusters,
    const std::vector<u32>& clusterIndices, const QuantizationConfig& quantization,
    MeshFlags meshFlags, u32 pageIndex, u32 pageFlags, std::vector<u32>* outLocalToGlobal) {
    CYI_SCOPE("Cyprisme.Cook.PackPage");
    MeshletPageData page{};
    page.pageIndex = pageIndex;
    page.flags = pageFlags;
    page.lodMin = std::numeric_limits<u32>::max();
    page.lodMax = 0u;

    const bool hasNormals = !sourceMesh.normals.empty();
    const bool hasTangents = !sourceMesh.tangents.empty();
    const bool hasUv0 = !sourceMesh.uv0.empty();
    const bool hasUv1 = !sourceMesh.uv1.empty();
    const bool hasColors = !sourceMesh.colors.empty();
    const bool hasSkin =
        !sourceMesh.skinBoneIndices.empty() && !sourceMesh.skinBoneWeights.empty();

    page.hasAttributes = hasNormals || hasTangents || hasUv0 || hasColors;
    page.hasExtraAttributes = hasUv1 || hasTangents;
    page.hasSkinning = hasSkin;

    // Validate and size everything first so the page streams are allocated once.
    std::size_t totalRefs = 0;
    std::size_t totalTriBytes = 0;
    for (u32 ci : clusterIndices) {
        if (ci >= clusters.size()) {
            return Result<MeshletPageData>::error(StatusCode::OutOfBounds,
                                                  "Cluster index out of bounds during page packing");
        }
        totalRefs += clusters[ci].meshletVertices.size();
        totalTriBytes += clusters[ci].meshletTriangles.size();
    }

    // Deterministic first-occurrence mapping from source vertex index to page-local vertex index.
    // Open-addressing hash sized by the page's references (not by the mesh vertex count).
    std::size_t tableSize = 16u;
    while (tableSize < totalRefs * 2u) {
        tableSize <<= 1u;
    }
    const std::size_t tableMask = tableSize - 1u;
    std::vector<u32> tableKeys(tableSize, kInvalidId);
    std::vector<u32> tableValues(tableSize);
    std::vector<u32> localToGlobal;
    localToGlobal.reserve(totalRefs);

    page.meshlets.reserve(clusterIndices.size());
    page.meshletVertices.reserve(totalRefs);
    page.meshletTriangles.reserve(totalTriBytes);

    const std::size_t sourceVertexCount = sourceMesh.positions.size();
    for (u32 ci : clusterIndices) {
        const auto& c = clusters[ci];
        page.lodMin = std::min(page.lodMin, c.lodLevel);
        page.lodMax = std::max(page.lodMax, c.lodLevel);

        gpu::GpuMeshlet gm{};
        gm.vertexOffset = static_cast<u32>(page.meshletVertices.size());
        gm.triangleOffset = static_cast<u32>(page.meshletTriangles.size());
        gm.vertexCount = static_cast<u32>(c.meshletVertices.size());
        gm.triangleCount = static_cast<u32>(c.meshletTriangles.size() / 3u);
        gm.boundingSphere = {c.boundingSphere.center.x, c.boundingSphere.center.y,
                             c.boundingSphere.center.z, c.boundingSphere.radius};
        gm.normalCone = {c.normalCone.axis.x, c.normalCone.axis.y, c.normalCone.axis.z,
                         c.normalCone.cutoff};
        if (hasFlag(c.surfaceFlags, SurfaceFlags::DoubleSided)) {
            gm.normalCone = {0.0f, 0.0f, 1.0f, 1.0f}; // back faces are visible: never cone cull
        }
        gm.materialIndex = c.materialIndex;
        gm.groupIndex = c.groupIndex;
        gm.flags = static_cast<u32>(c.surfaceFlags);
        gm.pageIndex = pageIndex;

        for (u32 gIdx : c.meshletVertices) {
            if (gIdx >= sourceVertexCount) {
                return Result<MeshletPageData>::error(StatusCode::OutOfBounds,
                                                      "Cluster vertex index out of bounds");
            }
            std::size_t slot = (static_cast<std::size_t>(gIdx) * 2654435761u) & tableMask;
            while (tableKeys[slot] != kInvalidId && tableKeys[slot] != gIdx) {
                slot = (slot + 1u) & tableMask;
            }
            u32 lIdx;
            if (tableKeys[slot] == kInvalidId) {
                lIdx = static_cast<u32>(localToGlobal.size());
                tableKeys[slot] = gIdx;
                tableValues[slot] = lIdx;
                localToGlobal.push_back(gIdx);
            } else {
                lIdx = tableValues[slot];
            }
            page.meshletVertices.push_back(lIdx);
        }

        page.meshletTriangles.insert(page.meshletTriangles.end(), c.meshletTriangles.begin(),
                                     c.meshletTriangles.end());
        page.meshlets.push_back(gm);
    }

    if (page.meshlets.empty()) {
        page.lodMin = 0u;
        page.lodMax = 0u;
    }

    page.vertexCount = static_cast<u32>(localToGlobal.size());

    // Populate separated position stream
    switch (quantization.positionMode) {
    case PositionQuantizationMode::Float32:
        page.positionsFloat.resize(page.vertexCount);
        for (u32 l = 0; l < page.vertexCount; ++l) {
            const cyskalyr::Vec3& p = sourceMesh.positions[localToGlobal[l]];
            page.positionsFloat[l] = {p.x, p.y, p.z, 1.0f};
        }
        break;
    case PositionQuantizationMode::Unorm16:
        page.positionsQ16.resize(page.vertexCount);
        for (u32 l = 0; l < page.vertexCount; ++l) {
            const auto q = quantizePosition16(sourceMesh.positions[localToGlobal[l]], quantization);
            page.positionsQ16[l].xyPacked = packU16Pair(q.x, q.y);
            page.positionsQ16[l].zFlagsPacked = packU16Pair(q.z, 0u);
        }
        break;
    case PositionQuantizationMode::Unorm21:
        page.positionsQ21.resize(page.vertexCount);
        for (u32 l = 0; l < page.vertexCount; ++l) {
            const u64 packed =
                quantizePosition21(sourceMesh.positions[localToGlobal[l]], quantization);
            page.positionsQ21[l].lo = static_cast<u32>(packed & 0xFFFFFFFFull);
            page.positionsQ21[l].hi = static_cast<u32>(packed >> 32u);
        }
        break;
    }

    // Populate separated attribute stream
    if (page.hasAttributes) {
        page.attributes.resize(page.vertexCount);
        if (page.hasExtraAttributes) {
            page.attributesExtra.resize(page.vertexCount);
        }
        for (u32 l = 0; l < page.vertexCount; ++l) {
            const u32 g = localToGlobal[l];
            gpu::GpuVertexAttribQuantized attr{};

            const cyskalyr::Vec3 n = hasNormals ? sourceMesh.normals[g] : cyskalyr::Vec3::up();
            const auto nOct = encodeOctahedralNormal(n);
            attr.normalOctPacked = packSnorm16Pair(nOct.x, nOct.y);

            u16 tangentSignBit = 0u;
            if (hasTangents) {
                const cyskalyr::Vec4& t = sourceMesh.tangents[g];
                const auto tOct = encodeOctahedralTangent({t.x, t.y, t.z}, t.w, tangentSignBit);
                attr.tangentOctPacked = packSnorm16Pair(tOct.x, tOct.y);
            } else {
                const auto tOct = encodeOctahedralNormal({1.0f, 0.0f, 0.0f});
                attr.tangentOctPacked = packSnorm16Pair(tOct.x, tOct.y);
            }

            const cyskalyr::Vec2 uv0 = hasUv0 ? sourceMesh.uv0[g] : cyskalyr::Vec2{0.0f, 0.0f};
            if (quantization.uvUseFloat16) {
                attr.uv0Packed = packU16Pair(floatToHalf(uv0.x), floatToHalf(uv0.y));
            } else {
                attr.uv0Packed = packU16Pair(floatToUnorm16(uv0.x), floatToUnorm16(uv0.y));
            }

            const cyskalyr::Vec4 col = hasColors ? sourceMesh.colors[g] : cyskalyr::Vec4{1.0f, 1.0f, 1.0f, 1.0f};
            attr.colorAndFlags = packColorRgba8(col);
            page.attributes[l] = attr;

            if (page.hasExtraAttributes) {
                gpu::GpuVertexAttribExtra ex{};
                const cyskalyr::Vec2 uv1 = hasUv1 ? sourceMesh.uv1[g] : cyskalyr::Vec2{0.0f, 0.0f};
                if (quantization.uvUseFloat16) {
                    ex.uv1Packed = packU16Pair(floatToHalf(uv1.x), floatToHalf(uv1.y));
                } else {
                    ex.uv1Packed = packU16Pair(floatToUnorm16(uv1.x), floatToUnorm16(uv1.y));
                }
                ex.tangentSignAndPad = static_cast<u32>(tangentSignBit);
                page.attributesExtra[l] = ex;
            }
        }
    }

    // Populate skinning stream
    if (page.hasSkinning) {
        page.skinWeights.resize(page.vertexCount);
        for (u32 l = 0; l < page.vertexCount; ++l) {
            const u32 g = localToGlobal[l];
            const auto& bi = sourceMesh.skinBoneIndices[g];
            const auto qw = quantizeSkinWeights16(sourceMesh.skinBoneWeights[g]);
            gpu::GpuSkinWeights sw{};
            sw.boneIndices01 = packU16Pair(bi[0], bi[1]);
            sw.boneIndices23 = packU16Pair(bi[2], bi[3]);
            sw.weights01 = packU16Pair(qw[0], qw[1]);
            sw.weights23 = packU16Pair(qw[2], qw[3]);
            page.skinWeights[l] = sw;
        }
        // The bones after the fourth, for a page one of whose vertices has some.
        bool more = false;
        for (u32 l = 0; l < page.vertexCount && !sourceMesh.skinBoneWeightsMore.empty() && !more; ++l) {
            for (const float w : sourceMesh.skinBoneWeightsMore[localToGlobal[l]]) {
                more |= w > 0.0f;
            }
        }
        if (more) {
            page.skinWeightsMore.resize(page.vertexCount);
            for (u32 l = 0; l < page.vertexCount; ++l) {
                const u32 g = localToGlobal[l];
                const auto& w = sourceMesh.skinBoneWeights[g];
                const auto& wm = sourceMesh.skinBoneWeightsMore[g];
                const auto& bm = sourceMesh.skinBoneIndicesMore[g];
                const auto q = quantizeSkinWeights16(
                    std::array<float, 8>{w[0], w[1], w[2], w[3], wm[0], wm[1], wm[2], wm[3]});
                page.skinWeights[l].weights01 = packU16Pair(q[0], q[1]);
                page.skinWeights[l].weights23 = packU16Pair(q[2], q[3]);
                gpu::GpuSkinWeights& sw = page.skinWeightsMore[l];
                sw.boneIndices01 = packU16Pair(bm[0], bm[1]);
                sw.boneIndices23 = packU16Pair(bm[2], bm[3]);
                sw.weights01 = packU16Pair(q[4], q[5]);
                sw.weights23 = packU16Pair(q[6], q[7]);
            }
        }
    }

    (void)meshFlags;
    if (outLocalToGlobal != nullptr) {
        *outLocalToGlobal = std::move(localToGlobal);
    }
    return page;
}

} // namespace cyprisme
