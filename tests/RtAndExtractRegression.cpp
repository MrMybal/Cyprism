#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/ProxyBuilder.h"
#include "cyprisme/cook/Writer.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <utility>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] RtAndExtractRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

/// Builds a multi-material test scene:
/// - Submesh 0: Watertight torus (Opaque + BlocksCollision + BlocksVisibility)
/// - Submesh 1: Alpha-tested foliage/fence grid (AlphaTested + DoubleSided + BlocksVisibility, NO BlocksCollision)
/// - Submesh 2: Decorative hologram volume (Translucent + RenderOnly — neither collision nor visibility!)
cyprisme::RawMesh makeMultiMaterialScene() {
    auto torus = cyprisme::testutil::makeTorus(32, 16, 250.0f, 70.0f);
    auto fence = cyprisme::testutil::makeGrid(8, 8, 400.0f, 400.0f);
    auto holo = cyprisme::testutil::makeUvSphere(8, 12, 50.0f);

    cyprisme::RawMesh combined{};
    combined.materials = {
        {"solid_metal", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 10u},
        {"alpha_fence",
         cyprisme::SurfaceFlags::AlphaTested | cyprisme::SurfaceFlags::DoubleSided |
             cyprisme::SurfaceFlags::BlocksVisibility,
         0.4f, 20u},
        {"holo_fx", cyprisme::SurfaceFlags::Translucent | cyprisme::SurfaceFlags::RenderOnly, 0.5f,
         30u},
    };

    auto appendMesh = [&](const cyprisme::RawMesh& src, cyprisme::u32 matIdx,
                          const cyskalyr::Vec3& offset) {
        const cyprisme::u32 baseV = static_cast<cyprisme::u32>(combined.positions.size());
        const cyprisme::u32 firstI = static_cast<cyprisme::u32>(combined.indices.size());
        for (std::size_t i = 0; i < src.positions.size(); ++i) {
            combined.positions.push_back(src.positions[i] + offset);
            combined.normals.push_back(i < src.normals.size() ? src.normals[i]
                                                              : cyskalyr::Vec3{0.0f, 0.0f, 1.0f});
            combined.uv0.push_back(i < src.uv0.size() ? src.uv0[i] : cyskalyr::Vec2{0.0f, 0.0f});
        }
        for (cyprisme::u32 idx : src.indices) {
            combined.indices.push_back(baseV + idx);
        }
        combined.submeshes.push_back(
            cyprisme::RawSubmesh{matIdx, firstI, static_cast<cyprisme::u32>(src.indices.size())});
    };

    appendMesh(torus, 0u, {0.0f, 0.0f, 0.0f});
    appendMesh(fence, 1u, {600.0f, 0.0f, 0.0f});
    appendMesh(holo, 2u, {-600.0f, 0.0f, 0.0f});

    // Attach opaque Cyphys UserChunk
    cyprisme::UserChunk chunk{};
    chunk.fourCC = cyprisme::makeFourCC('P', 'H', 'Y', 'X');
    chunk.payload = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
    combined.userChunks.push_back(chunk);

    return combined;
}

std::size_t countOpenEdges(const std::vector<cyprisme::u32>& indices) {
    std::map<std::pair<cyprisme::u32, cyprisme::u32>, cyprisme::u32> counts;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3u) {
        const cyprisme::u32 v[3] = {indices[i], indices[i + 1u], indices[i + 2u]};
        for (int e = 0; e < 3; ++e) {
            cyprisme::u32 a = v[e];
            cyprisme::u32 b = v[(e + 1) % 3];
            if (a > b) std::swap(a, b);
            ++counts[{a, b}];
        }
    }
    std::size_t open = 0;
    for (const auto& [edge, c] : counts) {
        if (c != 2u) ++open;
    }
    return open;
}

void testRtDescriptorsAndExtraction() {
    const auto scene = makeMultiMaterialScene();

    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
    settings.buildClusterDag = true;
    settings.buildRtMetadata = true;
    settings.buildCollisionProxy = true;
    settings.collisionProxyTargetRatio = 0.35f;
    settings.buildVisibilityProxy = true;
    settings.visibilityProxyTargetRatio = 0.5f;

    auto cookRes = cyprisme::cookMesh(scene, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;

    auto binRes = cyprisme::writeCyprismeToMemory(cookRes.value().asset);
    CYPRISME_CHECK(binRes.hasValue());
    if (!binRes) return;

    // 1. Full read: verify RT descriptors (BLAS, ClusterGroupBLAS, CLAS, DynamicRefit)
    auto fullRes = cyprisme::readCyprismeFromMemory(binRes.value());
    CYPRISME_CHECK(fullRes.hasValue());
    if (!fullRes) return;
    const auto& asset = fullRes.value();

    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasRtMetadata));
    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasCollisionProxy));
    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasVisibilityProxy));

    auto blasRes = cyprisme::buildBlasBuildDesc(asset, 0u);
    CYPRISME_CHECK(blasRes.hasValue());
    if (blasRes) {
        const auto& blas = blasRes.value();
        CYPRISME_CHECK(blas.geometries.size() == 3u); // 3 materials -> 3 BLAS geometry slices
        CYPRISME_CHECK(blas.geometries[0].isOpaque());
        CYPRISME_CHECK(blas.geometries[1].isAlphaMasked());
        CYPRISME_CHECK(blas.geometries[1].isDoubleSided());
        CYPRISME_CHECK(!blas.geometries[2].isOpaque());
        CYPRISME_CHECK(!blas.positions.empty());
        CYPRISME_CHECK(!blas.indices.empty());
    }

    const auto groupBlas = cyprisme::buildClusterGroupBlasDescs(asset);
    CYPRISME_CHECK(!groupBlas.empty());
    for (const auto& g : groupBlas) {
        CYPRISME_CHECK(g.meshletCount > 0u);
        CYPRISME_CHECK(g.totalTriangles > 0u);
        CYPRISME_CHECK(!g.localAabb.isEmpty());
    }

    const auto clas = cyprisme::buildClusterAccelerationDescs(asset);
    CYPRISME_CHECK(clas.size() == asset.totalResidentMeshlets());
    for (const auto& c : clas) {
        CYPRISME_CHECK(c.vertexCount > 0u && c.vertexCount <= 64u);
        CYPRISME_CHECK(c.triangleCount > 0u && c.triangleCount <= 64u);
    }

    const auto dynRefit = cyprisme::buildDynamicBlasRefitDesc(asset);
    CYPRISME_CHECK(!dynRefit.allowUpdate); // Static mesh

    // 2. Collision Extraction from BaseLod0: MUST ONLY include submesh 0 (BlocksCollision)
    //    and seam-welding MUST produce a watertight closed torus (0 open edges)!
    cyprisme::CollisionExtractOptions colOpts{};
    colOpts.sourceMode = cyprisme::CollisionSourceMode::BaseLod0;
    colOpts.weldClusterSeams = true;
    colOpts.weldEpsilon = 0.1f;
    colOpts.computeWorldPositions = true;
    colOpts.worldTransform = cyskalyr::DMat4::fromTranslation({1.0e11, 5.0e9, -2.0e10}); // LWC 1 million km!

    auto colBaseRes = cyprisme::extractCollisionSource(asset, colOpts);
    CYPRISME_CHECK(colBaseRes.hasValue());
    if (colBaseRes) {
        const auto& col = colBaseRes.value();
        CYPRISME_CHECK(col.triangleMaterialIds.size() == 32u * 16u * 2u); // Exact torus only!
        for (cyprisme::u16 m : col.triangleMaterialIds) {
            CYPRISME_CHECK(m == 0u);
        }
        // Welded torus extracted from meshlets must be 100% watertight (0 open edges)
        CYPRISME_CHECK(countOpenEdges(col.indices) == 0u);
        // Verify LWC double-precision worldPositions preserved exact translation
        CYPRISME_CHECK(col.worldPositions.size() == col.positions.size());
        CYPRISME_CHECK(std::fabs(col.worldPositions[0].x - (1.0e11 + col.positions[0].x)) < 1e-4);
    }

    // 3. Collision Extraction from DAG cut by triangle budget (still seam-welded & watertight!)
    cyprisme::CollisionExtractOptions colDagOpts{};
    colDagOpts.sourceMode = cyprisme::CollisionSourceMode::DagTriangleBudget;
    colDagOpts.maxTriangles = 600u;
    colDagOpts.weldClusterSeams = true;
    colDagOpts.weldEpsilon = 0.1f;
    auto colDagRes = cyprisme::extractCollisionSource(asset, colDagOpts);
    CYPRISME_CHECK(colDagRes.hasValue());
    if (colDagRes) {
        const auto& colDag = colDagRes.value();
        CYPRISME_CHECK(!colDag.indices.empty());
        CYPRISME_CHECK(colDag.triangleMaterialIds.size() < 32u * 16u * 2u);
        CYPRISME_CHECK(countOpenEdges(colDag.indices) == 0u);
    }

    // 4. Visibility Extraction: MUST include submesh 0 (Opaque) + submesh 1 (AlphaTested),
    //    EXCLUDE submesh 2 (RenderOnly), and extract UV0 ONLY for AlphaTested triangles!
    cyprisme::VisibilityExtractOptions visOpts{};
    visOpts.sourceMode = cyprisme::VisibilitySourceMode::ExactRenderLod0;
    visOpts.includeAlphaTestUvs = true;
    visOpts.includeFaceNormals = true;
    auto visRes = cyprisme::extractVisibilityGeometry(asset, visOpts);
    CYPRISME_CHECK(visRes.hasValue());
    if (visRes) {
        const auto& vis = visRes.value();
        const std::size_t expectedTorusTris = 32u * 16u * 2u;
        const std::size_t expectedFenceTris = 8u * 8u * 2u;
        CYPRISME_CHECK(vis.triangleMaterialIds.size() == expectedTorusTris + expectedFenceTris);
        // Selective alpha-test UVs: ONLY fence triangles get UV entries (zero overhead on opaque torus!)
        CYPRISME_CHECK(vis.alphaTestTriangles.size() == expectedFenceTris);
        CYPRISME_CHECK(vis.faceNormals.size() == vis.triangleMaterialIds.size());
        for (const auto& at : vis.alphaTestTriangles) {
            CYPRISME_CHECK(at.materialSlotId == 1u);
        }
    }

    // 5. Zero-copy visitTriangles streaming visitor
    cyprisme::TriangleVisitOptions visitOpts{};
    visitOpts.requiredFlags = cyprisme::SurfaceFlags::BlocksVisibility;
    visitOpts.includeAlphaTestUvs = true;
    cyprisme::u64 visitedTotal = 0;
    cyprisme::u64 visitedAlphaUv = 0;
    const cyprisme::u64 returnedCount = cyprisme::visitTriangles(
        asset, visitOpts, [&](const cyprisme::TriangleView& tv) {
            ++visitedTotal;
            if (tv.hasUvs) {
                ++visitedAlphaUv;
            }
        });
    CYPRISME_CHECK(returnedCount == visitedTotal);
    CYPRISME_CHECK(visitedTotal == 32u * 16u * 2u + 8u * 8u * 2u);
    CYPRISME_CHECK(visitedAlphaUv == 8u * 8u * 2u);

    // 6. Partial `.cyprisme` read (dedicated server / physics tool mode):
    //    Load ONLY proxies + UserChunks WITHOUT decompressing ANY render pages!
    cyprisme::ReadOptions proxyOnlyOpts{};
    proxyOnlyOpts.loadProxiesOnly = true;
    proxyOnlyOpts.loadUserChunks = true;
    auto proxyOnlyRes = cyprisme::readCyprismeFromMemory(binRes.value(), proxyOnlyOpts);
    CYPRISME_CHECK(proxyOnlyRes.hasValue());
    if (proxyOnlyRes) {
        const auto& lightAsset = proxyOnlyRes.value();
        CYPRISME_CHECK(lightAsset.pages.empty()); // Zero render pages loaded!
        CYPRISME_CHECK(!lightAsset.collisionProxy.empty());
        CYPRISME_CHECK(!lightAsset.visibilityProxy.empty());
        CYPRISME_CHECK(lightAsset.collisionProxy.indices.size() / 3u < 32u * 16u * 2u);

        cyprisme::CollisionExtractOptions proxyColOpts{};
        proxyColOpts.sourceMode = cyprisme::CollisionSourceMode::CookedCollisionProxy;
        auto proxyCol = cyprisme::extractCollisionSource(lightAsset, proxyColOpts);
        CYPRISME_CHECK(proxyCol.hasValue());
        CYPRISME_CHECK(!proxyCol.value().indices.empty());

        cyprisme::VisibilityExtractOptions proxyVisOpts{};
        proxyVisOpts.sourceMode = cyprisme::VisibilitySourceMode::VisibilityProxy;
        proxyVisOpts.includeAlphaTestUvs = true;
        auto proxyVis = cyprisme::extractVisibilityGeometry(lightAsset, proxyVisOpts);
        CYPRISME_CHECK(proxyVis.hasValue());
        CYPRISME_CHECK(!proxyVis.value().alphaTestTriangles.empty());

        const auto* uc = lightAsset.findUserChunk(cyprisme::makeFourCC('P', 'H', 'Y', 'X'));
        CYPRISME_CHECK(uc != nullptr);
        CYPRISME_CHECK(uc && uc->payload.size() == 6u);
    }
}

} // namespace

// B4 (audit of 2026-12-22): a part that could not be simplified stays at its level as a root cluster,
// and every extraction of a coarser level left it out. A level is the whole surface.
void testEveryLodHasTheWholeSurface() {
    cyprisme::RawMesh scene{};
    cyprisme::testutil::appendMesh(scene, cyprisme::testutil::makeTorus(64, 32, 300.0f, 80.0f),
                                   {"torus", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    cyprisme::testutil::appendMesh(scene, cyprisme::testutil::makeUvSphere(4, 6, 20.0f),
                                   {"small", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 1u},
                                   {0.0f, 0.0f, 200.0f});
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 12u * 1024u;
    auto cooked = cyprisme::cookMesh(scene, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    const auto& asset = cooked.value().asset;
    CYPRISME_CHECK(asset.maxLodLevel >= 3u);

    std::size_t coarsest = 0;
    for (cyprisme::u32 lod = 0; lod <= asset.maxLodLevel + 2u; ++lod) { // past the last level: the last
        cyprisme::VisibilityExtractOptions vis{};
        vis.sourceMode = cyprisme::VisibilitySourceMode::DagLevel;
        vis.dagLevel = lod;
        vis.weldEpsilon = 0.05f; // above the quantization step, for the seam of the sphere
        const auto visibility = cyprisme::extractVisibilityGeometry(asset, vis);
        CYPRISME_CHECK(visibility.hasValue());
        std::size_t visTotal = 0;
        std::size_t visSmall = 0;
        if (visibility) {
            visTotal = visibility.value().indices.size() / 3u;
            for (const auto m : visibility.value().triangleMaterialIds) visSmall += m == 1u ? 1u : 0u;
            CYPRISME_CHECK(countOpenEdges(visibility.value().indices) == 0u);
        }
        const auto blas = cyprisme::buildBlasBuildDesc(asset, lod);
        CYPRISME_CHECK(blas.hasValue());
        std::size_t blasTotal = 0;
        std::size_t blasSmall = 0;
        if (blas) {
            for (const auto& g : blas.value().geometries) {
                blasTotal += g.indexCount / 3u;
                blasSmall += g.materialIndex == 1u ? g.indexCount / 3u : 0u;
            }
        }
        std::size_t visitSmall = 0;
        cyprisme::TriangleVisitOptions visit{};
        visit.lodLevel = lod;
        const auto visitTotal = cyprisme::visitTriangles(asset, visit, [&](const cyprisme::TriangleView& t) {
            visitSmall += t.materialSlotId == 1u ? 1u : 0u;
        });
        CYPRISME_CHECK(visSmall == 36u);
        CYPRISME_CHECK(blasSmall == 36u);
        CYPRISME_CHECK(visitSmall == 36u);
        CYPRISME_CHECK(visTotal == blasTotal && visTotal == visitTotal);

        if (lod == 0u) {
            CYPRISME_CHECK(visTotal == scene.indices.size() / 3u);
            const auto refit = cyprisme::buildDynamicBlasRefitDesc(asset);
            CYPRISME_CHECK(refit.totalDynamicTriangles == visTotal);
        }
        coarsest = visTotal;
    }
    CYPRISME_CHECK(coarsest < scene.indices.size() / 3u / 4u);
}

/// A proxy may keep one triangle in a thousand: the ratio used to stop at one in twenty. The torus is
/// closed: the simplifier keeps open borders as they are.
void testProxyOfAVeryDenseMesh() {
    const auto torus = cyprisme::testutil::makeTorus(400, 200);
    const auto cleaned = cyprisme::cleanMesh(torus);
    CYPRISME_CHECK(cleaned.hasValue());
    if (!cleaned) return;
    const std::size_t triangles = torus.indices.size() / 3u;
    cyprisme::ProxyBuildSettings settings{};
    settings.targetTriangleRatio = 0.001f;
    settings.targetError = 0.1f;
    const auto proxy = cyprisme::buildCollisionProxy(cleaned.value(), settings);
    CYPRISME_CHECK(proxy.hasValue());
    if (!proxy) return;
    const std::size_t kept = proxy.value().indices.size() / 3u;
    std::printf("[proxy] %zu triangles of %zu\n", kept, triangles);
    CYPRISME_CHECK(kept >= 20u && kept <= triangles / 500u);

    // The error still bounds what the shape loses, whatever the ratio
    settings.targetTriangleRatio = 0.0f;
    settings.targetError = 0.001f;
    const auto fine = cyprisme::buildCollisionProxy(cleaned.value(), settings);
    CYPRISME_CHECK(fine.hasValue() && fine.value().indices.size() / 3u > 2u * kept);
}

int main() {
    testRtDescriptorsAndExtraction();
    testEveryLodHasTheWholeSurface();
    testProxyOfAVeryDenseMesh();

    if (gFailures != 0) {
        std::fprintf(stderr, "RtAndExtractRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("RtAndExtractRegression PASSED\n");
    return 0;
}
