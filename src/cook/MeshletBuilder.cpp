#include "cyprisme/cook/MeshletBuilder.h"
#include "cyprisme/cook/ParallelFor.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <cmath>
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

Result<BuiltMeshletSet> buildMeshlets(const CleanedMesh& cleaned,
                                      const MeshletBuildSettings& settings) {
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || mesh.indices.empty()) {
        return Result<BuiltMeshletSet>::error(StatusCode::EmptyInput, "CleanedMesh is empty");
    }

    const u32 maxVerts = std::clamp(settings.maxVertices, 3u, 256u);
    const u32 maxTris = std::clamp(settings.maxTriangles, 1u, 512u);
    const u32 minTris = std::max(1u, maxTris / 2u);

    const u32 workers = cookdetail::resolveWorkerCount(settings.workerThreadCount);

    BuiltMeshletSet out{};
    out.submeshes.reserve(mesh.submeshes.size());

    u32 runningTriangle = 0;

    for (const auto& sm : mesh.submeshes) {
        if (sm.indexCount == 0u) {
            continue;
        }
        const u32 matIdx = sm.materialIndex < mesh.materials.size() ? sm.materialIndex : 0u;
        const SurfaceFlags sf = mesh.materials[matIdx].flags;
        const u32 firstMeshlet = static_cast<u32>(out.clusters.size());
        const u32 firstTri = runningTriangle;
        Aabb3f smAabb = Aabb3f::empty();

        const u32* subIndices = mesh.indices.data() + sm.firstIndex;
        const std::size_t bound =
            settings.spatialSplitForRt
                ? meshopt_buildMeshletsBound(sm.indexCount, maxVerts, minTris)
                : meshopt_buildMeshletsBound(sm.indexCount, maxVerts, maxTris);

        std::vector<meshopt_Meshlet> rawMeshlets(bound);
        std::vector<unsigned int> rawVerts(sm.indexCount);
        std::vector<unsigned char> rawTris(sm.indexCount);

        std::size_t count = 0;
        if (settings.spatialSplitForRt) {
            count = meshopt_buildMeshletsSpatial(
                rawMeshlets.data(), rawVerts.data(), rawTris.data(), subIndices, sm.indexCount,
                &mesh.positions[0].x, mesh.positions.size(), sizeof(Vec3), maxVerts, minTris,
                maxTris, settings.spatialFillWeight);
        } else {
            count = meshopt_buildMeshlets(
                rawMeshlets.data(), rawVerts.data(), rawTris.data(), subIndices, sm.indexCount,
                &mesh.positions[0].x, mesh.positions.size(), sizeof(Vec3), maxVerts, maxTris,
                settings.coneWeight);
        }

        // Per-meshlet post-processing is independent: run it in parallel into pre-sized slots,
        // then accumulate submesh bounds/triangle counts serially in meshlet order.
        out.clusters.resize(static_cast<std::size_t>(firstMeshlet) + count);
        const int optimizeLevel = std::clamp(settings.meshletOptimizeLevel, 0, 9);
        cookdetail::parallelFor(count, workers, [&](std::size_t m, u32) {
            const auto& rm = rawMeshlets[m];
            unsigned int* vPtr = rawVerts.data() + rm.vertex_offset;
            unsigned char* tPtr = rawTris.data() + rm.triangle_offset;

            meshopt_optimizeMeshletLevel(vPtr, rm.vertex_count, tPtr, rm.triangle_count,
                                         optimizeLevel);

            const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
                vPtr, tPtr, rm.triangle_count, &mesh.positions[0].x, mesh.positions.size(),
                sizeof(Vec3));

            BuiltCluster& cluster = out.clusters[firstMeshlet + m];
            cluster.materialIndex = matIdx;
            cluster.lodLevel = 0u;
            cluster.groupIndex = 0u;
            cluster.surfaceFlags = sf;
            cluster.meshletVertices.assign(vPtr, vPtr + rm.vertex_count);
            cluster.meshletTriangles.assign(tPtr, tPtr + rm.triangle_count * 3u);
            cluster.boundingSphere = {{bounds.center[0], bounds.center[1], bounds.center[2]},
                                      bounds.radius};
            cluster.normalCone.apex = {bounds.cone_apex[0], bounds.cone_apex[1],
                                       bounds.cone_apex[2]};
            cluster.normalCone.axis = {bounds.cone_axis[0], bounds.cone_axis[1],
                                       bounds.cone_axis[2]};
            cluster.normalCone.cutoff = bounds.cone_cutoff;
            cluster.geometricError = 0.0f;

            for (u32 vi : cluster.meshletVertices) {
                cluster.localAabb.expand(mesh.positions[vi]);
            }
        }, /*minItemsPerWorker=*/64u);
        for (std::size_t m = 0; m < count; ++m) {
            smAabb.expandBox(out.clusters[firstMeshlet + m].localAabb);
            runningTriangle += rawMeshlets[m].triangle_count;
        }

        SubmeshRange range{};
        range.materialIndex = matIdx;
        range.firstMeshlet = firstMeshlet;
        range.meshletCount = static_cast<u32>(out.clusters.size()) - firstMeshlet;
        range.firstTriangle = firstTri;
        range.triangleCount = runningTriangle - firstTri;
        range.surfaceFlags = sf;
        range.localAabb = smAabb;
        out.submeshes.push_back(range);
    }

    return out;
}

Result<MeshletPageData> packClustersIntoPage(
    const RawMesh& sourceMesh, const std::vector<BuiltCluster>& clusters,
    const std::vector<u32>& clusterIndices, const QuantizationConfig& quantization,
    MeshFlags meshFlags, u32 pageIndex, u32 pageFlags, std::vector<u32>* outLocalToGlobal) {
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
            const Vec3& p = sourceMesh.positions[localToGlobal[l]];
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

            const Vec3 n = hasNormals ? sourceMesh.normals[g] : Vec3{0.0f, 1.0f, 0.0f};
            const auto nOct = encodeOctahedralNormal(n);
            attr.normalOctPacked = packSnorm16Pair(nOct.x, nOct.y);

            u16 tangentSignBit = 0u;
            if (hasTangents) {
                const Vec4& t = sourceMesh.tangents[g];
                const auto tOct = encodeOctahedralTangent({t.x, t.y, t.z}, t.w, tangentSignBit);
                attr.tangentOctPacked = packSnorm16Pair(tOct.x, tOct.y);
            } else {
                const auto tOct = encodeOctahedralNormal({1.0f, 0.0f, 0.0f});
                attr.tangentOctPacked = packSnorm16Pair(tOct.x, tOct.y);
            }

            const Vec2 uv0 = hasUv0 ? sourceMesh.uv0[g] : Vec2{0.0f, 0.0f};
            if (quantization.uvUseFloat16) {
                attr.uv0Packed = packU16Pair(floatToHalf(uv0.x), floatToHalf(uv0.y));
            } else {
                attr.uv0Packed = packU16Pair(floatToUnorm16(uv0.x), floatToUnorm16(uv0.y));
            }

            const Vec4 col = hasColors ? sourceMesh.colors[g] : Vec4{1.0f, 1.0f, 1.0f, 1.0f};
            attr.colorAndFlags = packColorRgba8(col);
            page.attributes[l] = attr;

            if (page.hasExtraAttributes) {
                gpu::GpuVertexAttribExtra ex{};
                const Vec2 uv1 = hasUv1 ? sourceMesh.uv1[g] : Vec2{0.0f, 0.0f};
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
    }

    (void)meshFlags;
    if (outLocalToGlobal != nullptr) {
        *outLocalToGlobal = std::move(localToGlobal);
    }
    return page;
}

} // namespace cyprisme
