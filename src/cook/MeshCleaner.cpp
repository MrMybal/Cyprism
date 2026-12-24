#include "detail/Trace.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/cook/ParallelFor.h"
#include <cyskalyr/CySkalyr.h>
#include "detail/MeshoptApi.h"
#include "detail/Directions.h"
#include "cook/VertexFrames.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

namespace cyprisme {
namespace sk = cyskalyr;

namespace {

using detail::kMinDirectionLength;

[[nodiscard]] inline bool isFiniteVec2(const cyskalyr::Vec2& v) noexcept {
    return sk::isFinite(v.x) && sk::isFinite(v.y);
}

[[nodiscard]] inline bool isFiniteVec3(const cyskalyr::Vec3& v) noexcept {
    return sk::isFinite(v.x) && sk::isFinite(v.y) && sk::isFinite(v.z);
}

[[nodiscard]] inline bool isFiniteVec4(const cyskalyr::Vec4& v) noexcept {
    return sk::isFinite(v.x) && sk::isFinite(v.y) && sk::isFinite(v.z) && sk::isFinite(v.w);
}

void remapMorphTargets(std::vector<MorphTargetData>& morphTargets,
                       const std::vector<unsigned int>& remap, std::size_t newVertexCount) {
    for (auto& mt : morphTargets) {
        std::vector<MorphTargetDelta> next;
        next.reserve(mt.deltas.size());
        std::vector<u8> seen(newVertexCount, 0u);
        for (const auto& d : mt.deltas) {
            if (d.vertexIndex >= remap.size()) {
                continue;
            }
            const u32 dst = remap[d.vertexIndex];
            if (dst == ~0u || dst >= newVertexCount) {
                continue;
            }
            if (seen[dst] == 0u) {
                seen[dst] = 1u;
                next.push_back({dst, d.positionDelta, d.normalDelta});
            }
        }
        std::stable_sort(next.begin(), next.end(),
                         [](const MorphTargetDelta& a, const MorphTargetDelta& b) {
                             return a.vertexIndex < b.vertexIndex;
                         });
        mt.deltas = std::move(next);
    }
}

/// A triangle without area, or whose area is only the rounding of its corners. The test is relative
/// to the longest edge, in f64: areas are the square of a length (their square, the fourth power),
/// and a f32 loses those of a triangle of a few microns.
[[nodiscard]] inline bool isDegenerateTriangle(const sk::Vec3& p0, const sk::Vec3& p1, const sk::Vec3& p2,
                                               const CleanSettings& settings) noexcept {
    const sk::DVec3 a{p0};
    const sk::DVec3 ab = sk::DVec3{p1} - a;
    const sk::DVec3 ac = sk::DVec3{p2} - a;
    const double crossSq = sk::lengthSquared(sk::cross(ab, ac));
    const double longestSq =
        std::max({sk::lengthSquared(ab), sk::lengthSquared(ac), sk::lengthSquared(ac - ab)});
    // Too large for the f32 cross products of the normals (edges of ten thousand kilometres).
    if (!(crossSq <= static_cast<double>(std::numeric_limits<float>::max()))) {
        return true;
    }
    return crossSq <= static_cast<double>(settings.degenerateAreaEpsilon) ||
           crossSq <= static_cast<double>(settings.degenerateRelativeEpsilon) * longestSq * longestSq;
}

} // namespace

Result<CleanedMesh> cleanMesh(const RawMesh& input, const CleanSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.Clean");
    const cookdetail::JobsScope cookPool(settings.jobs, settings.workerThreadCount);
    if (input.positions.empty()) {
        return Result<CleanedMesh>::error(StatusCode::EmptyInput, "RawMesh has no positions");
    }

    const std::size_t inVertCount = input.positions.size();
    RawMesh work = input;

    // Synthesize indices if unindexed triangle soup.
    if (work.indices.empty()) {
        if (inVertCount < 3 || (inVertCount % 3) != 0) {
            return Result<CleanedMesh>::error(
                StatusCode::InvalidArgument,
                "Unindexed RawMesh position count must be a non-zero multiple of 3");
        }
        work.indices.resize(inVertCount);
        for (std::size_t i = 0; i < inVertCount; ++i) {
            work.indices[i] = static_cast<u32>(i);
        }
    }

    if (work.indices.size() < 3 || (work.indices.size() % 3) != 0) {
        return Result<CleanedMesh>::error(StatusCode::InvalidArgument,
                                          "RawMesh index count must be a non-zero multiple of 3");
    }

    // Validate optional attribute array sizes
    const auto checkAttrSize = [inVertCount](std::size_t sz, const char* name) -> Status {
        if (sz != 0 && sz != inVertCount) {
            return Status::error(StatusCode::InvalidArgument,
                                 std::string(name) + " size does not match positions count");
        }
        return Status::ok();
    };
    if (auto st = checkAttrSize(work.normals.size(), "normals"); !st) return st;
    if (auto st = checkAttrSize(work.tangents.size(), "tangents"); !st) return st;
    if (auto st = checkAttrSize(work.uv0.size(), "uv0"); !st) return st;
    if (auto st = checkAttrSize(work.uv1.size(), "uv1"); !st) return st;
    if (auto st = checkAttrSize(work.colors.size(), "colors"); !st) return st;
    if (auto st = checkAttrSize(work.skinBoneIndices.size(), "skinBoneIndices"); !st) return st;
    if (auto st = checkAttrSize(work.skinBoneWeights.size(), "skinBoneWeights"); !st) return st;
    if (work.skinBoneIndices.empty() != work.skinBoneWeights.empty()) {
        return Result<CleanedMesh>::error(
            StatusCode::InvalidArgument,
            "skinBoneIndices and skinBoneWeights must both be present or both empty");
    }
    // The bones after the fourth.
    if (auto st = checkAttrSize(work.skinBoneIndicesMore.size(), "skinBoneIndicesMore"); !st) return st;
    if (work.skinBoneIndicesMore.size() != work.skinBoneWeightsMore.size() ||
        (work.skinBoneIndices.empty() && !work.skinBoneIndicesMore.empty())) {
        return Result<CleanedMesh>::error(StatusCode::InvalidArgument,
                                          "skinBoneIndicesMore and skinBoneWeightsMore go together, after the first four bones");
    }

    // Ensure at least one material and submesh
    if (work.materials.empty()) {
        work.materials.push_back(MaterialSlot{"default", SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    }
    if (work.submeshes.empty()) {
        work.submeshes.push_back(RawSubmesh{0u, 0u, static_cast<u32>(work.indices.size())});
    }

    // Sanitize non-finite optional attributes to deterministic defaults
    for (auto& n : work.normals) {
        if (!isFiniteVec3(n)) {
            n = cyskalyr::Vec3::up();
        }
    }
    for (auto& t : work.tangents) {
        if (!isFiniteVec4(t)) {
            t = {1.0f, 0.0f, 0.0f, 1.0f};
        }
    }
    for (auto& uv : work.uv0) {
        if (!isFiniteVec2(uv)) {
            uv = {0.0f, 0.0f};
        }
    }
    for (auto& uv : work.uv1) {
        if (!isFiniteVec2(uv)) {
            uv = {0.0f, 0.0f};
        }
    }
    for (auto& c : work.colors) {
        if (!isFiniteVec4(c)) {
            c = {1.0f, 1.0f, 1.0f, 1.0f};
        }
    }

    CleanStats stats{};
    stats.inputVertices = static_cast<u32>(inVertCount);
    stats.inputTriangles = static_cast<u32>(work.indices.size() / 3u);

    // Filter invalid / degenerate triangles per submesh
    std::vector<u32> cleanIndices;
    cleanIndices.reserve(work.indices.size());
    std::vector<RawSubmesh> cleanSubmeshes;
    cleanSubmeshes.reserve(work.submeshes.size());

    for (const auto& sm : work.submeshes) {
        if (sm.firstIndex > work.indices.size() ||
            sm.indexCount > work.indices.size() - sm.firstIndex || (sm.indexCount % 3u) != 0u) {
            return Result<CleanedMesh>::error(StatusCode::OutOfBounds,
                                              "RawSubmesh index range is out of bounds");
        }
        const u32 matIdx =
            sm.materialIndex < work.materials.size() ? sm.materialIndex : 0u;
        const u32 outFirst = static_cast<u32>(cleanIndices.size());

        for (u32 i = 0; i < sm.indexCount; i += 3u) {
            const u32 i0 = work.indices[sm.firstIndex + i + 0u];
            const u32 i1 = work.indices[sm.firstIndex + i + 1u];
            const u32 i2 = work.indices[sm.firstIndex + i + 2u];
            if (i0 >= inVertCount || i1 >= inVertCount || i2 >= inVertCount) {
                ++stats.removedInvalidTriangles;
                continue;
            }
            const cyskalyr::Vec3& p0 = work.positions[i0];
            const cyskalyr::Vec3& p1 = work.positions[i1];
            const cyskalyr::Vec3& p2 = work.positions[i2];
            if (!isFiniteVec3(p0) || !isFiniteVec3(p1) || !isFiniteVec3(p2)) {
                ++stats.removedInvalidTriangles;
                continue;
            }
            if (settings.removeDegenerateTriangles) {
                if (i0 == i1 || i1 == i2 || i2 == i0) {
                    ++stats.removedDegenerateTriangles;
                    continue;
                }
                if (isDegenerateTriangle(p0, p1, p2, settings)) {
                    ++stats.removedDegenerateTriangles;
                    continue;
                }
            }
            cleanIndices.push_back(i0);
            cleanIndices.push_back(i1);
            cleanIndices.push_back(i2);
        }

        const u32 outCount = static_cast<u32>(cleanIndices.size()) - outFirst;
        if (outCount > 0u) {
            cleanSubmeshes.push_back(RawSubmesh{matIdx, outFirst, outCount});
        }
    }

    if (cleanIndices.empty()) {
        return Result<CleanedMesh>::error(StatusCode::EmptyInput,
                                          "All triangles were invalid or degenerate");
    }

    work.indices = std::move(cleanIndices);
    work.submeshes = std::move(cleanSubmeshes);

    // Generate deterministic area-weighted normals if missing (this adds vertices on the sharp edges)
    if (work.normals.empty() && settings.generateMissingNormals) {
        cookdetail::generateVertexNormals(work, settings.normalCreaseAngleRadians, cookPool.jobs(), cookPool.workers());
        stats.generatedNormals = true;
    } else {
        for (auto& n : work.normals) {
            n = cyskalyr::normalizeOr(n, cyskalyr::Vec3::up(), kMinDirectionLength);
        }
    }

    // Generate MikkTSpace-compatible tangents if missing and UV0 + normals are present (this adds a
    // vertex on each mirrored UV seam)
    if (work.tangents.empty() && settings.generateMissingTangents && !work.normals.empty() &&
        !work.uv0.empty()) {
        cookdetail::generateVertexTangents(work, cookPool.jobs(), cookPool.workers());
        stats.generatedTangents = true;
    }

    // Helper to remap all vertex streams given a remap table
    const u32 workers = cookPool.workers();
    const auto applyRemap = [&](const std::vector<unsigned int>& remap, std::size_t uniqueCount) {
        // Streams and the index buffer are independent: remap them in parallel.
        std::vector<std::function<void()>> jobs;
        auto addStream = [&](auto& vec) {
            if (vec.empty()) {
                return;
            }
            jobs.emplace_back([&vec, &remap, uniqueCount]() {
                using Elem = typename std::decay_t<decltype(vec)>::value_type;
                std::vector<Elem> dst(uniqueCount);
                meshopt_remapVertexBuffer(dst.data(), vec.data(), vec.size(), sizeof(Elem),
                                          remap.data());
                vec = std::move(dst);
            });
        };
        addStream(work.positions);
        addStream(work.normals);
        addStream(work.tangents);
        addStream(work.uv0);
        addStream(work.uv1);
        addStream(work.colors);
        addStream(work.skinBoneIndices);
        addStream(work.skinBoneWeights);
        addStream(work.skinBoneIndicesMore);
        addStream(work.skinBoneWeightsMore);
        jobs.emplace_back([&]() {
            meshopt_remapIndexBuffer(work.indices.data(), work.indices.data(), work.indices.size(),
                                     remap.data());
        });
        cookdetail::parallelFor(cookPool.jobs(), jobs.size(), workers, [&](std::size_t j, u32) { jobs[j](); });

        if (!work.morphTargets.empty()) {
            remapMorphTargets(work.morphTargets, remap, uniqueCount);
        }
    };

    // Weld identical vertices (skip merging across distinct morph deltas if morph targets exist)
    std::vector<unsigned int> weldRemap; // pending (not yet applied) weld remap, if any
    std::size_t weldUnique = 0;
    if (settings.weldVertices && work.morphTargets.empty()) {
        std::vector<meshopt_Stream> streams;
        streams.push_back({work.positions.data(), sizeof(cyskalyr::Vec3), sizeof(cyskalyr::Vec3)});
        if (!work.normals.empty())
            streams.push_back({work.normals.data(), sizeof(cyskalyr::Vec3), sizeof(cyskalyr::Vec3)});
        if (!work.tangents.empty())
            streams.push_back({work.tangents.data(), sizeof(cyskalyr::Vec4), sizeof(cyskalyr::Vec4)});
        if (!work.uv0.empty())
            streams.push_back({work.uv0.data(), sizeof(cyskalyr::Vec2), sizeof(cyskalyr::Vec2)});
        if (!work.uv1.empty())
            streams.push_back({work.uv1.data(), sizeof(cyskalyr::Vec2), sizeof(cyskalyr::Vec2)});
        if (!work.colors.empty())
            streams.push_back({work.colors.data(), sizeof(cyskalyr::Vec4), sizeof(cyskalyr::Vec4)});
        if (!work.skinBoneIndices.empty()) {
            streams.push_back(
                {work.skinBoneIndices.data(), sizeof(std::array<u16, 4>), sizeof(std::array<u16, 4>)});
            streams.push_back({work.skinBoneWeights.data(), sizeof(std::array<float, 4>),
                               sizeof(std::array<float, 4>)});
        }
        if (!work.skinBoneIndicesMore.empty()) {
            streams.push_back(
                {work.skinBoneIndicesMore.data(), sizeof(std::array<u16, 4>), sizeof(std::array<u16, 4>)});
            streams.push_back({work.skinBoneWeightsMore.data(), sizeof(std::array<float, 4>),
                               sizeof(std::array<float, 4>)});
        }

        weldRemap.resize(work.positions.size());
        weldUnique = meshopt_generateVertexRemapMulti(
            weldRemap.data(), work.indices.data(), work.indices.size(), work.positions.size(),
            streams.data(), streams.size());
        // Welded vertices have identical bytes in every stream, so remapping the streams once with
        // the composed weld+fetch table gives exactly the two-pass result.
        if (!settings.optimizeCacheAndFetch || settings.optimizeTriangleOrder) {
            applyRemap(weldRemap, weldUnique);
            weldRemap.clear();
        }
    }

    // Optimize vertex cache, overdraw, and fetch locality
    if (settings.optimizeCacheAndFetch) {
        // Triangle reordering is skipped by cookMesh: meshlet building reorders triangles anyway.
        if (settings.optimizeTriangleOrder) {
            for (const auto& sm : work.submeshes) {
                std::vector<u32> subIdx(work.indices.begin() + sm.firstIndex,
                                        work.indices.begin() + sm.firstIndex + sm.indexCount);
                std::vector<u32> vcache(subIdx.size());
                meshopt_optimizeVertexCache(vcache.data(), subIdx.data(), subIdx.size(),
                                            work.positions.size());
                std::vector<u32> overdraw(subIdx.size());
                meshopt_optimizeOverdraw(overdraw.data(), vcache.data(), vcache.size(),
                                         &work.positions[0].x, work.positions.size(),
                                         sizeof(cyskalyr::Vec3), 1.05f);
                std::copy(overdraw.begin(), overdraw.end(), work.indices.begin() + sm.firstIndex);
            }
        }

        if (weldRemap.empty()) {
            std::vector<unsigned int> fetchRemap(work.positions.size());
            const std::size_t uniqueCount = meshopt_optimizeVertexFetchRemap(
                fetchRemap.data(), work.indices.data(), work.indices.size(),
                work.positions.size());
            applyRemap(fetchRemap, uniqueCount);
        } else {
            std::vector<u32> weldedIndices(work.indices.size());
            meshopt_remapIndexBuffer(weldedIndices.data(), work.indices.data(),
                                     work.indices.size(), weldRemap.data());
            std::vector<unsigned int> fetchRemap(weldUnique);
            const std::size_t uniqueCount = meshopt_optimizeVertexFetchRemap(
                fetchRemap.data(), weldedIndices.data(), weldedIndices.size(), weldUnique);
            for (auto& r : weldRemap) {
                r = (r == ~0u) ? ~0u : fetchRemap[r];
            }
            applyRemap(weldRemap, uniqueCount);
        }
    }

    // Compute local AABB and bounding sphere
    cyskalyr::Aabb localAabb = cyskalyr::Aabb{};
    for (const auto& p : work.positions) {
        localAabb.expand(p);
    }
    const meshopt_Bounds sphereBounds =
        meshopt_computeSphereBounds(&work.positions[0].x, work.positions.size(), sizeof(cyskalyr::Vec3),
                                    nullptr, 0);
    cyskalyr::Sphere sphere{
        {sphereBounds.center[0], sphereBounds.center[1], sphereBounds.center[2]},
        sphereBounds.radius,
    };

    stats.outputVertices = static_cast<u32>(work.positions.size());
    stats.outputTriangles = static_cast<u32>(work.indices.size() / 3u);

    CleanedMesh result{};
    result.mesh = std::move(work);
    result.localAabb = localAabb;
    result.boundingSphere = sphere;
    result.stats = stats;
    return result;
}

} // namespace cyprisme
