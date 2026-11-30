#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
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
        const cyprisme::Vec3 sc{m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z};
        for (cyprisme::u32 v = 0; v < m.vertexCount; ++v) {
            const cyprisme::u32 pv = loaded.pages[0].meshletVertices[m.vertexOffset + v];
            const cyprisme::Vec3 pos = loaded.decodePosition(loaded.pages[0], pv);
            const float dist = cyprisme::length(pos - sc);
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
            const float r = cyprisme::length(p);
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
            const cyprisme::Vec3& v = m.positions[m.indices[t * 3u + k]];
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

int main() {
    testTestMeshesFaceOutward();
    testCleanerHandlesBadGeometry();
    testCookSerializeReadRoundTripAndDeterminism();
    testAllPositionQuantizationModes();

    if (gFailures != 0) {
        std::fprintf(stderr, "MeshletRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("MeshletRegression PASSED\n");
    return 0;
}
