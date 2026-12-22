// A2 (audit of 2026-12-22): tests on what is on screen. A mesh is cooked, written, read back and drawn
// at every level of detail, with every page in memory and with few of them, and the triangles of each
// picture are compared with the shape the mesh was made from: surface, cracks, texture coordinates,
// tangent frames, materials. The other tests look at the parts of the library one by one.
#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DagSelector.h"
#include "cyprisme/runtime/GeometryExtract.h"
#include "cyprisme/runtime/PageStreamer.h"
#include "cyprisme/runtime/Reader.h"

#include "cyprisme/quantize/Quantize.h"

#include <cyskalyr/linear/Vec3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace sk = cyskalyr;
using cyprisme::u32;
using cyprisme::u8;

int gFailures = 0;

/// `where` is only made for a failure; a broken level fails many times: the first ones are enough.
void check(bool condition, const char* expr, int line, const std::string& where) {
    if (!condition && ++gFailures <= 40) {
        std::fprintf(stderr, "[FAIL] VisibleResultRegression.cpp:%d: %s (%s)\n", line, expr, where.c_str());
    }
}

#define CYPRISME_CHECK(expr, where) check((expr), #expr, __LINE__, (where))

struct Corner {
    sk::Vec3 position;
    sk::Vec3 normal;
    sk::Vec3 tangent;
    float tangentSign = 1.0f;
    sk::Vec2 uv;
};

struct DrawnTriangle {
    u32 material = 0;
    std::array<Corner, 3> corners;
    float error = 0.0f; // cm, that the library gives for its cluster
};

/// What a renderer draws of a cut.
std::vector<DrawnTriangle> drawnTriangles(const cyprisme::CyprismeAsset& asset,
                                          const std::vector<cyprisme::SelectedClusterRef>& cut) {
    std::vector<DrawnTriangle> out;
    for (const auto& ref : cut) {
        const auto* page = asset.findResidentPage(ref.pageIndex);
        if (page == nullptr) {
            continue;
        }
        const auto& m = page->meshlets[ref.localMeshletIndex];
        for (u32 t = 0; t < m.triangleCount; ++t) {
            DrawnTriangle triangle{};
            triangle.material = m.materialIndex;
            triangle.error = asset.dagNodes[ref.dagNodeIndex].error;
            for (u32 k = 0; k < 3u; ++k) {
                const u32 v = page->meshletVertices[m.vertexOffset + page->meshletTriangles[m.triangleOffset + t * 3u + k]];
                Corner& c = triangle.corners[k];
                c.position = asset.decodePosition(*page, v);
                c.normal = asset.decodeNormal(*page, v);
                c.uv = asset.decodeUv0(*page, v);
                const u32 packed = page->attributes[v].tangentOctPacked;
                const u32 sign = v < page->attributesExtra.size() ? page->attributesExtra[v].tangentSignAndPad : 0u;
                const sk::Vec4 tangent = cyprisme::decodeOctahedralTangent(
                    {static_cast<cyprisme::i16>(packed & 0xFFFFu), static_cast<cyprisme::i16>(packed >> 16u)},
                    static_cast<cyprisme::u16>(sign));
                c.tangent = {tangent.x, tangent.y, tangent.z};
                c.tangentSign = tangent.w;
            }
            out.push_back(triangle);
        }
    }
    return out;
}

[[nodiscard]] sk::Vec3 areaVector(const DrawnTriangle& t) {
    return sk::cross(t.corners[1].position - t.corners[0].position, t.corners[2].position - t.corners[0].position) * 0.5f;
}

[[nodiscard]] sk::Vec3 centerOf(const DrawnTriangle& t) {
    return (t.corners[0].position + t.corners[1].position + t.corners[2].position) * (1.0f / 3.0f);
}

/// The largest error the library gives for the picture. The coarsest levels, for an object of less than a
/// pixel or whose pages are not there yet, may be as far from the shape as it is large.
[[nodiscard]] float largestError(const std::vector<DrawnTriangle>& triangles) {
    float error = 0.0f;
    for (const auto& t : triangles) {
        error = std::max(error, t.error);
    }
    return error;
}

[[nodiscard]] double totalArea(const std::vector<DrawnTriangle>& triangles) {
    double area = 0.0;
    for (const auto& t : triangles) {
        area += static_cast<double>(sk::length(areaVector(t)));
    }
    return area;
}

/// Edges with an odd number of triangles: every hole and every crack of a closed shape has some.
/// `size`: that of the object, whose points are the same within 1e-6 of it.
[[nodiscard]] std::size_t openEdges(const std::vector<DrawnTriangle>& triangles, float size) {
    using Point = std::tuple<long long, long long, long long>;
    const double scale = 1.0e5 / static_cast<double>(size);
    const auto pointOf = [&](const sk::Vec3& p) {
        return Point{std::llround(static_cast<double>(p.x) * scale), std::llround(static_cast<double>(p.y) * scale),
                     std::llround(static_cast<double>(p.z) * scale)};
    };
    std::map<std::pair<Point, Point>, u32> edges;
    for (const auto& t : triangles) {
        const Point p[3] = {pointOf(t.corners[0].position), pointOf(t.corners[1].position), pointOf(t.corners[2].position)};
        if (p[0] == p[1] || p[1] == p[2] || p[2] == p[0]) {
            continue;
        }
        for (int e = 0; e < 3; ++e) {
            const Point& a = p[e];
            const Point& b = p[(e + 1) % 3];
            ++edges[a < b ? std::pair{a, b} : std::pair{b, a}];
        }
    }
    return static_cast<std::size_t>(std::count_if(edges.begin(), edges.end(), [](const auto& e) { return (e.second & 1u) != 0u; }));
}

/// Cooks, writes and reads back.
[[nodiscard]] cyprisme::CyprismeAsset cookedAndLoaded(const cyprisme::RawMesh& mesh, u32 pageBytes) {
    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = pageBytes;
    const auto cooked = cyprisme::cookMesh(mesh, settings);
    CYPRISME_CHECK(cooked.hasValue(), "cook");
    if (!cooked) {
        return {};
    }
    const auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(bytes.hasValue(), "write");
    auto read = cyprisme::readCyprismeFromMemory(bytes.value());
    CYPRISME_CHECK(read.hasValue(), "read");
    return read ? read.takeValue() : cyprisme::CyprismeAsset{};
}

/// Calls `inspect(triangles, where)` for every different picture of the asset: tolerated errors from
/// none to larger than the object, each with every page in memory, with the root page alone and with
/// random pages.
void forEachPicture(const cyprisme::CyprismeAsset& asset, const std::string& name,
                    const std::function<void(const std::vector<DrawnTriangle>&, const std::string&)>& inspect) {
    if (asset.pageTable.empty()) {
        return;
    }
    const std::size_t pageCount = asset.pageTable.size();
    const float size = asset.boundingSphere.radius;
    std::set<std::vector<u32>> seen;
    std::set<u32> levels;
    u32 random = 0x20261222u;
    const auto next = [&random] { return random = random * 1664525u + 1013904223u, random >> 16; };
    cyprisme::DagSelectionScratch scratch;
    for (int e = 0; e <= 120; ++e) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = asset.boundingSphere.center + sk::Vec3{0.0f, 3.0f * size, size};
        view.nearDistance = 0.01f * size;
        view.projectionScale = 1000.0f;
        view.maxErrorPixels = e == 0 ? 0.0f : 0.001f * std::exp2(0.25f * static_cast<float>(e));
        for (u32 trial = 0; trial < 5u; ++trial) {
            std::vector<u8> mask(pageCount, trial == 0u ? 1u : 0u);
            mask[0] = 1u;
            for (std::size_t p = 1; p < pageCount && trial > 1u; ++p) {
                mask[p] = next() % 4u < trial - 1u ? 1u : 0u;
            }
            view.residentPageMask = mask.data();
            view.residentPageMaskSize = static_cast<u32>(pageCount);
            cyprisme::selectDagCut(asset, view, scratch);
            std::vector<u32> cut;
            for (const auto& c : scratch.selectedClusters) {
                cut.push_back(c.dagNodeIndex);
                levels.insert(c.lodLevel);
                CYPRISME_CHECK(mask[c.pageIndex] != 0u, name);
            }
            std::sort(cut.begin(), cut.end());
            if (!seen.insert(cut).second) {
                continue;
            }
            inspect(drawnTriangles(asset, scratch.selectedClusters),
                    name + ", error " + std::to_string(view.maxErrorPixels) + " px, " +
                        (trial == 0u ? "every page" : trial == 1u ? "root page" : "some pages"));
        }
    }
    CYPRISME_CHECK(levels.size() == asset.maxLodLevel + 1u, name); // every level was on screen
    std::printf("[INFO] %s: %zu pages, %zu levels, %zu pictures\n", name.c_str(), pageCount, levels.size(), seen.size());
}

// The same screw, bead and building: nothing of the surface depends on the size of the object.
void testSmallObjects() {
    for (const float radius : {0.02f, 0.5f, 100.0f, 50000.0f}) { // 0.2 mm to 500 m
        const auto asset = cookedAndLoaded(cyprisme::testutil::makeUvSphere(48, 96, radius), 16u * 1024u);
        const double sphere = 4.0 * 3.14159265358979 * static_cast<double>(radius) * static_cast<double>(radius);
        CYPRISME_CHECK(asset.maxLodLevel >= 3u, "sphere");
        forEachPicture(asset, "sphere of " + std::to_string(radius) + " cm",
                       [&](const std::vector<DrawnTriangle>& triangles, const std::string& where) {
                           const double area = totalArea(triangles) / sphere;
                           const double error = static_cast<double>(largestError(triangles) / radius);
                           CYPRISME_CHECK(area > std::max(0.35, 0.99 - 0.5 * error) && area < 1.02,
                                          where + ", surface " + std::to_string(area));
                           CYPRISME_CHECK(openEdges(triangles, radius) == 0u, where);
                           double inwards = 0.0;
                           for (const auto& t : triangles) {
                               const sk::Vec3 n = areaVector(t);
                               const sk::Vec3 center = centerOf(t);
                               inwards += sk::dot(n, center) < 0.0f ? static_cast<double>(sk::length(n)) : 0.0;
                               // Not further from the sphere than the library says.
                               CYPRISME_CHECK(std::fabs(sk::length(center) - radius) <= t.error + 0.002f * radius, where);
                               for (const auto& c : t.corners) {
                                   CYPRISME_CHECK(sk::dot(c.normal, c.position) > 0.98f * radius, where);
                               }
                           }
                           CYPRISME_CHECK(inwards <= (error < 0.3 ? 0.001 : 0.12) * sphere, where);
                       });
    }
}

/// Up then down again: the texture of a symmetrical object.
[[nodiscard]] float mirrored(float t) {
    return 1.0f - std::fabs(2.0f * t - 1.0f);
}

// A torus whose texture is mirrored around both circles: each side keeps its texture and its tangent
// frames, whose sign changes at the seams.
void testMirroredTexture() {
    constexpr float kMajor = 300.0f;
    constexpr float kMinor = 80.0f;
    auto mesh = cyprisme::testutil::makeTorus(192, 96, kMajor, kMinor);
    for (auto& uv : mesh.uv0) {
        uv = {mirrored(uv.x), mirrored(uv.y)};
    }
    const auto asset = cookedAndLoaded(mesh, 16u * 1024u);
    CYPRISME_CHECK(asset.maxLodLevel >= 3u, "torus");
    forEachPicture(asset, "mirrored texture", [&](const std::vector<DrawnTriangle>& triangles, const std::string& where) {
        const double area = totalArea(triangles);
        const float error = largestError(triangles) / kMinor;
        double wrongFrame = 0.0;
        for (const auto& t : triangles) {
            const auto& c = t.corners;
            const sk::Vec3 n = areaVector(t);
            const double weight = static_cast<double>(sk::length(n));
            for (const auto& corner : c) { // each vertex kept its place in the texture
                const sk::Vec3& p = corner.position;
                const float u = std::atan2(p.y, p.x) / (2.0f * cyprisme::testutil::kPi);
                const float v = std::atan2(p.z, std::sqrt(p.x * p.x + p.y * p.y) - kMajor) / (2.0f * cyprisme::testutil::kPi);
                CYPRISME_CHECK(std::fabs(corner.uv.x - mirrored(u < 0.0f ? u + 1.0f : u)) < 0.002f, where);
                CYPRISME_CHECK(std::fabs(corner.uv.y - mirrored(v < 0.0f ? v + 1.0f : v)) < 0.002f, where);
            }

            // The tangent frame that the texture has on this triangle, against that of its corners.
            const sk::Vec3 e1 = c[1].position - c[0].position;
            const sk::Vec3 e2 = c[2].position - c[0].position;
            const float u1 = c[1].uv.x - c[0].uv.x, v1 = c[1].uv.y - c[0].uv.y;
            const float u2 = c[2].uv.x - c[0].uv.x, v2 = c[2].uv.y - c[0].uv.y;
            const float det = u1 * v2 - u2 * v1;
            if (det == 0.0f) {
                continue;
            }
            const sk::Vec3 tangent = (e1 * v2 - e2 * v1) * (1.0f / det);
            for (const auto& corner : c) {
                const bool sameSide = sk::dot(tangent, corner.tangent) > 0.0f;
                // cross(normal, tangent) * sign is the direction of increasing v.
                const bool sameSign = (det > 0.0f) == (corner.tangentSign > 0.0f);
                wrongFrame += sameSide && sameSign ? 0.0 : weight / 3.0;
            }
        }
        CYPRISME_CHECK(area > (error < 1.0f ? 0.95 : 0.75) * 4.0 * 9.8696 * static_cast<double>(kMajor * kMinor), where);
        CYPRISME_CHECK(openEdges(triangles, kMajor) == 0u, where);
        CYPRISME_CHECK(wrongFrame <= (error < 0.3f ? 0.0001 : error < 1.0f ? 0.01 : 0.2) * area,
                       where + ", error " + std::to_string(error) + ", wrong frames on " +
                           std::to_string(100.0 * wrongFrame / area) + " %");
    });
}

/// A closed torus made of several materials: sectors of different sizes, the last one of a few triangles
/// only, which cannot be simplified.
struct Sectors {
    static constexpr u32 kMajorSegments = 192;
    static constexpr u32 kMinorSegments = 96;
    static constexpr float kMajor = 300.0f;
    static constexpr float kMinor = 80.0f;
    std::vector<u32> ends = {90u, 150u, 186u, 191u, 192u}; // in major segments
    cyprisme::RawMesh mesh = cyprisme::testutil::makeTorus(kMajorSegments, kMinorSegments, kMajor, kMinor);
    std::vector<double> areas;

    Sectors() {
        mesh.materials.clear();
        mesh.submeshes.clear();
        u32 begin = 0;
        for (std::size_t s = 0; s < ends.size(); ++s) {
            mesh.materials.push_back({"sector" + std::to_string(s), cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
            const u32 perSegment = kMinorSegments * 6u;
            mesh.submeshes.push_back({static_cast<u32>(s), begin * perSegment, (ends[s] - begin) * perSegment});
            areas.push_back(4.0 * 9.8696 * static_cast<double>(kMajor * kMinor) * (ends[s] - begin) / kMajorSegments);
            begin = ends[s];
        }
    }

    /// `triangles`: material and corners.
    void inspect(const std::vector<DrawnTriangle>& triangles, const std::string& where) const {
        const bool coarse = largestError(triangles) > 0.3f * kMinor;
        std::vector<double> drawn(ends.size(), 0.0);
        double misplaced = 0.0;
        for (const auto& t : triangles) {
            CYPRISME_CHECK(t.material < ends.size(), where);
            if (t.material >= ends.size()) {
                continue;
            }
            const double weight = static_cast<double>(sk::length(areaVector(t)));
            drawn[t.material] += weight;
            const sk::Vec3 center = centerOf(t);
            float segment = std::atan2(center.y, center.x) / (2.0f * cyprisme::testutil::kPi) * kMajorSegments;
            segment += segment < 0.0f ? static_cast<float>(kMajorSegments) : 0.0f;
            const float first = t.material == 0u ? 0.0f : static_cast<float>(ends[t.material - 1u]);
            const float last = static_cast<float>(ends[t.material]);
            misplaced += segment < first - 0.5f || segment > last + 0.5f ? weight : 0.0;
        }
        for (std::size_t s = 0; s < ends.size(); ++s) {
            const double ratio = drawn[s] / areas[s];
            CYPRISME_CHECK(ratio > (coarse ? 0.6 : 0.95) && ratio < (coarse ? 1.5 : 1.05), where + ", material " + std::to_string(s) + ": " + std::to_string(ratio));
        }
        CYPRISME_CHECK(misplaced <= 0.002 * totalArea(triangles), where);
        CYPRISME_CHECK(openEdges(triangles, kMajor) == 0u, where);
    }
};

// Every material keeps its part of the surface at every level, on screen and for the ray tracing and
// the collisions, which take whole levels.
void testSeveralMaterials() {
    const Sectors sectors;
    const auto asset = cookedAndLoaded(sectors.mesh, 16u * 1024u);
    CYPRISME_CHECK(asset.maxLodLevel >= 3u, "sectors");
    forEachPicture(asset, "several materials", [&](const std::vector<DrawnTriangle>& triangles, const std::string& where) {
        sectors.inspect(triangles, where);
    });
    for (u32 level = 0; level <= asset.maxLodLevel; ++level) {
        std::vector<DrawnTriangle> triangles;
        float error = 0.0f;
        for (const auto& node : asset.dagNodes) {
            error = node.lodLevel <= level ? std::max(error, node.error) : error;
        }
        cyprisme::TriangleVisitOptions options{};
        options.lodLevel = level;
        (void)cyprisme::visitTriangles(asset, options, [&](const cyprisme::TriangleView& view) {
            DrawnTriangle t{};
            t.material = view.materialSlotId;
            t.error = error;
            t.corners[0].position = view.p0;
            t.corners[1].position = view.p1;
            t.corners[2].position = view.p2;
            triangles.push_back(t);
        });
        sectors.inspect(triangles, "visitTriangles, level " + std::to_string(level));
    }
}

// A camera that turns around an object with the memory of a few pages, down to the root page alone: the
// whole object is on screen at every frame.
void testFewPagesInMemory() {
    const Sectors sectors;
    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 16u * 1024u;
    const auto cooked = cyprisme::cookMesh(sectors.mesh, settings);
    const auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    for (const u32 pages : {0u, 3u, 20u}) {
        auto read = cyprisme::readCyprismeFromMemory(bytes.value(), rootOnly);
        CYPRISME_CHECK(read.hasValue(), "read");
        auto asset = read.takeValue();
        cyprisme::PageStreamerConfig config{};
        config.budgetBytes = asset.pageTable[0].uncompressedSize + pages * 20u * 1024u;
        cyprisme::PageStreamer streamer;
        streamer.configure(asset, config);
        cyprisme::DagSelectionScratch scratch;
        std::size_t loads = 0;
        for (u32 frame = 1; frame <= 60u; ++frame) {
            const float angle = 0.1f * static_cast<float>(frame);
            cyprisme::DagViewParams view{};
            view.cameraLocalPos = {500.0f * std::cos(angle), 500.0f * std::sin(angle), 60.0f};
            view.projectionScale = 900.0f;
            view.residentPageMask = streamer.residencyMask().data();
            view.residentPageMaskSize = static_cast<u32>(streamer.residencyMask().size());
            cyprisme::selectDagCut(asset, view, scratch);
            const std::string where = std::to_string(pages) + " pages, frame " + std::to_string(frame);
            sectors.inspect(drawnTriangles(asset, scratch.selectedClusters), where);
            const auto plan = streamer.planFrame(asset, scratch.requestedPages, scratch.usedPages, frame, scratch.pagePriorities);
            CYPRISME_CHECK(streamer.applyPlanFromMemory(bytes.value(), asset, plan, frame).isOk(), where);
            CYPRISME_CHECK(streamer.residentBytes() <= config.budgetBytes, where);
            loads += plan.pagesToLoad.size();
        }
        CYPRISME_CHECK((loads > 0u) == (pages > 0u), std::to_string(pages) + " pages");
        std::printf("[INFO] few pages: budget of %u, %zu loads in 60 frames\n", pages, loads);
    }
}

} // namespace

int main() {
    testSmallObjects();
    testMirroredTexture();
    testSeveralMaterials();
    testFewPagesInMemory();
    std::printf("VisibleResultRegression %s (%d failures)\n", gFailures == 0 ? "PASSED" : "FAILED", gFailures);
    return gFailures == 0 ? 0 : 1;
}
