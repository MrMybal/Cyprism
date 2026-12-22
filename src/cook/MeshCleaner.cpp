#include "detail/Trace.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/cook/ParallelFor.h"
#include <cyskalyr/CySkalyr.h>
#include "detail/MeshoptApi.h"
#include "detail/Directions.h"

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

/// Canonical bits of a float for exact value equality (-0 == +0); inputs are finite here.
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

[[nodiscard]] inline u32 canonicalBits(float f) noexcept {
    u32 b = 0;
    std::memcpy(&b, &f, sizeof(b));
    return b == 0x80000000u ? 0u : b;
}

/// The corner tangents of `meshopt_generateTangents` (meshopt_TangentCompatible), xyz + sign. The
/// corners of a vertex that only has triangles without UV area get a zero xyz.
///
/// Parallel path, bit-identical to one call: meshoptimizer only couples corners through vertices
/// that compare equal on position, normal and UV (`buildVertexRemap`), so triangles linked by such
/// vertices form independent components. Components are balanced over batches; each batch runs in
/// a local vertex space numbered in global vertex order, with its triangles in global order, so
/// every union and float accumulation happens in the same relative order as in a single call.
/// A triangle belongs to one batch, so batches write disjoint corners.
void generateCornerTangents(const RawMesh& m, ICookJobs* jobs, u32 workers,
                            std::vector<cyskalyr::Vec4>& corners) {
    constexpr unsigned int kOptions = meshopt_TangentCompatible | meshopt_TangentZeroFallback;
    corners.assign(m.indices.size(), cyskalyr::Vec4{0.0f, 0.0f, 0.0f, 0.0f});
    const std::size_t indexCount = m.indices.size();
    const std::size_t vertexCount = m.positions.size();
    const std::size_t triCount = indexCount / 3u;
    const auto single = [&] {
        meshopt_generateTangents(&corners[0].x, m.indices.data(), indexCount, &m.positions[0].x,
                                 vertexCount, sizeof(cyskalyr::Vec3), &m.normals[0].x, sizeof(cyskalyr::Vec3),
                                 &m.uv0[0].x, sizeof(cyskalyr::Vec2), kOptions);
    };
    constexpr std::size_t kMinParallelTriangles = 32768u;
    if (workers <= 1u || triCount < kMinParallelTriangles) {
        single();
        return;
    }

    // 0. Cheap early out: components linked by shared indices only are FINER than meshopt's
    //    (attribute equality can only merge more), so one dominant index component means one
    //    dominant meshopt component.
    std::vector<u32> parent(vertexCount);
    for (u32 v = 0; v < static_cast<u32>(vertexCount); ++v) {
        parent[v] = v;
    }
    const auto find = [&](u32 x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    const auto unite = [&](u32 x, u32 y) {
        x = find(x);
        y = find(y);
        if (x != y) {
            parent[std::max(x, y)] = std::min(x, y);
        }
    };
    for (std::size_t t = 0; t < triCount; ++t) {
        unite(m.indices[t * 3u + 0u], m.indices[t * 3u + 1u]);
        unite(m.indices[t * 3u + 0u], m.indices[t * 3u + 2u]);
    }
    {
        std::vector<u32> sizes(vertexCount, 0u);
        u32 largestIndexComponent = 0;
        for (std::size_t t = 0; t < triCount; ++t) {
            largestIndexComponent =
                std::max(largestIndexComponent, ++sizes[find(m.indices[t * 3u])]);
        }
        if (static_cast<std::size_t>(largestIndexComponent) * 4u >= triCount * 3u) {
            single();
            return;
        }
    }

    // 1. Vertex identity exactly as meshoptimizer (value equality of position, normal, uv): the
    //    representative of a vertex is the first equal vertex. Hashes in parallel, then one table
    //    per hash shard, filled in ascending vertex order (same representative as one table).
    const auto key = [&](u32 v, u32 out[8]) {
        out[0] = canonicalBits(m.positions[v].x);
        out[1] = canonicalBits(m.positions[v].y);
        out[2] = canonicalBits(m.positions[v].z);
        out[3] = canonicalBits(m.normals[v].x);
        out[4] = canonicalBits(m.normals[v].y);
        out[5] = canonicalBits(m.normals[v].z);
        out[6] = canonicalBits(m.uv0[v].x);
        out[7] = canonicalBits(m.uv0[v].y);
    };
    constexpr std::size_t kChunk = 16384u;
    const std::size_t chunks = (vertexCount + kChunk - 1u) / kChunk;
    std::vector<u64> hashes(vertexCount);
    cookdetail::parallelFor(jobs, chunks, workers, [&](std::size_t c, u32) {
        const std::size_t end = std::min(vertexCount, (c + 1u) * kChunk);
        for (std::size_t v = c * kChunk; v < end; ++v) {
            u32 k[8];
            key(static_cast<u32>(v), k);
            u64 h = 1469598103934665603ull;
            for (u32 w : k) {
                h = (h ^ w) * 1099511628211ull;
            }
            hashes[v] = h ^ (h >> 31);
        }
    });
    constexpr u32 kShardBits = 6u;
    constexpr std::size_t kShards = std::size_t{1} << kShardBits;
    std::vector<u32> shardStart(kShards + 1u, 0u);
    for (std::size_t v = 0; v < vertexCount; ++v) {
        ++shardStart[(hashes[v] >> (64u - kShardBits)) + 1u];
    }
    for (std::size_t sh = 0; sh < kShards; ++sh) {
        shardStart[sh + 1u] += shardStart[sh];
    }
    std::vector<u32> shardVerts(vertexCount);
    {
        std::vector<u32> cursor(shardStart.begin(), shardStart.end() - 1);
        for (u32 v = 0; v < static_cast<u32>(vertexCount); ++v) {
            shardVerts[cursor[hashes[v] >> (64u - kShardBits)]++] = v;
        }
    }
    std::vector<u32> rep(vertexCount);
    cookdetail::parallelFor(jobs, kShards, workers, [&](std::size_t sh, u32) {
        const u32 begin = shardStart[sh];
        const u32 count = shardStart[sh + 1u] - begin;
        std::size_t tableSize = 16u;
        while (tableSize < static_cast<std::size_t>(count) * 2u) {
            tableSize <<= 1u;
        }
        const std::size_t mask = tableSize - 1u;
        std::vector<u32> table(tableSize, kInvalidId);
        for (u32 i = 0; i < count; ++i) {
            const u32 v = shardVerts[begin + i];
            u32 k[8];
            key(v, k);
            std::size_t slot = static_cast<std::size_t>(hashes[v]) & mask;
            for (;;) {
                const u32 e = table[slot];
                if (e == kInvalidId) {
                    table[slot] = v;
                    rep[v] = v;
                    break;
                }
                if (hashes[e] == hashes[v]) {
                    u32 ke[8];
                    key(e, ke);
                    if (std::memcmp(k, ke, sizeof(k)) == 0) {
                        rep[v] = e;
                        break;
                    }
                }
                slot = (slot + 1u) & mask;
            }
        }
    });
    hashes = {};
    shardVerts = {};

    // 2. Add the attribute-equality links to the index components, then component sizes.
    for (u32 v = 0; v < static_cast<u32>(vertexCount); ++v) {
        if (rep[v] != v) {
            unite(v, rep[v]);
        }
    }
    std::vector<u32> triComp(triCount);
    std::vector<u32> compSize(vertexCount, 0u); // indexed by root vertex
    for (std::size_t t = 0; t < triCount; ++t) {
        const u32 r = find(m.indices[t * 3u]);
        triComp[t] = r;
        ++compSize[r];
    }
    std::vector<u32> roots;
    std::size_t largest = 0;
    for (u32 v = 0; v < static_cast<u32>(vertexCount); ++v) {
        if (compSize[v] != 0u) {
            roots.push_back(v);
            largest = std::max<std::size_t>(largest, compSize[v]);
        }
    }
    if (roots.size() < 2u || largest * 4u >= triCount * 3u) {
        single(); // one dominant component: nothing to gain
        return;
    }

    // 3. Balance components over batches (largest first, least loaded batch), then give every
    //    referenced vertex its batch and a local index in ascending global order.
    const std::size_t batchCount = std::min<std::size_t>(roots.size(), workers * 2u);
    std::stable_sort(roots.begin(), roots.end(),
                     [&](u32 x, u32 y) { return compSize[x] > compSize[y]; });
    std::vector<u32> compBatch(vertexCount, 0u);
    std::vector<std::size_t> load(batchCount, 0u);
    for (u32 r : roots) {
        const std::size_t bt =
            static_cast<std::size_t>(std::min_element(load.begin(), load.end()) - load.begin());
        compBatch[r] = static_cast<u32>(bt);
        load[bt] += compSize[r];
    }
    std::vector<std::vector<u32>> batchTris(batchCount);
    for (std::size_t bt = 0; bt < batchCount; ++bt) {
        batchTris[bt].reserve(load[bt]);
    }
    for (u32 t = 0; t < static_cast<u32>(triCount); ++t) {
        batchTris[compBatch[triComp[t]]].push_back(t); // global triangle order within a batch
    }
    std::vector<u8> referenced(vertexCount, 0u);
    for (u32 g : m.indices) {
        referenced[g] = 1u;
    }
    std::vector<u32> localIndex(vertexCount, kInvalidId);
    std::vector<std::vector<u32>> batchVerts(batchCount);
    for (u32 v = 0; v < static_cast<u32>(vertexCount); ++v) {
        if (referenced[v] != 0u) {
            auto& list = batchVerts[compBatch[find(v)]];
            localIndex[v] = static_cast<u32>(list.size());
            list.push_back(v);
        }
    }

    // 4. Each batch: tangents in its local space, written to its own corners.
    cookdetail::parallelFor(jobs, batchCount, workers, [&](std::size_t bt, u32) {
        const auto& tris = batchTris[bt];
        const auto& verts = batchVerts[bt];
        const std::size_t lv = verts.size();
        std::vector<cyskalyr::Vec3> pos(lv), nrm(lv);
        std::vector<cyskalyr::Vec2> uv(lv);
        for (std::size_t l = 0; l < lv; ++l) {
            pos[l] = m.positions[verts[l]];
            nrm[l] = m.normals[verts[l]];
            uv[l] = m.uv0[verts[l]];
        }
        std::vector<u32> idx(tris.size() * 3u);
        for (std::size_t i = 0; i < tris.size(); ++i) {
            for (u32 k = 0; k < 3u; ++k) {
                idx[i * 3u + k] = localIndex[m.indices[tris[i] * 3u + k]];
            }
        }
        std::vector<cyskalyr::Vec4> out(idx.size());
        meshopt_generateTangents(&out[0].x, idx.data(), idx.size(), &pos[0].x, lv, sizeof(cyskalyr::Vec3),
                                 &nrm[0].x, sizeof(cyskalyr::Vec3), &uv[0].x, sizeof(cyskalyr::Vec2), kOptions);
        for (std::size_t i = 0; i < tris.size(); ++i) {
            for (u32 k = 0; k < 3u; ++k) {
                corners[tris[i] * 3u + k] = out[i * 3u + k];
            }
        }
    });
}

/// Appends a copy of vertex `sources[i]` for every `i`: every stream, and the morph deltas.
void duplicateVertices(RawMesh& m, const std::vector<u32>& sources) {
    if (sources.empty()) {
        return;
    }
    const std::size_t first = m.positions.size();
    const auto extend = [&](auto& stream) {
        if (stream.empty()) {
            return;
        }
        stream.reserve(first + sources.size());
        for (const u32 v : sources) {
            const auto value = stream[v];
            stream.push_back(value);
        }
    };
    extend(m.positions);
    extend(m.normals);
    extend(m.tangents);
    extend(m.uv0);
    extend(m.uv1);
    extend(m.colors);
    extend(m.skinBoneIndices);
    extend(m.skinBoneWeights);

    std::vector<u32> deltaOf;
    for (auto& morph : m.morphTargets) {
        deltaOf.assign(first, kInvalidId);
        for (std::size_t d = morph.deltas.size(); d-- > 0u;) {
            if (morph.deltas[d].vertexIndex < first) {
                deltaOf[morph.deltas[d].vertexIndex] = static_cast<u32>(d); // the first of a vertex
            }
        }
        for (std::size_t i = 0; i < sources.size(); ++i) {
            if (const u32 d = deltaOf[sources[i]]; d != kInvalidId) {
                MorphTargetDelta delta = morph.deltas[d];
                delta.vertexIndex = static_cast<u32>(first + i);
                morph.deltas.push_back(delta);
            }
        }
    }
}

/// Generates `m.tangents` from the corner tangents. The corners of a vertex that agree share its
/// tangent (their sum); when they do not (UV mapping of the other sign, or tangent on the other
/// side: a mirrored seam), the vertex is duplicated, one copy for each tangent.
/// The corners are taken in index order: same result for any number of workers.
void generateVertexTangents(RawMesh& m, ICookJobs* jobs, u32 workers) {
    std::vector<cyskalyr::Vec4> corners;
    generateCornerTangents(m, jobs, workers, corners);

    // Corners of each vertex, ascending.
    const std::size_t inputVertices = m.positions.size();
    std::vector<u32> cornerStart(inputVertices + 1u, 0u);
    for (const u32 v : m.indices) {
        ++cornerStart[v + 1u];
    }
    for (std::size_t v = 0; v < inputVertices; ++v) {
        cornerStart[v + 1u] += cornerStart[v];
    }
    std::vector<u32> cornerList(m.indices.size());
    {
        std::vector<u32> cursor(cornerStart.begin(), cornerStart.end() - 1);
        for (u32 c = 0; c < static_cast<u32>(m.indices.size()); ++c) {
            cornerList[cursor[m.indices[c]]++] = c;
        }
    }

    // The tangents of a vertex: the first in `tangents`, the others in the list of its chunk.
    struct Side {
        sk::Vec3 sum{0.0f, 0.0f, 0.0f};
        float sign = 1.0f;
    };
    struct Extra {
        u32 vertex = 0;
        Side side{};
        std::vector<u32> corners;
    };
    const auto finalize = [&m](std::size_t v, const Side& side) {
        const sk::Vec3 n = m.normals[v];
        // Gram-Schmidt orthogonalize against normal
        const sk::Vec3 tOrtho = side.sum - n * sk::dot(n, side.sum);
        const sk::Vec3 helper = (sk::abs(n.x) < 0.9f) ? sk::Vec3{1.0f, 0.0f, 0.0f}
                                                      : sk::Vec3{0.0f, 1.0f, 0.0f};
        const sk::Vec3 fallback = sk::normalizeOr(sk::cross(n, helper), sk::Vec3{1.0f, 0.0f, 0.0f},
                                                  kMinDirectionLength);
        const cyskalyr::Vec3 tUnit = sk::normalizeOr(tOrtho, fallback, kMinDirectionLength);
        return cyskalyr::Vec4{tUnit.x, tUnit.y, tUnit.z, side.sign};
    };
    m.tangents.resize(inputVertices);
    constexpr std::size_t kChunk = 16384u;
    const std::size_t chunks = (inputVertices + kChunk - 1u) / kChunk;
    std::vector<std::vector<Extra>> extras(chunks);
    cookdetail::parallelFor(jobs, chunks, workers, [&](std::size_t chunk, u32) {
        const std::size_t vEnd = std::min(inputVertices, (chunk + 1u) * kChunk);
        for (std::size_t v = chunk * kChunk; v < vEnd; ++v) {
            Side main{};
            bool hasMain = false;
            const std::size_t firstExtra = extras[chunk].size();
            for (u32 i = cornerStart[v]; i < cornerStart[v + 1u]; ++i) {
                const u32 c = cornerList[i];
                const sk::Vec3 t{corners[c].x, corners[c].y, corners[c].z};
                const float sign = corners[c].w < 0.0f ? -1.0f : 1.0f;
                if (sk::lengthSquared(t) == 0.0f) {
                    continue; // no UV area around this corner: it follows the others
                }
                if (!hasMain) {
                    main = {t, sign};
                    hasMain = true;
                    continue;
                }
                const auto agrees = [&](const Side& side) {
                    return side.sign == sign && sk::dot(side.sum, t) >= 0.0f;
                };
                if (agrees(main)) {
                    main.sum = main.sum + t;
                    continue;
                }
                auto it = std::find_if(extras[chunk].begin() + static_cast<std::ptrdiff_t>(firstExtra),
                                       extras[chunk].end(), [&](const Extra& e) { return agrees(e.side); });
                if (it == extras[chunk].end()) {
                    extras[chunk].push_back({static_cast<u32>(v), {t, sign}, {c}});
                } else {
                    it->side.sum = it->side.sum + t;
                    it->corners.push_back(c);
                }
            }
            if (!hasMain) { // no UV area at all: any direction, the same everywhere
                main = {sk::Vec3{cornerStart[v + 1u] > cornerStart[v] ? 1.0f : 0.0f, 0.0f, 0.0f},
                        cornerStart[v + 1u] > cornerStart[v] ? -1.0f : 1.0f};
            }
            m.tangents[v] = finalize(v, main);
        }
    });

    std::vector<u32> sources;
    std::vector<cyskalyr::Vec4> sourceTangents;
    for (const auto& list : extras) {
        for (const Extra& e : list) {
            const u32 copy = static_cast<u32>(inputVertices + sources.size());
            sources.push_back(e.vertex);
            sourceTangents.push_back(finalize(e.vertex, e.side));
            for (const u32 c : e.corners) {
                m.indices[c] = copy;
            }
        }
    }
    duplicateVertices(m, sources);
    std::copy(sourceTangents.begin(), sourceTangents.end(),
              m.tangents.begin() + static_cast<std::ptrdiff_t>(inputVertices));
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

    // Generate deterministic area-weighted normals if missing
    if (work.normals.empty() && settings.generateMissingNormals) {
        work.normals.assign(work.positions.size(), cyskalyr::Vec3{0.0f, 0.0f, 0.0f});
        for (std::size_t i = 0; i < work.indices.size(); i += 3u) {
            const u32 i0 = work.indices[i + 0u];
            const u32 i1 = work.indices[i + 1u];
            const u32 i2 = work.indices[i + 2u];
            const sk::Vec3 a = work.positions[i0];
            const cyskalyr::Vec3 fn = sk::cross(work.positions[i1] - a, work.positions[i2] - a);
            work.normals[i0] += fn;
            work.normals[i1] += fn;
            work.normals[i2] += fn;
        }
        for (auto& n : work.normals) {
            // A sum of areas, not a length: no threshold in cm, a triangle of a few microns has a normal.
            n = cyskalyr::normalizeOr(n, cyskalyr::Vec3::up());
        }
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
        generateVertexTangents(work, cookPool.jobs(), cookPool.workers());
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
