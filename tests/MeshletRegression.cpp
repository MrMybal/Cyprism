#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/GeometryExtract.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
#include <cstring>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] MeshletRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testCleanerHandlesBadGeometry() {
    auto mesh = cyprisme::testutil::makeGrid(8, 8);
    // Inject a NaN vertex + degenerate triangle + out-of-bounds triangle
    const cyprisme::u32 nanIdx = static_cast<cyprisme::u32>(mesh.positions.size());
    mesh.positions.push_back({std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f});
    mesh.uv0.push_back({0.0f, 0.0f});
    mesh.indices.push_back(nanIdx);
    mesh.indices.push_back(0u);
    mesh.indices.push_back(1u);
    // Degenerate triangle
    mesh.indices.push_back(0u);
    mesh.indices.push_back(0u);
    mesh.indices.push_back(1u);
    // Out-of-bounds triangle
    mesh.indices.push_back(999999u);
    mesh.indices.push_back(0u);
    mesh.indices.push_back(1u);
    mesh.submeshes[0].indexCount = static_cast<cyprisme::u32>(mesh.indices.size());

    auto cleanedRes = cyprisme::cleanMesh(mesh);
    CYPRISME_CHECK(cleanedRes.hasValue());
    const auto& cleaned = cleanedRes.value();
    CYPRISME_CHECK(cleaned.stats.removedInvalidTriangles == 2u);
    CYPRISME_CHECK(cleaned.stats.removedDegenerateTriangles == 1u);
    CYPRISME_CHECK(cleaned.stats.outputTriangles == 8u * 8u * 2u);
    CYPRISME_CHECK(cleaned.stats.generatedNormals);
    CYPRISME_CHECK(cleaned.stats.generatedTangents);
    CYPRISME_CHECK(cleaned.mesh.normals.size() == cleaned.mesh.positions.size());
    CYPRISME_CHECK(cleaned.mesh.tangents.size() == cleaned.mesh.positions.size());
}

/// Area of a mesh's triangles (cm^2).
double surfaceArea(const cyprisme::RawMesh& mesh) {
    double area = 0.0;
    for (std::size_t i = 0; i + 2u < mesh.indices.size(); i += 3u) {
        const cyskalyr::DVec3 a{mesh.positions[mesh.indices[i]]};
        const cyskalyr::DVec3 b{mesh.positions[mesh.indices[i + 1u]]};
        const cyskalyr::DVec3 c{mesh.positions[mesh.indices[i + 2u]]};
        area += 0.5 * cyskalyr::length(cyskalyr::cross(b - a, c - a));
    }
    return area;
}

// B1 (audit of 2026-12-22): a triangle was called degenerate below an absolute area of 0.5 mm^2, so
// a jewel, a screw or a dense scan lost its triangles. What makes a triangle degenerate is its shape.
void testSmallTrianglesAreKept() {
    for (const float radius : {500.0f, 5.0f, 2.0f, 1.0f, 0.5f, 0.01f}) {
        const auto sphere = cyprisme::testutil::makeUvSphere(48, 96, radius);
        const auto cleaned = cyprisme::cleanMesh(sphere);
        CYPRISME_CHECK(cleaned.hasValue());
        if (!cleaned) {
            continue;
        }
        CYPRISME_CHECK(cleaned.value().stats.removedDegenerateTriangles == 0u);
        CYPRISME_CHECK(cleaned.value().stats.outputTriangles == sphere.indices.size() / 3u);
        const double before = surfaceArea(sphere);
        CYPRISME_CHECK(std::fabs(surfaceArea(cleaned.value().mesh) - before) <= 1e-6 * before);

        // The whole surface, to the quantization, is in the cooked asset too.
        cyprisme::CookSettings settings{};
        settings.buildClusterDag = true;
        const auto cooked = cyprisme::cookMesh(sphere, settings);
        CYPRISME_CHECK(cooked.hasValue());
        if (!cooked) {
            continue;
        }
        double cookedArea = 0.0;
        const cyprisme::u64 visited = cyprisme::visitTriangles(
            cooked.value().asset, cyprisme::TriangleVisitOptions{}, [&](const cyprisme::TriangleView& t) {
                const cyskalyr::DVec3 a{t.p0};
                cookedArea += 0.5 * cyskalyr::length(cyskalyr::cross(cyskalyr::DVec3{t.p1} - a,
                                                                     cyskalyr::DVec3{t.p2} - a));
            });
        CYPRISME_CHECK(visited == sphere.indices.size() / 3u);
        CYPRISME_CHECK(std::fabs(cookedArea - before) <= 1e-3 * before);
    }

    // Generated normals of a five-micron sphere still point outward.
    {
        auto tiny = cyprisme::testutil::makeUvSphere(48, 96, 0.0005f);
        tiny.normals.clear();
        const auto cleaned = cyprisme::cleanMesh(tiny);
        CYPRISME_CHECK(cleaned.hasValue() && cleaned.value().stats.generatedNormals);
        if (cleaned) {
            const auto& m = cleaned.value().mesh;
            std::size_t inward = 0;
            for (std::size_t v = 0; v < m.positions.size(); ++v) {
                inward += cyskalyr::dot(m.normals[v], cyskalyr::normalize(m.positions[v])) < 0.95f ? 1u : 0u;
            }
            CYPRISME_CHECK(inward == 0u);
        }
    }

    // Triangles without area stay out at every size: three points on a line (exactly, then to the
    // rounding of a float), two equal positions under distinct indices.
    for (const float scale : {1000.0f, 1.0f, 0.001f}) {
        cyprisme::RawMesh mesh{};
        mesh.positions = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                          {2.0f, 0.0f, 0.0f}, {0.1f, 0.3f, 0.7f}, {0.2f, 0.6f, 1.4f},
                          {0.7f, 2.1f, 4.9f}, {1.0f, 0.0f, 0.0f}};
        for (auto& p : mesh.positions) {
            p = p * scale;
        }
        mesh.indices = {0u, 1u, 2u, /*line*/ 0u, 1u, 3u, /*line*/ 4u, 5u, 6u, /*point twice*/ 1u, 7u, 2u};
        const auto cleaned = cyprisme::cleanMesh(mesh);
        CYPRISME_CHECK(cleaned.hasValue());
        CYPRISME_CHECK(cleaned && cleaned.value().stats.outputTriangles == 1u);
        CYPRISME_CHECK(cleaned && cleaned.value().stats.removedDegenerateTriangles == 3u);
    }

    // The absolute threshold is still there for who wants one.
    cyprisme::CleanSettings coarse{};
    coarse.degenerateAreaEpsilon = 1.0e-4f;
    CYPRISME_CHECK(!cyprisme::cleanMesh(cyprisme::testutil::makeUvSphere(48, 96, 0.5f), coarse).hasValue());
}

/// Direction in which `u` grows over a triangle, and the sign of its UV mapping.
cyskalyr::Vec4 faceTangent(const cyprisme::RawMesh& m, std::size_t tri) {
    const cyprisme::u32 a = m.indices[tri * 3u], b = m.indices[tri * 3u + 1u], c = m.indices[tri * 3u + 2u];
    const cyskalyr::Vec3 p1 = m.positions[b] - m.positions[a];
    const cyskalyr::Vec3 p2 = m.positions[c] - m.positions[a];
    const cyskalyr::Vec2 t1{m.uv0[b].x - m.uv0[a].x, m.uv0[b].y - m.uv0[a].y};
    const cyskalyr::Vec2 t2{m.uv0[c].x - m.uv0[a].x, m.uv0[c].y - m.uv0[a].y};
    const float det = t1.x * t2.y - t1.y * t2.x;
    const cyskalyr::Vec3 t = cyskalyr::normalize((p1 * t2.y - p2 * t1.y) * (det < 0.0f ? -1.0f : 1.0f));
    return {t.x, t.y, t.z, det < 0.0f ? -1.0f : 1.0f};
}

/// Corners whose vertex has a tangent that disagrees with their triangle's (sign or direction).
std::size_t wrongTangentCorners(const cyprisme::RawMesh& m) {
    std::size_t wrong = 0;
    for (std::size_t c = 0; c < m.indices.size(); ++c) {
        const cyskalyr::Vec4 face = faceTangent(m, c / 3u);
        const cyskalyr::Vec4 t = m.tangents[m.indices[c]];
        wrong += t.w != face.w || t.x * face.x + t.y * face.y + t.z * face.z < 0.5f ? 1u : 0u;
    }
    return wrong;
}

// B5 (audit of 2026-12-22): the tangents of the corners were summed per vertex, and a vertex on a
// mirrored UV seam kept one of the two sides'. It takes two vertices.
void testMirroredUvSeamTangents() {
    // A strip of quads along X, `u` going up to the seam at x = 0 then down again: the symmetry of a
    // face or of an armour. Indexed: the vertices of the seam are shared.
    for (const cyprisme::u32 cells : {1u, 40u}) {
        cyprisme::RawMesh mesh{};
        const cyprisme::u32 columns = 2u * cells + 1u;
        for (cyprisme::u32 y = 0; y <= cells; ++y) {
            for (cyprisme::u32 x = 0; x < columns; ++x) {
                const float px = static_cast<float>(x) - static_cast<float>(cells);
                mesh.positions.push_back({px * 100.0f, static_cast<float>(y) * 100.0f, 0.0f});
                mesh.uv0.push_back({1.0f - std::fabs(px) / static_cast<float>(cells),
                                    static_cast<float>(y) / static_cast<float>(cells)});
                mesh.uv1.push_back({static_cast<float>(x), static_cast<float>(y)});
            }
        }
        for (cyprisme::u32 y = 0; y < cells; ++y) {
            for (cyprisme::u32 x = 0; x + 1u < columns; ++x) {
                const cyprisme::u32 a = y * columns + x, b = a + 1u, c = a + columns, d = c + 1u;
                mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c});
            }
        }
        const std::size_t inputVertices = mesh.positions.size();
        const auto cleaned = cyprisme::cleanMesh(mesh);
        CYPRISME_CHECK(cleaned.hasValue());
        if (!cleaned) {
            continue;
        }
        const auto& m = cleaned.value().mesh;
        CYPRISME_CHECK(m.positions.size() == inputVertices + cells + 1u); // the seam, twice
        CYPRISME_CHECK(m.uv0.size() == m.positions.size() && m.uv1.size() == m.positions.size() &&
                       m.normals.size() == m.positions.size() && m.tangents.size() == m.positions.size());
        CYPRISME_CHECK(wrongTangentCorners(m) == 0u);

        // A morph target moves both copies of a vertex.
        cyprisme::MorphTargetData morph{};
        morph.name = "lift";
        for (cyprisme::u32 v = 0; v < inputVertices; ++v) {
            morph.deltas.push_back({v, {0.0f, 0.0f, 10.0f + mesh.positions[v].y}, {0.0f, 0.0f, 0.0f}});
        }
        mesh.morphTargets.push_back(morph);
        const auto morphed = cyprisme::cleanMesh(mesh);
        CYPRISME_CHECK(morphed.hasValue());
        if (!morphed) {
            continue;
        }
        const auto& mm = morphed.value().mesh;
        CYPRISME_CHECK(wrongTangentCorners(mm) == 0u);
        CYPRISME_CHECK(mm.morphTargets.size() == 1u);
        CYPRISME_CHECK(mm.morphTargets[0].deltas.size() == mm.positions.size());
        for (std::size_t i = 0; i < mm.morphTargets[0].deltas.size(); ++i) {
            const auto& d = mm.morphTargets[0].deltas[i];
            CYPRISME_CHECK(d.vertexIndex == i);
            CYPRISME_CHECK(d.positionDelta.z == 10.0f + mm.positions[d.vertexIndex].y);
        }
    }

    // No mirror, no split; a triangle without UV area at a vertex does not split it either.
    auto grid = cyprisme::testutil::makeGrid(16, 16);
    const auto plain = cyprisme::cleanMesh(grid);
    CYPRISME_CHECK(plain && plain.value().mesh.positions.size() == grid.positions.size());
    const auto corner = static_cast<cyprisme::u32>(grid.positions.size());
    grid.positions.push_back(grid.positions[0] + cyskalyr::Vec3{-10.0f, 0.0f, 0.0f});
    grid.positions.push_back(grid.positions[0] + cyskalyr::Vec3{0.0f, -10.0f, 0.0f});
    grid.uv0.push_back(grid.uv0[0]);
    grid.uv0.push_back(grid.uv0[0]);
    grid.indices.insert(grid.indices.end(), {0u, corner, corner + 1u});
    grid.submeshes.clear();
    const auto touching = cyprisme::cleanMesh(grid);
    CYPRISME_CHECK(touching && touching.value().mesh.positions.size() == grid.positions.size());
}

void testCookSerializeReadRoundTripAndDeterminism() {
    auto torus = cyprisme::testutil::makeTorus(32, 16, 300.0f, 80.0f);
    // Attach an opaque custom UserChunk (e.g. Cyphys metadata)
    cyprisme::UserChunk custom{};
    custom.fourCC = cyprisme::makeFourCC('C', 'P', 'H', 'Y');
    custom.payload = {1, 2, 3, 4, 42, 99};
    torus.userChunks.push_back(custom);

    cyprisme::CookSettings settings{};
    settings.meshlet.maxVertices = 64;
    settings.meshlet.maxTriangles = 64;
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm16;

    auto cook1 = cyprisme::cookMesh(torus, settings);
    auto cook2 = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cook1.hasValue());
    CYPRISME_CHECK(cook2.hasValue());

    auto bytes1 = cyprisme::writeCyprismeToMemory(cook1.value().asset);
    auto bytes2 = cyprisme::writeCyprismeToMemory(cook2.value().asset);
    CYPRISME_CHECK(bytes1.hasValue());
    CYPRISME_CHECK(bytes2.hasValue());

    // Strict bit-for-bit determinism across independent cook+write runs
    CYPRISME_CHECK(bytes1.value() == bytes2.value());

    // Full read + content hash verification
    auto loadedRes = cyprisme::readCyprismeFromMemory(bytes1.value());
    CYPRISME_CHECK(loadedRes.hasValue());
    const auto& loaded = loadedRes.value();
    CYPRISME_CHECK(loaded.pages.size() == 1u);
    CYPRISME_CHECK(loaded.totalResidentTriangles() == 32u * 16u * 2u);
    CYPRISME_CHECK(loaded.totalResidentMeshlets() > 4u);

    // Verify bounds & meshlet vertex/triangle limits
    for (const auto& m : loaded.pages[0].meshlets) {
        CYPRISME_CHECK(m.vertexCount <= 64u);
        CYPRISME_CHECK(m.triangleCount <= 64u);
        CYPRISME_CHECK(m.boundingSphere.w > 0.0f);
        // Every vertex in the meshlet must lie inside its bounding sphere
        const cyskalyr::Vec3 sc{m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z};
        for (cyprisme::u32 v = 0; v < m.vertexCount; ++v) {
            const cyprisme::u32 pv = loaded.pages[0].meshletVertices[m.vertexOffset + v];
            const cyskalyr::Vec3 pos = loaded.decodePosition(loaded.pages[0], pv);
            const float dist = cyskalyr::length(pos - sc);
            CYPRISME_CHECK(dist <= m.boundingSphere.w + 1e-2f);
        }
    }

    // Verify UserChunk round-trip
    const auto* uc = loaded.findUserChunk(cyprisme::makeFourCC('C', 'P', 'H', 'Y'));
    CYPRISME_CHECK(uc != nullptr);
    CYPRISME_CHECK(uc && uc->payload == custom.payload);

    // Verify position-only fast-path read skips shading attributes
    cyprisme::ReadOptions posOnlyOpts{};
    posOnlyOpts.skipShadingAttributes = true;
    auto posOnlyRes = cyprisme::readCyprismeFromMemory(bytes1.value(), posOnlyOpts);
    CYPRISME_CHECK(posOnlyRes.hasValue());
    CYPRISME_CHECK(posOnlyRes.value().pages[0].attributes.empty());
    CYPRISME_CHECK(!posOnlyRes.value().pages[0].positionsQ16.empty());

    // Verify corruption detection via contentHash64
    std::vector<cyprisme::u8> corrupted = bytes1.value();
    corrupted.back() ^= 0xFFu;
    auto corruptRes = cyprisme::readCyprismeFromMemory(corrupted);
    CYPRISME_CHECK(!corruptRes.hasValue());
    CYPRISME_CHECK(corruptRes.code() == cyprisme::StatusCode::ChecksumMismatch);

    // Format 1.x (metres, +Y up) is refused with a clear message: no compatibility reader.
    auto formatOne = corrupted;
    formatOne.back() ^= 0xFFu; // restore the payload
    formatOne[8] = 1u;         // formatMajor (u16, little endian, after the 8-byte magic)
    formatOne[9] = 0u;
    formatOne[10] = 2u;        // formatMinor: 1.2, the last 1.x format
    formatOne[11] = 0u;
    auto oldRes = cyprisme::readCyprismeFromMemory(formatOne);
    CYPRISME_CHECK(!oldRes.hasValue());
    CYPRISME_CHECK(oldRes.code() == cyprisme::StatusCode::UnsupportedVersion);
    CYPRISME_CHECK(oldRes.status().message.find("re-cook") != std::string::npos);
    CYPRISME_CHECK(oldRes.status().message.find("1.2") != std::string::npos);
}

void testAllPositionQuantizationModes() {
    const auto sphere = cyprisme::testutil::makeUvSphere(20, 24, 500.0f);
    const cyprisme::PositionQuantizationMode modes[] = {
        cyprisme::PositionQuantizationMode::Float32,
        cyprisme::PositionQuantizationMode::Unorm16,
        cyprisme::PositionQuantizationMode::Unorm21,
    };
    for (const auto mode : modes) {
        cyprisme::CookSettings settings{};
        settings.positionQuantization = mode;
        auto cooked = cyprisme::cookMesh(sphere, settings);
        CYPRISME_CHECK(cooked.hasValue());
        auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
        CYPRISME_CHECK(bytes.hasValue());
        auto loaded = cyprisme::readCyprismeFromMemory(bytes.value());
        CYPRISME_CHECK(loaded.hasValue());
        const auto& page = loaded.value().pages[0];
        for (cyprisme::u32 v = 0; v < page.vertexCount; ++v) {
            const auto p = loaded.value().decodePosition(page, v);
            const float r = cyskalyr::length(p);
            CYPRISME_CHECK(std::fabs(r - 500.0f) < 1.0f);
        }
    }
}

} // namespace

/// The test meshes are in Cyngine's frame: cross(b - a, c - a) points out of the surface (and up
/// for the heightfield), which is what the normal cones and the renderer's front faces assume.
void testTestMeshesFaceOutward() {
    const auto face = [](const cyprisme::RawMesh& m, std::size_t t, cyskalyr::Vec3& centroid) {
        const auto p = [&](std::size_t k) {
            const cyskalyr::Vec3& v = m.positions[m.indices[t * 3u + k]];
            return cyskalyr::Vec3{v.x, v.y, v.z};
        };
        centroid = (p(0) + p(1) + p(2)) / 3.0f;
        return cyskalyr::cross(p(1) - p(0), p(2) - p(0));
    };
    const auto sphere = cyprisme::testutil::makeUvSphere(12, 16);
    for (std::size_t t = 0; t < sphere.indices.size() / 3u; ++t) {
        cyskalyr::Vec3 c{};
        CYPRISME_CHECK(cyskalyr::dot(face(sphere, t, c), c) > 0.0f);
    }
    const float majorRadius = 200.0f;
    const auto torus = cyprisme::testutil::makeTorus(24, 12, majorRadius, 60.0f);
    for (std::size_t t = 0; t < torus.indices.size() / 3u; ++t) {
        cyskalyr::Vec3 c{};
        const cyskalyr::Vec3 n = face(torus, t, c);
        // Outward from the circle at the centre of the tube.
        const cyskalyr::Vec3 ring = cyskalyr::normalize(cyskalyr::Vec3{c.x, c.y, 0.0f}) * majorRadius;
        CYPRISME_CHECK(cyskalyr::dot(n, c - ring) > 0.0f);
    }
    const auto grid = cyprisme::testutil::makeGrid(8, 8);
    for (std::size_t t = 0; t < grid.indices.size() / 3u; ++t) {
        cyskalyr::Vec3 c{};
        CYPRISME_CHECK(face(grid, t, c).z > 0.0f);
    }
}

// a file whose hash was made to agree (or is not checked) is still read with care: a
// count is compared with the bytes of its section before anything is sized by it, and the
// indices of the meshlets are checked against what they index.
void testReaderRefusesHostileCounts() {
    const auto sphere = cyprisme::testutil::makeUvSphere(20, 24, 500.0f);
    auto cooked = cyprisme::cookMesh(sphere, cyprisme::CookSettings{});
    CYPRISME_CHECK(cooked.hasValue());
    auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(bytes.hasValue());
    cyprisme::ReadOptions trusting{};
    trusting.verifyContentHash = false;
    auto good = cyprisme::readCyprismeFromMemory(bytes.value(), trusting);
    CYPRISME_CHECK(good.hasValue());
    auto header = cyprisme::inspectCyprismeHeader(bytes.value());
    CYPRISME_CHECK(header.hasValue());
    if (!good.hasValue() || !header.hasValue()) {
        return;
    }
    const cyprisme::u32 huge = 0xFFFFFFF0u;

    // A count of four billion at the head of a section of a few bytes.
    cyprisme::u64 pagesOffset = 0;
    int tried = 0;
    for (const auto& section : header.value().sections) {
        if (section.type == cyprisme::SectionType::StreamingPagesBlob) {
            pagesOffset = section.offset;
        }
        if (section.type == cyprisme::SectionType::MaterialsAndSurfaceFlags ||
            section.type == cyprisme::SectionType::StreamingPageTable) {
            std::vector<cyprisme::u8> hostile = bytes.value();
            std::memcpy(hostile.data() + section.offset, &huge, sizeof(huge));
            auto refused = cyprisme::readCyprismeFromMemory(hostile, trusting);
            CYPRISME_CHECK(!refused.hasValue());
            CYPRISME_CHECK(refused.code() == cyprisme::StatusCode::CorruptData);
            ++tried;
        }
    }
    CYPRISME_CHECK(tried == 2);

    // A page: its header counts, then one corner of one triangle.
    const cyprisme::CyprismeAsset& asset = good.value();
    const cyprisme::StreamingPageDesc* desc = asset.findPageDesc(asset.pages[0].pageIndex);
    CYPRISME_CHECK(desc != nullptr && pagesOffset != 0);
    if (desc == nullptr) {
        return;
    }
    const std::vector<cyprisme::u8> blob(bytes.value().begin() + static_cast<std::ptrdiff_t>(pagesOffset + desc->blobOffset),
                                         bytes.value().begin() + static_cast<std::ptrdiff_t>(pagesOffset + desc->blobOffset + desc->compressedSize));
    cyprisme::StreamingPageDesc unhashed = *desc;
    unhashed.pageHash64 = 0; // the hash is not what is tested here
    const auto mode = asset.quantization.positionMode;
    auto page = cyprisme::decodeCyprismePageBlob(blob, unhashed, mode);
    CYPRISME_CHECK(page.hasValue());
    if (!page.hasValue()) {
        return;
    }
    {
        std::vector<cyprisme::u8> hostile = blob;
        std::memcpy(hostile.data() + 16, &huge, sizeof(huge)); // vertexCount
        auto refused = cyprisme::decodeCyprismePageBlob(hostile, unhashed, mode);
        CYPRISME_CHECK(!refused.hasValue() && refused.code() == cyprisme::StatusCode::CorruptData);
    }
    {
        std::vector<cyprisme::u8> hostile = blob;
        std::memcpy(hostile.data() + 24, &huge, sizeof(huge)); // meshletVertexCount
        auto refused = cyprisme::decodeCyprismePageBlob(hostile, unhashed, mode);
        CYPRISME_CHECK(!refused.hasValue() && refused.code() == cyprisme::StatusCode::CorruptData);
    }
    {
        // The triangle bytes come last: after the header (60 bytes), the meshlets and five streams.
        cyprisme::u32 sizes[6] = {};
        std::memcpy(sizes, blob.data() + 36, sizeof(sizes));
        const std::size_t triangles = 60u + page.value().meshlets.size() * sizeof(cyprisme::gpu::GpuMeshlet) +
                                      sizes[0] + sizes[1] + sizes[2] + sizes[3] + sizes[4];
        const auto& meshlet = page.value().meshlets[0];
        CYPRISME_CHECK(meshlet.triangleCount > 0 && meshlet.vertexCount < 255u);
        CYPRISME_CHECK(triangles + meshlet.triangleOffset < blob.size());
        std::vector<cyprisme::u8> hostile = blob;
        hostile[triangles + meshlet.triangleOffset] = 0xFFu; // a corner past the meshlet's vertices
        auto refused = cyprisme::decodeCyprismePageBlob(hostile, unhashed, mode);
        CYPRISME_CHECK(!refused.hasValue() && refused.code() == cyprisme::StatusCode::CorruptData);
    }
}

int main() {
    testTestMeshesFaceOutward();
    testCleanerHandlesBadGeometry();
    testSmallTrianglesAreKept();
    testMirroredUvSeamTangents();
    testCookSerializeReadRoundTripAndDeterminism();
    testAllPositionQuantizationModes();
    testReaderRefusesHostileCounts();

    if (gFailures != 0) {
        std::fprintf(stderr, "MeshletRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("MeshletRegression PASSED\n");
    return 0;
}
