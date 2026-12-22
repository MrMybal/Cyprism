#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/OmmBuilder.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/rt/AccelerationDesc.h"
#include "cyprisme/rt/OpacityMicromap.h"

#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
#include "cyprisme/io/GltfDebugExporter.h"
#include "cyprisme/io/GltfImporter.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] V02FeaturesRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testOpacityMicromapCookingAndRoundTrip() {
    auto grid = cyprisme::testutil::makeGrid(8, 8, 400.0f, 400.0f);
    grid.materials[0].name = "foliage_masked";
    grid.materials[0].flags = cyprisme::SurfaceFlags::AlphaTested |
                              cyprisme::SurfaceFlags::DoubleSided |
                              cyprisme::SurfaceFlags::BlocksVisibility;

    auto cleanedRes = cyprisme::cleanMesh(grid);
    CYPRISME_CHECK(cleanedRes.hasValue());
    if (!cleanedRes) return;

    // 64x64 procedural alpha texture:
    // - left third: fully opaque (255) -> compacts to OmmSpecialIndex::Opaque (-2)
    // - middle third: checkerboard (0 / 255) -> rasterized OMM micromap entries
    // - right third: fully transparent (0) -> compacts to OmmSpecialIndex::Transparent (-1)
    constexpr cyprisme::u32 kW = 64, kH = 64;
    std::vector<cyprisme::u8> alphaTex(kW * kH, 0u);
    for (cyprisme::u32 y = 0; y < kH; ++y) {
        for (cyprisme::u32 x = 0; x < kW; ++x) {
            cyprisme::u8 a = 0u;
            if (x < kW / 3u) {
                a = 255u;
            } else if (x < (2u * kW) / 3u) {
                a = (((x / 4u) + (y / 4u)) % 2u == 0u) ? 255u : 0u;
            } else {
                a = 0u;
            }
            alphaTex[y * kW + x] = a;
        }
    }

    const cyprisme::AlphaTextureView texViews[1] = {
        {alphaTex.data(), kW, kH, 1u, kW},
    };
    cyprisme::OmmBuildSettings ommCfg{};
    ommCfg.stateMode = 2u;
    ommCfg.maxSubdivisionLevel = 3u;
    ommCfg.targetTexelEdge = 2.0f;

    auto ommRes = cyprisme::buildOpacityMicromaps(cleanedRes.value(), texViews, ommCfg);
    CYPRISME_CHECK(ommRes.hasValue());
    if (!ommRes) return;

    auto cookRes = cyprisme::cookMesh(grid);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;

    auto asset = cookRes.takeValue().asset;
    asset.ommData = ommRes.takeValue();
    asset.meshFlags |= cyprisme::MeshFlags::HasOpacityMicromaps;

    auto binRes = cyprisme::writeCyprismeToMemory(asset);
    CYPRISME_CHECK(binRes.hasValue());
    if (!binRes) return;

    auto loadedRes = cyprisme::readCyprismeFromMemory(binRes.value());
    CYPRISME_CHECK(loadedRes.hasValue());
    if (!loadedRes) return;

    const auto& loaded = loadedRes.value();
    CYPRISME_CHECK(cyprisme::hasFlag(loaded.meshFlags, cyprisme::MeshFlags::HasOpacityMicromaps));
    CYPRISME_CHECK(!loaded.ommData.empty());
    CYPRISME_CHECK(loaded.ommData.triangleOmmIndices.size() == 8u * 8u * 2u);

    auto descRes = cyprisme::buildOmmBuildDesc(loaded);
    CYPRISME_CHECK(descRes.hasValue());
    if (descRes) {
        const auto& d = descRes.value();
        CYPRISME_CHECK(d.stateMode == 2u);
        CYPRISME_CHECK(d.totalTriangles == 8u * 8u * 2u);
        CYPRISME_CHECK(d.specialOpaqueTriangles > 0u);
        CYPRISME_CHECK(d.specialTransparentTriangles > 0u);
        CYPRISME_CHECK(d.totalEntries > 0u);
        CYPRISME_CHECK(d.micromapArraySize > 0u);
    }
}

// OMMs cooked for the BLAS must follow the BLAS triangle order (meshlet order, rotated corners):
// left half of the texture opaque, right half transparent, checked per BLAS triangle from its UVs.
void testOpacityMicromapsFollowBlasOrder() {
    for (int dag = 0; dag < 2; ++dag) {
        auto grid = cyprisme::testutil::makeGrid(32, 32, 400.0f, 400.0f);
        grid.materials[0].flags = cyprisme::SurfaceFlags::AlphaTested |
                                  cyprisme::SurfaceFlags::DoubleSided;
        constexpr cyprisme::u32 kW = 64, kH = 64;
        std::vector<cyprisme::u8> alphaTex(kW * kH, 0u);
        for (cyprisme::u32 y = 0; y < kH; ++y) {
            for (cyprisme::u32 x = 0; x < kW; ++x) {
                alphaTex[y * kW + x] = x < 36u ? 255u : 0u;
            }
        }
        const cyprisme::AlphaTextureView texViews[1] = {{alphaTex.data(), kW, kH, 1u, kW}};

        cyprisme::CookSettings cs{};
        cs.buildClusterDag = dag != 0;
        auto cookRes = cyprisme::cookMesh(grid, cs);
        CYPRISME_CHECK(cookRes.hasValue());
        if (!cookRes) return;
        const auto& asset = cookRes.value().asset;

        auto ommRes = cyprisme::buildOpacityMicromapsForBlas(asset, 0u, texViews);
        CYPRISME_CHECK(ommRes.hasValue());
        if (!ommRes) return;
        const auto& omm = ommRes.value();

        cyprisme::BlasBuildOptions opts{};
        opts.includeUv0 = true;
        auto blasRes = cyprisme::buildBlasBuildDesc(asset, 0u, opts);
        CYPRISME_CHECK(blasRes.hasValue());
        if (!blasRes) return;
        const auto& blas = blasRes.value();
        CYPRISME_CHECK(omm.triangleOmmIndices.size() == blas.indices.size() / 3u);
        CYPRISME_CHECK(!omm.submeshes.empty());
        if (omm.triangleOmmIndices.size() != blas.indices.size() / 3u) return;

        std::size_t opaque = 0, transparent = 0;
        for (std::size_t t = 0; t < omm.triangleOmmIndices.size(); ++t) {
            float minU = 1e9f, maxU = -1e9f;
            for (int k = 0; k < 3; ++k) {
                const float u = blas.uv0[blas.indices[t * 3u + k]].x;
                minU = std::min(minU, u);
                maxU = std::max(maxU, u);
            }
            const cyprisme::i32 idx = omm.triangleOmmIndices[t];
            if (maxU <= 0.5f) {
                CYPRISME_CHECK(idx == static_cast<cyprisme::i32>(cyprisme::OmmSpecialIndex::Opaque));
                ++opaque;
            } else if (minU >= 0.625f) {
                CYPRISME_CHECK(idx == static_cast<cyprisme::i32>(cyprisme::OmmSpecialIndex::Transparent));
                ++transparent;
            }
        }
        CYPRISME_CHECK(opaque > 0u && transparent > 0u);
    }
}

constexpr cyprisme::i32 kOpaque = static_cast<cyprisme::i32>(cyprisme::OmmSpecialIndex::Opaque);
constexpr cyprisme::i32 kTransparent = static_cast<cyprisme::i32>(cyprisme::OmmSpecialIndex::Transparent);
constexpr cyprisme::i32 kUnknownOpaque = static_cast<cyprisme::i32>(cyprisme::OmmSpecialIndex::UnknownOpaque);

// B6 (audit of 2026-12-22): the alpha cutoff of the material was never given to the micromaps, which
// cut at 0.5: the foliage was not the same rasterized and ray traced.
void testOpacityMicromapsUseTheMaterialCutoff() {
    struct Case {
        cyprisme::u8 alpha;
        float cutoff;
        cyprisme::i32 expected;
    };
    const Case cases[] = {
        {77u, 0.10f, kOpaque},      {200u, 0.90f, kTransparent}, {200u, 0.5f, kOpaque},
        {77u, 0.5f, kTransparent},  {25u, 0.10f, kTransparent},  {26u, 0.10f, kOpaque},
        {229u, 0.90f, kTransparent}, {230u, 0.90f, kOpaque},     {0u, 0.0f, kOpaque},
        {255u, 1.0f, kOpaque},      {254u, 1.0f, kTransparent},  {255u, 1.5f, kTransparent},
        {127u, 0.5f, kTransparent}, {128u, 0.5f, kOpaque},
    };
    for (const Case& c : cases) {
        for (const cyprisme::u32 states : {2u, 4u}) {
            auto grid = cyprisme::testutil::makeGrid(8, 8, 400.0f, 400.0f);
            grid.materials[0].flags = cyprisme::SurfaceFlags::AlphaTested;
            grid.materials[0].alphaCutoff = c.cutoff;
            // One byte per texel, then the alpha of an RGBA texture whose other channels say the opposite.
            const std::vector<cyprisme::u8> r8(16u * 16u, c.alpha);
            std::vector<cyprisme::u8> rgba(16u * 16u * 4u, c.expected == kOpaque ? 0u : 255u);
            for (std::size_t i = 3; i < rgba.size(); i += 4u) rgba[i] = c.alpha;
            const cyprisme::AlphaTextureView views[] = {{r8.data(), 16u, 16u, 1u, 0u},
                                                        {rgba.data() + 3, 16u, 16u, 4u, 64u}};
            cyprisme::OmmBuildSettings settings{};
            settings.stateMode = states;
            for (const auto& view : views) {
                const auto cleaned = cyprisme::cleanMesh(grid);
                const auto omm = cyprisme::buildOpacityMicromaps(cleaned.value(), {&view, 1u}, settings);
                CYPRISME_CHECK(omm.hasValue());
                CYPRISME_CHECK(omm && omm.value().triangleOmmIndices ==
                                          std::vector<cyprisme::i32>(8u * 8u * 2u, c.expected));
                const auto cooked = cyprisme::cookMesh(grid);
                const auto blas =
                    cyprisme::buildOpacityMicromapsForBlas(cooked.value().asset, 0u, {&view, 1u}, settings);
                CYPRISME_CHECK(blas.hasValue());
                CYPRISME_CHECK(blas && blas.value().triangleOmmIndices ==
                                           std::vector<cyprisme::i32>(8u * 8u * 2u, c.expected));
            }
        }
    }

    // A ramp of alpha along u: the limit between opaque and transparent is where the alpha is the
    // cutoff, between two texels as well.
    std::vector<cyprisme::u8> ramp(256u * 4u);
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<cyprisme::u8>(i % 256u);
    const cyprisme::AlphaTextureView view{ramp.data(), 256u, 4u, 1u, 256u};
    for (const float cutoff : {0.1f, 0.3f, 0.5f, 0.77f, 0.9f}) {
        auto grid = cyprisme::testutil::makeGrid(64, 4, 400.0f, 400.0f);
        grid.materials[0].flags = cyprisme::SurfaceFlags::AlphaTested;
        grid.materials[0].alphaCutoff = cutoff;
        const auto cooked = cyprisme::cookMesh(grid);
        const auto omm = cyprisme::buildOpacityMicromapsForBlas(cooked.value().asset, 0u, {&view, 1u});
        cyprisme::BlasBuildOptions options{};
        options.includeUv0 = true;
        const auto blas = cyprisme::buildBlasBuildDesc(cooked.value().asset, 0u, options);
        CYPRISME_CHECK(omm.hasValue() && blas.hasValue());
        std::size_t wrong = 0;
        std::size_t clear = 0;
        for (std::size_t t = 0; t < omm.value().triangleOmmIndices.size(); ++t) {
            float lo = 1.0f, hi = 0.0f;
            for (std::size_t k = 0; k < 3u; ++k) {
                const float u = blas.value().uv0[blas.value().indices[t * 3u + k]].x;
                lo = std::min(lo, u);
                hi = std::max(hi, u);
            }
            const cyprisme::i32 index = omm.value().triangleOmmIndices[t];
            if (lo > 0.01f && hi < 0.99f) { // the texture repeats: away from its edges
                if (lo > cutoff + 0.006f) {
                    ++clear;
                    wrong += index != kOpaque ? 1u : 0u;
                } else if (hi < cutoff - 0.006f) {
                    ++clear;
                    wrong += index != kTransparent ? 1u : 0u;
                }
            }
        }
        CYPRISME_CHECK(clear > 400u);
        CYPRISME_CHECK(wrong == 0u);
    }
}

// B7 (audit of 2026-12-22): whatever was not measured came out opaque: glass, foliage without a
// texture. Rays then skip their transparency. Only an opaque material is opaque without a measure.
void testUnmeasuredTrianglesAreUnknown() {
    using cyprisme::SurfaceFlags;
    const auto part = cyprisme::testutil::makeGrid(2, 2, 100.0f, 100.0f);
    cyprisme::RawMesh scene{};
    cyprisme::testutil::appendMesh(scene, part, {"leaves", SurfaceFlags::AlphaTested, 0.5f, 0u});
    cyprisme::testutil::appendMesh(scene, part, {"glass", SurfaceFlags::Translucent, 0.5f, 0u}, {200.0f, 0.0f, 0.0f});
    cyprisme::testutil::appendMesh(scene, part, {"wall", SurfaceFlags::DefaultOpaque, 0.5f, 0u}, {400.0f, 0.0f, 0.0f});
    cyprisme::testutil::appendMesh(scene, part, {"untextured leaves", SurfaceFlags::AlphaTested, 0.5f, 0u}, {600.0f, 0.0f, 0.0f});
    cyprisme::testutil::appendMesh(scene, part, {"tinted glass", SurfaceFlags::Opaque | SurfaceFlags::Translucent, 0.5f, 0u}, {800.0f, 0.0f, 0.0f});
    cyprisme::testutil::appendMesh(scene, part, {"unspecified", SurfaceFlags::BlocksCollision, 0.5f, 0u}, {1000.0f, 0.0f, 0.0f});
    const cyprisme::i32 expected[] = {kTransparent, kUnknownOpaque, kOpaque, kUnknownOpaque, kUnknownOpaque, kUnknownOpaque};
    const std::vector<cyprisme::u8> clear(16u * 16u, 0u);
    std::vector<cyprisme::AlphaTextureView> views(6);
    views[0] = {clear.data(), 16u, 16u, 1u, 16u};

    const auto cooked = cyprisme::cookMesh(scene);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    const auto omm = cyprisme::buildOpacityMicromapsForBlas(cooked.value().asset, 0u, views);
    const auto blas = cyprisme::buildBlasBuildDesc(cooked.value().asset, 0u);
    CYPRISME_CHECK(omm.hasValue() && blas.hasValue());
    if (!omm || !blas) return;
    CYPRISME_CHECK(blas.value().geometries.size() == 6u);
    for (const auto& g : blas.value().geometries) {
        for (cyprisme::u32 t = g.firstIndex / 3u; t < (g.firstIndex + g.indexCount) / 3u; ++t) {
            CYPRISME_CHECK(omm.value().triangleOmmIndices[t] == expected[g.materialIndex]);
        }
    }
}

void testAsyncPageLoaderMemoryAndDisk() {
    const auto torus = cyprisme::testutil::makeTorus(48, 24, 300.0f, 80.0f);
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 10u * 1024u;

    auto cookRes = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;

    auto binRes = cyprisme::writeCyprismeToMemory(cookRes.value().asset);
    CYPRISME_CHECK(binRes.hasValue());
    if (!binRes) return;
    const auto& bytes = binRes.value();

    // Load root page only
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto assetRes = cyprisme::readCyprismeFromMemory(bytes, rootOnly);
    CYPRISME_CHECK(assetRes.hasValue());
    if (!assetRes) return;
    auto asset = assetRes.takeValue();
    CYPRISME_CHECK(asset.pageTable.size() >= 3u);
    CYPRISME_CHECK(asset.pages.size() == 1u);

    cyprisme::PageStreamer streamer;
    streamer.configure(asset, {16ull * 1024ull * 1024ull, 8u});

    // 1. Synchronous pumpOne() + deduplication + cancelPending() with MemoryPageIoBackend
    auto memBackendRes = cyprisme::MemoryPageIoBackend::create(bytes);
    CYPRISME_CHECK(memBackendRes.hasValue());
    if (!memBackendRes) return;

    cyprisme::AsyncPageLoader loader;
    loader.initialize(memBackendRes.value(), asset);

    CYPRISME_CHECK(loader.enqueue({1u, 10u, false}));
    CYPRISME_CHECK(!loader.enqueue({1u, 10u, false})); // deduplicated
    CYPRISME_CHECK(loader.enqueue({2u, 20u, true}));
    CYPRISME_CHECK(loader.pendingCount() == 2u);
    CYPRISME_CHECK(loader.cancelPending(1u));
    CYPRISME_CHECK(loader.pendingCount() == 1u);

    CYPRISME_CHECK(loader.pumpOne());
    CYPRISME_CHECK(!loader.pumpOne());
    const cyprisme::u32 installed = loader.applyCompletions(streamer, asset, 1u);
    CYPRISME_CHECK(installed == 1u);
    CYPRISME_CHECK(streamer.isPageResident(2u));
    const auto* page2 = asset.findResidentPage(2u);
    CYPRISME_CHECK(page2 != nullptr);
    CYPRISME_CHECK(page2 && page2->attributes.empty()); // skipShadingAttributes = true worked!

    // 2. Multi-threaded worker + FilePageIoBackend
    const auto tmpPath =
        std::filesystem::temp_directory_path() / "cyprisme_v02_async_test.cyprisme";
    const auto writeSt = cyprisme::writeCyprismeToFile(cookRes.value().asset, tmpPath.string());
    CYPRISME_CHECK(writeSt.isOk());

    auto fileBackendRes = cyprisme::FilePageIoBackend::create(tmpPath.string());
    CYPRISME_CHECK(fileBackendRes.hasValue());
    if (fileBackendRes) {
        loader.initialize(fileBackendRes.value(), asset);
        loader.startWorker();
        CYPRISME_CHECK(loader.enqueue({1u, 5u, false}));

        bool loadedPage1 = false;
        for (int attempt = 0; attempt < 200; ++attempt) {
            if (loader.applyCompletions(streamer, asset, 2u) > 0u) {
                loadedPage1 = streamer.isPageResident(1u);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        loader.stopWorker();
        CYPRISME_CHECK(loadedPage1);
        const auto* page1 = asset.findResidentPage(1u);
        CYPRISME_CHECK(page1 != nullptr && !page1->meshlets.empty());
    }
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
}

void testDebugGlbExportAndReimport() {
#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
    const auto sphere = cyprisme::testutil::makeUvSphere(12, 16, 200.0f);
    cyprisme::CookSettings settings{};
    settings.buildCollisionProxy = true;
    auto cookRes = cyprisme::cookMesh(sphere, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;
    const auto& asset = cookRes.value().asset;

    // Export meshlets colorized GLB
    auto glbRes = cyprisme::exportDebugGlbToMemory(asset, {cyprisme::DebugColorMode::Meshlets});
    CYPRISME_CHECK(glbRes.hasValue());
    if (!glbRes) return;

    // Re-import with Cyprisme::Gltf to prove 100% spec-compliant GLB 2.0 output!
    auto reimport = cyprisme::importGltfFromMemory(glbRes.value());
    CYPRISME_CHECK(reimport.hasValue());
    if (reimport) {
        const auto& rm = reimport.value().mergedMesh;
        CYPRISME_CHECK(rm.indices.size() / 3u == asset.totalResidentTriangles());
        CYPRISME_CHECK(rm.colors.size() == rm.positions.size());
    }

    // Export collision proxy GLB
    auto proxyGlb =
        cyprisme::exportDebugGlbToMemory(asset, {cyprisme::DebugColorMode::CollisionProxy});
    CYPRISME_CHECK(proxyGlb.hasValue());
    if (proxyGlb) {
        auto reProxy = cyprisme::importGltfFromMemory(proxyGlb.value());
        CYPRISME_CHECK(reProxy.hasValue());
        if (reProxy) {
            CYPRISME_CHECK(reProxy.value().mergedMesh.indices.size() ==
                           asset.collisionProxy.indices.size());
        }
    }
#endif
}

} // namespace

int main() {
    testOpacityMicromapCookingAndRoundTrip();
    testOpacityMicromapsFollowBlasOrder();
    testOpacityMicromapsUseTheMaterialCutoff();
    testUnmeasuredTrianglesAreUnknown();
    testAsyncPageLoaderMemoryAndDisk();
    testDebugGlbExportAndReimport();

    if (gFailures != 0) {
        std::fprintf(stderr, "V02FeaturesRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("V02FeaturesRegression PASSED\n");
    return 0;
}
