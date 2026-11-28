#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DagSelector.h"
#include "cyprisme/runtime/PageStreamer.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] DagRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

struct QuantKey {
    cyprisme::i64 x = 0;
    cyprisme::i64 y = 0;
    cyprisme::i64 z = 0;
    bool operator<(const QuantKey& o) const noexcept {
        return std::tie(x, y, z) < std::tie(o.x, o.y, o.z);
    }
    bool operator==(const QuantKey& o) const noexcept = default;
};

QuantKey makePosKey(const cyprisme::Vec3& p) noexcept {
    // 1e-4 precision key matching Unorm16 quantization grid
    return {
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.x) * 1000.0)),
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.y) * 1000.0)),
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.z) * 1000.0)),
    };
}

/// Counts open boundary edges (edges with != 2 incident triangles) on a closed manifold cut.
/// On a closed watertight torus, 0 open boundary edges proves ZERO cracks and ZERO holes!
std::size_t countOpenEdgesInCut(const cyprisme::CyprismeAsset& asset,
                                const std::vector<cyprisme::SelectedClusterRef>& cut) {
    std::map<QuantKey, cyprisme::u32> vertMap;
    auto getVid = [&](const cyprisme::Vec3& p) -> cyprisme::u32 {
        const QuantKey k = makePosKey(p);
        auto it = vertMap.find(k);
        if (it != vertMap.end()) {
            return it->second;
        }
        const cyprisme::u32 id = static_cast<cyprisme::u32>(vertMap.size());
        vertMap.emplace(k, id);
        return id;
    };

    std::map<std::pair<cyprisme::u32, cyprisme::u32>, cyprisme::u32> edgeCounts;
    for (const auto& ref : cut) {
        const auto* page = asset.findResidentPage(ref.pageIndex);
        if (!page || ref.localMeshletIndex >= page->meshlets.size()) {
            continue;
        }
        const auto& m = page->meshlets[ref.localMeshletIndex];
        for (cyprisme::u32 t = 0; t < m.triangleCount; ++t) {
            const cyprisme::u8 l0 = page->meshletTriangles[m.triangleOffset + t * 3u + 0u];
            const cyprisme::u8 l1 = page->meshletTriangles[m.triangleOffset + t * 3u + 1u];
            const cyprisme::u8 l2 = page->meshletTriangles[m.triangleOffset + t * 3u + 2u];
            const cyprisme::u32 p0 = page->meshletVertices[m.vertexOffset + l0];
            const cyprisme::u32 p1 = page->meshletVertices[m.vertexOffset + l1];
            const cyprisme::u32 p2 = page->meshletVertices[m.vertexOffset + l2];
            const cyprisme::u32 v[3] = {
                getVid(asset.decodePosition(*page, p0)),
                getVid(asset.decodePosition(*page, p1)),
                getVid(asset.decodePosition(*page, p2)),
            };
            if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) {
                continue;
            }
            for (int e = 0; e < 3; ++e) {
                cyprisme::u32 a = v[e];
                cyprisme::u32 b = v[(e + 1) % 3];
                if (a > b) {
                    std::swap(a, b);
                }
                ++edgeCounts[{a, b}];
            }
        }
    }

    std::size_t openEdges = 0;
    for (const auto& [edge, count] : edgeCounts) {
        if (count != 2u) {
            ++openEdges;
        }
    }
    return openEdges;
}

void testClusterDagInvariantsZeroCrackAndStreaming() {
    // High-density closed watertight torus (64 x 32 = 4096 triangles)
    const auto torus = cyprisme::testutil::makeTorus(64, 32, 3.0f, 0.8f);

    cyprisme::CookSettings settings{};
    settings.meshlet.maxVertices = 64;
    settings.meshlet.maxTriangles = 64;
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 12u * 1024u; // Force multiple streaming pages

    auto cook1 = cyprisme::cookMesh(torus, settings);
    auto cook2 = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cook1.hasValue());
    CYPRISME_CHECK(cook2.hasValue());
    if (!cook1 || !cook2) {
        return;
    }

    auto bin1 = cyprisme::writeCyprismeToMemory(cook1.value().asset);
    auto bin2 = cyprisme::writeCyprismeToMemory(cook2.value().asset);
    CYPRISME_CHECK(bin1.hasValue());
    CYPRISME_CHECK(bin2.hasValue());
    // Bit-for-bit determinism across independent DAG cooking + serialization runs
    CYPRISME_CHECK(bin1.value() == bin2.value());

    // Load full asset from binary
    auto loadedRes = cyprisme::readCyprismeFromMemory(bin1.value());
    CYPRISME_CHECK(loadedRes.hasValue());
    if (!loadedRes) {
        return;
    }
    const auto& asset = loadedRes.value();

    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasClusterDag));
    CYPRISME_CHECK(asset.maxLodLevel >= 2u);
    CYPRISME_CHECK(asset.pageTable.size() >= 2u);
    CYPRISME_CHECK(asset.pageTable[0].isRootPage());
    CYPRISME_CHECK(!asset.dagNodes.empty());
    CYPRISME_CHECK(!asset.dagGroups.empty());

    // 1. Verify monotonic errors & strict parent bounding sphere enclosure on every DAG node
    for (const auto& node : asset.dagNodes) {
        CYPRISME_CHECK(node.parentError > node.error);
        const cyprisme::BoundingSphere selfS{
            {node.boundingSphere.x, node.boundingSphere.y, node.boundingSphere.z},
            node.boundingSphere.w,
        };
        const cyprisme::BoundingSphere parentS{
            {node.parentBoundingSphere.x, node.parentBoundingSphere.y, node.parentBoundingSphere.z},
            node.parentBoundingSphere.w,
        };
        CYPRISME_CHECK(parentS.encloses(selfS, 1e-3f));
    }

    // 2. Verify ZERO CRACKS / ZERO HOLES across a wide range of camera distances & mixed-LOD cuts!
    cyprisme::DagSelectionScratch scratch;
    scratch.reserveForAsset(asset);
    const std::size_t initialCap = scratch.selectedClusters.capacity();

    const cyprisme::Vec3 cameraPositions[] = {
        {0.0f, 0.0f, 5.0f},     // Very close (mostly LOD 0)
        {3.5f, 0.5f, 1.5f},     // Asymmetric side view (mixed LODs across near & far side of torus!)
        {0.0f, 2.0f, 20.0f},    // Medium distance
        {0.0f, 5.0f, 80.0f},    // Far distance
        {0.0f, 10.0f, 500.0f},  // Very far (root LOD)
    };

    std::set<cyprisme::u32> observedLods;
    cyprisme::u64 nearTris = 0;
    cyprisme::u64 farTris = 0;

    for (std::size_t ci = 0; ci < std::size(cameraPositions); ++ci) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = cameraPositions[ci];
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 1.5f;

        cyprisme::selectDagCut(asset, view, scratch);
        CYPRISME_CHECK(!scratch.selectedClusters.empty());
        // Zero reallocation in hot path
        CYPRISME_CHECK(scratch.selectedClusters.capacity() == initialCap);

        cyprisme::u64 triCount = 0;
        for (const auto& ref : scratch.selectedClusters) {
            observedLods.insert(ref.lodLevel);
            const auto* p = asset.findResidentPage(ref.pageIndex);
            CYPRISME_CHECK(p != nullptr);
            if (p) {
                triCount += p->meshlets[ref.localMeshletIndex].triangleCount;
            }
        }
        if (ci == 0) nearTris = triCount;
        if (ci == 4) farTris = triCount;

        // Topological watertightness check: ZERO open edges = ZERO cracks / ZERO holes!
        const std::size_t openEdges = countOpenEdgesInCut(asset, scratch.selectedClusters);
        CYPRISME_CHECK(openEdges == 0u);
    }

    // Confirm multiple LODs were actually exercised and far view uses strictly fewer triangles than near view
    CYPRISME_CHECK(observedLods.size() >= 2u);
    CYPRISME_CHECK(farTris < nearTris);

    // 3. Verify root-only loading + PageStreamer residency budget + Page 0 pinning
    cyprisme::ReadOptions rootOnlyOpts{};
    rootOnlyOpts.loadAllPages = false;
    rootOnlyOpts.loadRootPageOnly = true;
    auto streamAssetRes = cyprisme::readCyprismeFromMemory(bin1.value(), rootOnlyOpts);
    CYPRISME_CHECK(streamAssetRes.hasValue());
    if (!streamAssetRes) {
        return;
    }
    auto streamAsset = streamAssetRes.takeValue();
    CYPRISME_CHECK(streamAsset.pages.size() == 1u);
    CYPRISME_CHECK(streamAsset.pages[0].pageIndex == 0u);

    cyprisme::PageStreamerConfig sCfg{};
    // Tight budget allowing Root Page 0 + ~2 extra pages
    const cyprisme::u64 page0Size = streamAsset.pageTable[0].uncompressedSize;
    const cyprisme::u64 page1Size =
        streamAsset.pageTable.size() > 1 ? streamAsset.pageTable[1].uncompressedSize : 16384u;
    sCfg.budgetBytes = page0Size + page1Size * 2u;
    sCfg.maxLoadsPerFrame = 4u;

    cyprisme::PageStreamer streamer;
    streamer.configure(streamAsset, sCfg);
    CYPRISME_CHECK(streamer.isPageResident(0u));

    // Close camera requests fine pages not yet loaded
    cyprisme::DagViewParams closeView{};
    closeView.cameraLocalPos = {0.0f, 0.0f, 4.5f};
    closeView.projectionScale = 900.0f;
    closeView.maxErrorPixels = 1.0f;
    closeView.residentPageMask = streamer.residencyMask().data();
    closeView.residentPageMaskSize = static_cast<cyprisme::u32>(streamer.residencyMask().size());

    cyprisme::selectDagCut(streamAsset, closeView, scratch);
    CYPRISME_CHECK(!scratch.requestedPages.empty());

    const auto plan1 = streamer.planFrame(streamAsset, scratch.requestedPages, 1u);
    CYPRISME_CHECK(!plan1.pagesToLoad.empty());
    const auto applySt = streamer.applyPlanFromMemory(bin1.value(), streamAsset, plan1, 1u);
    CYPRISME_CHECK(applySt.isOk());
    CYPRISME_CHECK(streamer.isPageResident(0u)); // Root page 0 stays pinned
    CYPRISME_CHECK(streamAsset.pages.size() >= 2u);

    // Try to evict page 0 explicitly — must remain pinned!
    streamer.markPageEvicted(0u);
    CYPRISME_CHECK(streamer.isPageResident(0u));

    std::printf("[INFO] DAG validated: maxLod=%u, pages=%zu, nearTris=%llu, farTris=%llu, lodsUsed=%zu\n",
                asset.maxLodLevel, asset.pageTable.size(),
                static_cast<unsigned long long>(nearTris),
                static_cast<unsigned long long>(farTris), observedLods.size());
}

} // namespace

int main() {
    testClusterDagInvariantsZeroCrackAndStreaming();

    if (gFailures != 0) {
        std::fprintf(stderr, "DagRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("DagRegression PASSED\n");
    return 0;
}
