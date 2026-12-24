#include "cook/VertexFrames.h"
#include "cyprisme/cook/ParallelFor.h"
#include "detail/Directions.h"
#include "detail/MeshoptApi.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace cyprisme::cookdetail {
namespace sk = cyskalyr;

namespace {

using detail::kMinDirectionLength;

constexpr float kPi = 3.14159265358979323846f;

/// Canonical bits of a float for exact value equality (-0 == +0); inputs are finite here.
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

/// The corners (places in the index buffer) of each vertex, ascending.
class CornersOfVertices {
public:
    explicit CornersOfVertices(const RawMesh& m) : start_(m.positions.size() + 1u, 0u), corners_(m.indices.size()) {
        for (const u32 v : m.indices) {
            ++start_[v + 1u];
        }
        for (std::size_t v = 0; v + 1u < start_.size(); ++v) {
            start_[v + 1u] += start_[v];
        }
        std::vector<u32> cursor(start_.begin(), start_.end() - 1);
        for (u32 c = 0; c < static_cast<u32>(m.indices.size()); ++c) {
            corners_[cursor[m.indices[c]]++] = c;
        }
    }
    [[nodiscard]] std::span<const u32> of(std::size_t v) const noexcept {
        return std::span<const u32>(corners_).subspan(start_[v], start_[v + 1u] - start_[v]);
    }

private:
    std::vector<u32> start_;
    std::vector<u32> corners_;
};

} // namespace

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
    extend(m.skinBoneIndicesMore);
    extend(m.skinBoneWeightsMore);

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

std::vector<u32> generateVertexNormals(RawMesh& m, float creaseAngleRadians, ICookJobs* jobs, u32 workers) {
    const std::size_t inputVertices = m.positions.size();
    const std::size_t triCount = m.indices.size() / 3u;
    // Twice the area of each triangle along its normal; zero for a broken corner, which must not spoil
    // the triangles around it.
    std::vector<sk::Vec3> faces(triCount);
    for (std::size_t t = 0; t < triCount; ++t) {
        const sk::Vec3 a = m.positions[m.indices[t * 3u]];
        const sk::Vec3 fn = sk::cross(m.positions[m.indices[t * 3u + 1u]] - a, m.positions[m.indices[t * 3u + 2u]] - a);
        faces[t] = sk::isFinite(sk::lengthSquared(sk::DVec3(fn))) ? fn : sk::Vec3{0.0f, 0.0f, 0.0f};
    }
    // A sum of areas, not a length: no threshold in cm, a triangle of a few microns has a normal.
    const auto finalize = [](const sk::Vec3& sum) { return sk::normalizeOr(sum, sk::Vec3::up()); };

    m.normals.assign(inputVertices, sk::Vec3{0.0f, 0.0f, 0.0f});
    if (!(creaseAngleRadians < kPi)) { // no edge is sharper: one normal for each vertex
        for (std::size_t c = 0; c < triCount * 3u; ++c) {
            m.normals[m.indices[c]] += faces[c / 3u];
        }
        for (auto& n : m.normals) {
            n = finalize(n);
        }
        return {};
    }
    // The tolerance is for the edges of exactly this angle (a prism of six sides, at 60 degrees), which
    // rounding would make smooth here and sharp there.
    const double cosCrease = static_cast<double>(sk::cos(sk::max(creaseAngleRadians, 0.0f))) - 1.0e-5;
    const auto isSmooth = [cosCrease](const sk::Vec3& n1, const sk::Vec3& n2) {
        const sk::DVec3 a(n1);
        const sk::DVec3 b(n2);
        return sk::dot(a, b) >= cosCrease * std::sqrt(sk::lengthSquared(a) * sk::lengthSquared(b));
    };

    const CornersOfVertices around(m);
    // An edge is known by the places of its ends: along a UV seam, its two triangles have their own vertices.
    std::vector<unsigned int> place(inputVertices);
    meshopt_generatePositionRemap(place.data(), &m.positions[0].x, inputVertices, sizeof(sk::Vec3));

    // The corners of a vertex fall into fans: two triangles that share an edge which is not a crease are
    // in the same one, and so are two fans that only meet at the vertex and look the same way (a ground
    // with holes). The fan of the first corner keeps the vertex, each other one takes a copy.
    struct Extra {
        u32 vertex = 0;
        sk::Vec3 sum{0.0f, 0.0f, 0.0f};
        std::vector<u32> corners;
    };
    constexpr std::size_t kChunk = 16384u;
    const std::size_t chunks = (inputVertices + kChunk - 1u) / kChunk;
    std::vector<std::vector<Extra>> extras(chunks);
    cookdetail::parallelFor(jobs, chunks, workers, [&](std::size_t chunk, u32) {
        std::vector<std::pair<u32, u32>> spokes; // other end of an edge, corner (rank around the vertex)
        std::vector<u32> parent;
        std::vector<u32> extraOf;
        std::vector<std::pair<u32, u32>> creases; // corners on both sides of a sharp edge
        std::vector<std::pair<u32, sk::Vec3>> fans;  // first corner, sum of the normals
        const auto find = [&parent](u32 x) {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];
                x = parent[x];
            }
            return x;
        };
        const std::size_t vEnd = std::min(inputVertices, (chunk + 1u) * kChunk);
        for (std::size_t v = chunk * kChunk; v < vEnd; ++v) {
            const std::span<const u32> corners = around.of(v);
            const auto faceOf = [&](u32 corner) -> const sk::Vec3& { return faces[corners[corner] / 3u]; };
            spokes.clear();
            creases.clear();
            parent.resize(corners.size());
            for (u32 i = 0; i < static_cast<u32>(corners.size()); ++i) {
                const u32 t = corners[i] / 3u;
                const u32 k = corners[i] % 3u;
                parent[i] = i;
                spokes.emplace_back(place[m.indices[t * 3u + (k + 1u) % 3u]], i);
                spokes.emplace_back(place[m.indices[t * 3u + (k + 2u) % 3u]], i);
            }
            std::sort(spokes.begin(), spokes.end());
            for (std::size_t i = 1; i < spokes.size(); ++i) {
                // Two triangles on an edge; more on a mesh that folds onto itself, up to a few.
                for (std::size_t j = i; j-- > 0u && i - j <= 8u && spokes[j].first == spokes[i].first;) {
                    const u32 x = spokes[j].second;
                    const u32 y = spokes[i].second;
                    if (sk::lengthSquared(sk::DVec3(faceOf(x))) == 0.0 || sk::lengthSquared(sk::DVec3(faceOf(y))) == 0.0) {
                        continue; // no area, no direction: such a triangle does not join two others
                    }
                    if (isSmooth(faceOf(x), faceOf(y))) {
                        const u32 a = find(x);
                        const u32 b = find(y);
                        parent[std::max(a, b)] = std::min(a, b);
                    } else {
                        creases.emplace_back(x, y);
                    }
                }
            }
            fans.clear();
            extraOf.assign(corners.size(), kInvalidId); // first corner of a fan -> its place in `fans`
            for (u32 i = 0; i < static_cast<u32>(corners.size()); ++i) {
                const u32 first = find(i);
                if (first == i) {
                    extraOf[i] = static_cast<u32>(fans.size());
                    fans.emplace_back(i, faceOf(i));
                } else {
                    fans[extraOf[first]].second += faceOf(i);
                }
            }
            constexpr std::size_t kMaxFans = 16u; // a vertex of more is a tangle, whatever is done with it
            for (std::size_t j = 1; j < fans.size() && fans.size() <= kMaxFans; ++j) {
                for (std::size_t i = 0; i < j; ++i) {
                    const u32 a = fans[i].first;
                    const u32 b = fans[j].first;
                    const bool apart = find(a) != a || std::any_of(creases.begin(), creases.end(), [&](const auto& c) {
                        const u32 x = find(c.first);
                        const u32 y = find(c.second);
                        return (x == a && y == b) || (x == b && y == a);
                    });
                    if (!apart && isSmooth(fans[i].second, fans[j].second)) {
                        parent[b] = a;
                        fans[i].second += fans[j].second;
                        break;
                    }
                }
            }
            extraOf.assign(corners.size(), kInvalidId); // now -> its place in the extras
            for (u32 i = 0; i < static_cast<u32>(corners.size()); ++i) {
                const sk::Vec3& face = faceOf(i);
                const u32 fan = find(i); // its first corner
                if (fan == 0u) {
                    m.normals[v] += face;
                    continue;
                }
                if (extraOf[fan] == kInvalidId) {
                    extraOf[fan] = static_cast<u32>(extras[chunk].size());
                    extras[chunk].push_back({static_cast<u32>(v), {0.0f, 0.0f, 0.0f}, {}});
                }
                Extra& extra = extras[chunk][extraOf[fan]];
                extra.sum += face;
                extra.corners.push_back(corners[i]);
            }
            m.normals[v] = finalize(m.normals[v]);
        }
    });

    std::vector<u32> sources;
    std::vector<sk::Vec3> sourceNormals;
    for (const auto& list : extras) {
        for (const Extra& e : list) {
            const u32 copy = static_cast<u32>(inputVertices + sources.size());
            sources.push_back(e.vertex);
            sourceNormals.push_back(finalize(e.sum));
            for (const u32 c : e.corners) {
                m.indices[c] = copy;
            }
        }
    }
    duplicateVertices(m, sources);
    std::copy(sourceNormals.begin(), sourceNormals.end(),
              m.normals.begin() + static_cast<std::ptrdiff_t>(inputVertices));
    return sources;
}

std::vector<u32> generateVertexTangents(RawMesh& m, ICookJobs* jobs, u32 workers) {
    std::vector<cyskalyr::Vec4> corners;
    generateCornerTangents(m, jobs, workers, corners);

    const std::size_t inputVertices = m.positions.size();
    const CornersOfVertices around(m);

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
            for (const u32 c : around.of(v)) {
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
                const bool used = !around.of(v).empty();
                main = {sk::Vec3{used ? 1.0f : 0.0f, 0.0f, 0.0f}, used ? -1.0f : 1.0f};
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
    return sources;
}

void completePartFrames(RawMesh& m, std::span<const MeshPart> parts, float creaseAngleRadians) {
    for (const MeshPart& part : parts) {
        const bool normals = !m.normals.empty() && !part.hasNormals;
        const bool tangents = !m.tangents.empty() && !part.hasTangents;
        if ((!normals && !tangents) || part.vertexCount == 0u) {
            continue;
        }
        const auto slice = [](const auto& stream, u32 first, u32 count) {
            const auto begin = stream.begin() + static_cast<std::ptrdiff_t>(first);
            return std::decay_t<decltype(stream)>(begin, begin + static_cast<std::ptrdiff_t>(count));
        };
        RawMesh alone{};
        alone.positions = slice(m.positions, part.firstVertex, part.vertexCount);
        alone.indices = slice(m.indices, part.firstIndex, part.indexCount);
        for (u32& i : alone.indices) {
            i -= part.firstVertex;
        }
        if (m.uv0.empty()) {
            alone.uv0.assign(part.vertexCount, sk::Vec2{0.0f, 0.0f});
        } else {
            alone.uv0 = slice(m.uv0, part.firstVertex, part.vertexCount);
        }
        // The vertices `alone` gains, as copies of its first ones.
        std::vector<u32> added;
        const auto add = [&](const std::vector<u32>& sources) {
            for (const u32 v : sources) { // the source may be a copy already
                added.push_back(v < part.vertexCount ? v : added[v - part.vertexCount]);
            }
        };
        if (normals) {
            // A part that has tangents keeps them: a copy has those of its vertex.
            if (!tangents && !m.tangents.empty()) {
                alone.tangents = slice(m.tangents, part.firstVertex, part.vertexCount);
            }
            add(generateVertexNormals(alone, creaseAngleRadians, nullptr, 1u));
        } else if (!m.normals.empty()) {
            alone.normals = slice(m.normals, part.firstVertex, part.vertexCount);
        }
        if (tangents && !alone.normals.empty()) {
            add(generateVertexTangents(alone, nullptr, 1u));
        }

        const u32 firstAdded = static_cast<u32>(m.positions.size());
        for (u32& v : added) {
            v += part.firstVertex;
        }
        duplicateVertices(m, added);
        const auto store = [&](const auto& from, auto& to) {
            if (from.empty() || to.empty()) {
                return;
            }
            const auto middle = from.begin() + static_cast<std::ptrdiff_t>(part.vertexCount);
            std::copy(from.begin(), middle, to.begin() + static_cast<std::ptrdiff_t>(part.firstVertex));
            std::copy(middle, from.end(), to.begin() + static_cast<std::ptrdiff_t>(firstAdded));
        };
        store(alone.normals, m.normals);
        store(alone.tangents, m.tangents);
        for (std::size_t i = 0; i < alone.indices.size(); ++i) {
            const u32 v = alone.indices[i];
            m.indices[part.firstIndex + i] =
                v < part.vertexCount ? part.firstVertex + v : firstAdded + (v - part.vertexCount);
        }
    }
}

} // namespace cyprisme::cookdetail
