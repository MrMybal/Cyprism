#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"

#include <chrono>
#include <cstdio>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

} // namespace

int main() {
    std::printf("=== Cyprisme v%s Reproducible Measurements ===\n", cyprisme::versionString());
    const auto activeBackend = cyprisme::resolveBackend(cyprisme::CpuBackend::automatic);
    std::printf("Active SIMD backend: %s\n\n", cyprisme::backendName(activeBackend));

    // Generate a 128x64 torus (16,384 triangles, 8,192 vertices)
    const auto torus = cyprisme::testutil::makeTorus(128, 64, 400.0f, 100.0f);
    const std::size_t rawBytes = torus.positions.size() * sizeof(cyskalyr::Vec3) +
                                 torus.normals.size() * sizeof(cyskalyr::Vec3) +
                                 torus.uv0.size() * sizeof(cyskalyr::Vec2) +
                                 torus.indices.size() * sizeof(cyprisme::u32);

    // 1. Cooking benchmark (with Cluster DAG + RT + Proxies)
    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm16;
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 32u * 1024u;
    settings.buildRtMetadata = true;
    settings.buildCollisionProxy = true;
    settings.buildVisibilityProxy = true;

    const auto tCook0 = Clock::now();
    auto cookRes = cyprisme::cookMesh(torus, settings);
    const auto tCook1 = Clock::now();
    if (!cookRes) {
        std::fprintf(stderr, "Cook failed: %s\n", cookRes.status().message.c_str());
        return 1;
    }
    const auto& cookedAsset = cookRes.value().asset;

    // 2. Serialization & compression ratio
    const auto tWrite0 = Clock::now();
    auto binRes = cyprisme::writeCyprismeToMemory(cookedAsset);
    const auto tWrite1 = Clock::now();
    if (!binRes) {
        std::fprintf(stderr, "Write failed: %s\n", binRes.status().message.c_str());
        return 1;
    }
    const auto& bytes = binRes.value();

    cyprisme::u64 totalUncompressedPages = 0;
    cyprisme::u64 totalCompressedPages = 0;
    {
        auto hdrAsset = cyprisme::readCyprismeFromMemory(bytes);
        if (hdrAsset) {
            for (const auto& pt : hdrAsset.value().pageTable) {
                totalUncompressedPages += pt.uncompressedSize;
                totalCompressedPages += pt.compressedSize;
            }
        }
    }

    std::printf("[1] Cooking (16,384 tris -> DAG maxLod=%u, %zu pages, %llu meshlets):\n",
                cookedAsset.maxLodLevel, cookedAsset.pages.size(),
                static_cast<unsigned long long>(cookedAsset.totalResidentMeshlets()));
    std::printf("    Cook time          : %.2f ms\n", elapsedMs(tCook0, tCook1));
    std::printf("    Write/Encode time  : %.2f ms\n", elapsedMs(tWrite0, tWrite1));
    std::printf("    Raw input size     : %.1f KB\n", static_cast<double>(rawBytes) / 1024.0);
    std::printf("    .cyprisme total    : %.1f KB (pages compressed %.1f KB / %.1f KB, ratio %.2fx)\n\n",
                static_cast<double>(bytes.size()) / 1024.0,
                static_cast<double>(totalCompressedPages) / 1024.0,
                static_cast<double>(totalUncompressedPages) / 1024.0,
                totalCompressedPages > 0
                    ? static_cast<double>(totalUncompressedPages) /
                          static_cast<double>(totalCompressedPages)
                    : 1.0);

    // 3. Full & Position-Only Read / Decompression benchmark
    constexpr int kReadIters = 20;
    const auto tReadFull0 = Clock::now();
    cyprisme::CyprismeAsset loadedAsset{};
    for (int i = 0; i < kReadIters; ++i) {
        auto r = cyprisme::readCyprismeFromMemory(bytes);
        if (!r) return 1;
        loadedAsset = r.takeValue();
    }
    const auto tReadFull1 = Clock::now();

    cyprisme::ReadOptions posOpts{};
    posOpts.skipShadingAttributes = true;
    const auto tReadPos0 = Clock::now();
    for (int i = 0; i < kReadIters; ++i) {
        auto r = cyprisme::readCyprismeFromMemory(bytes, posOpts);
        if (!r) return 1;
    }
    const auto tReadPos1 = Clock::now();

    const double avgFullMs = elapsedMs(tReadFull0, tReadFull1) / kReadIters;
    const double avgPosMs = elapsedMs(tReadPos0, tReadPos1) / kReadIters;
    const double fullThroughputMb =
        (static_cast<double>(totalUncompressedPages) / (1024.0 * 1024.0)) / (avgFullMs / 1000.0);

    std::printf("[2] Decompression (%d iterations):\n", kReadIters);
    std::printf("    Full decode        : %.3f ms (%.1f MB/s uncompressed)\n", avgFullMs,
                fullThroughputMb);
    std::printf("    Position-only      : %.3f ms\n\n", avgPosMs);

    // 4. SIMD vs Scalar Refit & Batch Culling benchmark
    // Refit the page with the most meshlets (page 0 is the DAG root page and holds very few).
    const cyprisme::MeshletPageData* refitPage = &loadedAsset.pages[0];
    for (const auto& p : loadedAsset.pages) {
        if (p.meshlets.size() > refitPage->meshlets.size()) {
            refitPage = &p;
        }
    }
    const auto& page0 = *refitPage;
    std::vector<cyskalyr::Vec3> deformed(page0.vertexCount);
    for (cyprisme::u32 v = 0; v < page0.vertexCount; ++v) {
        deformed[v] = loadedAsset.decodePosition(page0, v);
    }
    std::vector<cyprisme::gpu::GpuMeshletBounds> boundsOut(page0.meshlets.size());
    std::vector<cyskalyr::Aabb> aabbsOut(page0.meshlets.size());
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);

    constexpr int kRefitIters = 500;
    const auto tRefitSc0 = Clock::now();
    for (int i = 0; i < kRefitIters; ++i) {
        cyprisme::refitMeshletBounds(page0, deformed, boundsOut, aabbsOut, scratch,
                                     cyprisme::CpuBackend::scalar);
    }
    const auto tRefitSc1 = Clock::now();

    const auto tRefitSimd0 = Clock::now();
    for (int i = 0; i < kRefitIters; ++i) {
        cyprisme::refitMeshletBounds(page0, deformed, boundsOut, aabbsOut, scratch, activeBackend);
    }
    const auto tRefitSimd1 = Clock::now();

    constexpr std::size_t kCullN = 8192;
    std::vector<cyprisme::gpu::GpuMeshletBounds> cullBatch(kCullN);
    for (std::size_t i = 0; i < kCullN; ++i) {
        cullBatch[i].boundingSphere = {static_cast<float>(i % 64) - 32.0f, 0.0f, -10.0f, 1.0f};
        cullBatch[i].normalCone = {0.0f, 0.0f, 1.0f, 0.3f};
    }
    cyskalyr::Frustum frustum{};
    frustum.planes[0] = {{1.0f, 0.0f, 0.0f}, 20.0f};
    frustum.planes[1] = {{-1.0f, 0.0f, 0.0f}, 20.0f};
    frustum.planes[2] = {{0.0f, 1.0f, 0.0f}, 20.0f};
    frustum.planes[3] = {{0.0f, -1.0f, 0.0f}, 20.0f};
    frustum.planes[4] = {{0.0f, 0.0f, -1.0f}, -1.0f};
    frustum.planes[5] = {{0.0f, 0.0f, 1.0f}, 100.0f};
    std::vector<cyprisme::u8> mask(kCullN, 0u);

    constexpr int kCullIters = 1000;
    const auto tCullSc0 = Clock::now();
    for (int i = 0; i < kCullIters; ++i) {
        cyprisme::cullMeshletsBatch(cullBatch, frustum, {0.0f, 0.0f, 0.0f}, true, mask,
                                    cyprisme::CpuBackend::scalar);
    }
    const auto tCullSc1 = Clock::now();

    const auto tCullSimd0 = Clock::now();
    for (int i = 0; i < kCullIters; ++i) {
        cyprisme::cullMeshletsBatch(cullBatch, frustum, {0.0f, 0.0f, 0.0f}, true, mask,
                                    activeBackend);
    }
    const auto tCullSimd1 = Clock::now();

    const double refitScMs = elapsedMs(tRefitSc0, tRefitSc1) / kRefitIters;
    const double refitSimdMs = elapsedMs(tRefitSimd0, tRefitSimd1) / kRefitIters;
    const double cullScMs = elapsedMs(tCullSc0, tCullSc1) / kCullIters;
    const double cullSimdMs = elapsedMs(tCullSimd0, tCullSimd1) / kCullIters;

    std::printf("[3] SIMD Refit & Batch Culling:\n");
    std::printf("    Refit (%zu meshlets): scalar=%.4f ms, %s=%.4f ms (%.2fx)\n",
                page0.meshlets.size(), refitScMs, cyprisme::backendName(activeBackend), refitSimdMs,
                refitSimdMs > 0.0 ? refitScMs / refitSimdMs : 1.0);
    std::printf("    Cull  (%zu meshlets): scalar=%.4f ms, %s=%.4f ms (%.2fx)\n\n", kCullN,
                cullScMs, cyprisme::backendName(activeBackend), cullSimdMs,
                cullSimdMs > 0.0 ? cullScMs / cullSimdMs : 1.0);

    // 5. Collision extraction & zero-copy visitTriangles benchmark
    cyprisme::CollisionExtractOptions colOpts{};
    colOpts.sourceMode = cyprisme::CollisionSourceMode::BaseLod0;
    colOpts.weldClusterSeams = true;
    const auto tExt0 = Clock::now();
    auto colRes = cyprisme::extractCollisionSource(loadedAsset, colOpts);
    const auto tExt1 = Clock::now();

    cyprisme::u64 visitCount = 0;
    cyprisme::TriangleVisitOptions vOpts{};
    vOpts.requiredFlags = cyprisme::SurfaceFlags::BlocksCollision;
    const auto tVis0 = Clock::now();
    visitCount = cyprisme::visitTriangles(loadedAsset, vOpts, [&](const cyprisme::TriangleView&) {});
    const auto tVis1 = Clock::now();

    std::printf("[4] Geometry Extraction (Collision & Zero-Copy Visitor):\n");
    std::printf("    extractCollisionSource (welded %zu tris): %.3f ms\n",
                colRes ? colRes.value().triangleMaterialIds.size() : 0u, elapsedMs(tExt0, tExt1));
    std::printf("    visitTriangles zero-copy (%llu tris)    : %.3f ms\n",
                static_cast<unsigned long long>(visitCount), elapsedMs(tVis0, tVis1));

    return 0;
}
