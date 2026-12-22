#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/AsyncPageLoader.h"
#include "cyprisme/runtime/DagSelector.h"
#include "cyprisme/runtime/PageStreamer.h"
#include "cyprisme/runtime/Reader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace {

/// `outer` contains `inner`, with a tolerance (cm) for the rounding of the radii.
bool encloses(const cyskalyr::Sphere& outer, const cyskalyr::Sphere& inner, float eps) {
    return cyskalyr::length(inner.center - outer.center) + inner.radius <= outer.radius + eps;
}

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

QuantKey makePosKey(const cyskalyr::Vec3& p) noexcept {
    // 1e-4 precision key matching Unorm16 quantization grid
    return {
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.x) * 1000.0)),
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.y) * 1000.0)),
        static_cast<cyprisme::i64>(std::llround(static_cast<double>(p.z) * 1000.0)),
    };
}

/// Counts open boundary edges (edges with != 2 incident triangles) on a closed manifold cut.
/// On a closed watertight torus, 0 open boundary edges proves ZERO cracks and ZERO holes!
/// `allowPinches`: count the edges with an odd number of triangles only. A hole or a crack always
/// has such edges; the coarsest levels of a dense mesh (a hundred triangles) can also fold two sheets
/// onto one edge, which then has four triangles and is not open.
std::size_t countOpenEdgesInCut(const cyprisme::CyprismeAsset& asset,
                                const std::vector<cyprisme::SelectedClusterRef>& cut,
                                bool allowPinches = false) {
    std::map<QuantKey, cyprisme::u32> vertMap;
    auto getVid = [&](const cyskalyr::Vec3& p) -> cyprisme::u32 {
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
        if (allowPinches ? (count & 1u) != 0u : count != 2u) {
            ++openEdges;
        }
    }
    return openEdges;
}

void testClusterDagInvariantsZeroCrackAndStreaming() {
    // High-density closed watertight torus (64 x 32 = 4096 triangles)
    const auto torus = cyprisme::testutil::makeTorus(64, 32, 300.0f, 80.0f);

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
        const cyskalyr::Sphere selfS{
            {node.boundingSphere.x, node.boundingSphere.y, node.boundingSphere.z},
            node.boundingSphere.w,
        };
        const cyskalyr::Sphere parentS{
            {node.parentBoundingSphere.x, node.parentBoundingSphere.y, node.parentBoundingSphere.z},
            node.parentBoundingSphere.w,
        };
        CYPRISME_CHECK(encloses(parentS, selfS, 0.1f));
    }

    // 2. Verify ZERO CRACKS / ZERO HOLES across a wide range of camera distances & mixed-LOD cuts!
    cyprisme::DagSelectionScratch scratch;
    scratch.reserveForAsset(asset);
    const std::size_t initialCap = scratch.selectedClusters.capacity();

    const cyskalyr::Vec3 cameraPositions[] = {
        // Cyngine frame, cm: the torus lies in the XY plane (Z up).
        {0.0f, 500.0f, 0.0f},       // Very close (mostly LOD 0)
        {350.0f, 150.0f, 50.0f},    // Asymmetric side view (mixed LODs across near & far side of torus!)
        {0.0f, 2000.0f, 200.0f},    // Medium distance
        {0.0f, 8000.0f, 500.0f},    // Far distance
        {0.0f, 50000.0f, 1000.0f},  // Very far (root LOD)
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
    closeView.cameraLocalPos = {0.0f, 450.0f, 0.0f};
    closeView.projectionScale = 900.0f;
    closeView.maxErrorPixels = 1.0f;
    closeView.residentPageMask = streamer.residencyMask().data();
    closeView.residentPageMaskSize = static_cast<cyprisme::u32>(streamer.residencyMask().size());

    cyprisme::selectDagCut(streamAsset, closeView, scratch);
    CYPRISME_CHECK(!scratch.requestedPages.empty());

    const auto plan1 = streamer.planFrame(streamAsset, scratch.requestedPages, scratch.usedPages, 1u);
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

/// Area (cm^2) of the triangles a cut draws, the pages of `mask` alone being in memory.
double drawnArea(const cyprisme::CyprismeAsset& asset, const std::vector<cyprisme::SelectedClusterRef>& cut,
                 const std::vector<cyprisme::u8>& mask) {
    double area = 0.0;
    for (const auto& ref : cut) {
        const auto* page = asset.findResidentPage(ref.pageIndex);
        CYPRISME_CHECK(page != nullptr && mask[ref.pageIndex] != 0u);
        if (page == nullptr || mask[ref.pageIndex] == 0u) {
            continue;
        }
        const auto& m = page->meshlets[ref.localMeshletIndex];
        for (cyprisme::u32 t = 0; t < m.triangleCount; ++t) {
            cyskalyr::DVec3 p[3];
            for (cyprisme::u32 k = 0; k < 3u; ++k) {
                const cyprisme::u8 l = page->meshletTriangles[m.triangleOffset + t * 3u + k];
                p[k] = cyskalyr::DVec3{asset.decodePosition(*page, page->meshletVertices[m.vertexOffset + l])};
            }
            area += 0.5 * cyskalyr::length(cyskalyr::cross(p[1] - p[0], p[2] - p[0]));
        }
    }
    return area;
}

// B2 (audit of 2026-12-22): while a page was missing, nothing was drawn in its place. Whatever is in
// memory, the root page at least, the whole surface is drawn, without a crack, and what it lacks for
// the view is requested, until the cut is that of the asset entirely loaded.
void testMissingPagesLeaveNoHole() {
    const auto torus = cyprisme::testutil::makeTorus(160, 80, 300.0f, 80.0f);
    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm21;
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 16u * 1024u;
    auto cooked = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    // Read back from a file: with a content hash, the selection keeps the openable groups between calls.
    auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(bytes.hasValue());
    auto loaded = cyprisme::readCyprismeFromMemory(bytes.value());
    CYPRISME_CHECK(loaded.hasValue());
    if (!loaded) {
        return;
    }
    const auto& asset = loaded.value();
    CYPRISME_CHECK(asset.contentHash64 != 0u);
    cyprisme::CyprismeAsset noTraversal = asset; // a file without the optional DagTraversal section
    noTraversal.dagTraversal = {};
    const std::size_t pageCount = asset.pageTable.size();
    CYPRISME_CHECK(pageCount > 8u);

    cyprisme::DagSelectionScratch scratch;
    cyprisme::DagSelectionScratch full;
    scratch.reserveForAsset(asset);
    const std::vector<cyprisme::u8> all(pageCount, 1u);

    cyprisme::u32 random = 0x2026u;
    const auto next = [&random] { return random = random * 1664525u + 1013904223u, random >> 16; };
    for (const float distance : {100000.0f, 8000.0f, 2000.0f, 600.0f, 400.0f}) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = {0.0f, distance, 0.2f * distance};
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 1.0f;
        cyprisme::selectDagCut(asset, view, full);
        const double whole = drawnArea(asset, full.selectedClusters, all);

        // Pages in memory: the root page alone, then random sets.
        for (cyprisme::u32 trial = 0; trial < 8u; ++trial) {
            std::vector<cyprisme::u8> mask(pageCount, 0u);
            mask[0] = 1u;
            for (std::size_t p = 1; p < pageCount && trial != 0u; ++p) {
                mask[p] = next() % 8u < trial ? 1u : 0u;
            }
            view.residentPageMask = mask.data();
            view.residentPageMaskSize = static_cast<cyprisme::u32>(mask.size());
            for (int path = 0; path < 3; ++path) { // top-down, flat, flat without DagTraversal
                view.forceFlatTraversal = path == 1;
                cyprisme::selectDagCut(path == 2 ? noTraversal : asset, view, scratch);
                CYPRISME_CHECK(drawnArea(asset, scratch.selectedClusters, mask) > 0.85 * whole);
                CYPRISME_CHECK(countOpenEdgesInCut(asset, scratch.selectedClusters, true) == 0u);
            }
        }

        // Every needed page is in one of the two lists, once.
        {
            const std::vector<cyprisme::u8> none(pageCount, 0u);
            view.residentPageMask = none.data();
            view.residentPageMaskSize = static_cast<cyprisme::u32>(pageCount);
            cyprisme::selectDagCut(asset, view, scratch);
            CYPRISME_CHECK(scratch.usedPages.empty());
            std::vector<cyprisme::u32> needed = scratch.requestedPages;
            std::vector<cyprisme::u8> mask(pageCount, 1u);
            for (std::size_t p = 1; p < pageCount; p += 2) {
                mask[p] = 0u;
            }
            view.residentPageMask = mask.data();
            cyprisme::selectDagCut(asset, view, scratch);
            std::vector<cyprisme::u32> both = scratch.requestedPages;
            both.insert(both.end(), scratch.usedPages.begin(), scratch.usedPages.end());
            CYPRISME_CHECK(std::all_of(scratch.usedPages.begin(), scratch.usedPages.end(),
                                       [&](cyprisme::u32 p) { return mask[p] != 0u; }));
            CYPRISME_CHECK(std::none_of(scratch.requestedPages.begin(), scratch.requestedPages.end(),
                                        [&](cyprisme::u32 p) { return mask[p] != 0u; }));
            std::sort(needed.begin(), needed.end());
            std::sort(both.begin(), both.end());
            CYPRISME_CHECK(both == needed);
        }

        // Loading one requested page at a time: never a hole, and the cut ends as the full one.
        std::vector<cyprisme::u8> mask(pageCount, 0u);
        mask[0] = 1u;
        view.forceFlatTraversal = false;
        view.residentPageMask = mask.data();
        view.residentPageMaskSize = static_cast<cyprisme::u32>(mask.size());
        std::size_t steps = 0;
        for (; steps <= pageCount; ++steps) {
            cyprisme::selectDagCut(asset, view, scratch);
            CYPRISME_CHECK(countOpenEdgesInCut(asset, scratch.selectedClusters, true) == 0u);
            CYPRISME_CHECK(drawnArea(asset, scratch.selectedClusters, mask) > 0.85 * whole);
            if (scratch.requestedPages.empty()) {
                break;
            }
            CYPRISME_CHECK(mask[scratch.requestedPages.front()] == 0u);
            mask[scratch.requestedPages.front()] = 1u;
        }
        CYPRISME_CHECK(steps <= pageCount);
        std::vector<cyprisme::u32> a, b;
        for (const auto& r : scratch.selectedClusters) a.push_back(r.dagNodeIndex);
        for (const auto& r : full.selectedClusters) b.push_back(r.dagNodeIndex);
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        CYPRISME_CHECK(a == b);
    }

    // Without the root page there is nothing to draw, but it is asked for.
    std::vector<cyprisme::u8> none(pageCount, 0u);
    cyprisme::DagViewParams far{};
    far.cameraLocalPos = {0.0f, 1.0e8f, 0.0f}; // far enough for the coarsest cluster
    far.residentPageMask = none.data();
    far.residentPageMaskSize = static_cast<cyprisme::u32>(none.size());
    cyprisme::selectDagCut(asset, far, scratch);
    CYPRISME_CHECK(scratch.selectedClusters.empty());
    CYPRISME_CHECK(scratch.requestedPages.size() == 1u && scratch.requestedPages[0] == 0u);
}

// B3 (audit of 2026-12-22): the streamer only knew the pages that were missing, so a page drawn at
// every frame looked old and was evicted first. A page the view uses is never evicted, and a budget
// a little above the need is enough to stay at full quality.
void testStreamerKeepsVisiblePages() {
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 12u * 1024u;
    auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeGrid(128, 128, 20000.0f, 20000.0f), settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(bytes.hasValue());
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto read = cyprisme::readCyprismeFromMemory(bytes.value(), rootOnly);
    CYPRISME_CHECK(read.hasValue());
    if (!read) {
        return;
    }
    cyprisme::CyprismeAsset& asset = read.value();
    const std::size_t pageCount = asset.pageTable.size();

    constexpr cyprisme::u32 kFrames = 120u;
    const auto viewAt = [](cyprisme::u32 frame) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = {-9000.0f + 150.0f * static_cast<float>(frame), 0.0f, 300.0f};
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 16.0f; // coarse, so that a small mesh does not need all of its pages
        return view;
    };
    // The pages each frame needs: those requested when none is in memory.
    cyprisme::DagSelectionScratch scratch;
    scratch.reserveForAsset(asset);
    std::vector<std::vector<cyprisme::u8>> needed(kFrames, std::vector<cyprisme::u8>(pageCount, 0u));
    const std::vector<cyprisme::u8> none(pageCount, 0u);
    cyprisme::u64 worstNeed = 0;
    for (cyprisme::u32 f = 0; f < kFrames; ++f) {
        cyprisme::DagViewParams view = viewAt(f);
        view.residentPageMask = none.data();
        view.residentPageMaskSize = static_cast<cyprisme::u32>(pageCount);
        cyprisme::selectDagCut(asset, view, scratch);
        cyprisme::u64 need = 0;
        for (const cyprisme::u32 p : scratch.requestedPages) {
            needed[f][p] = 1u;
            need += asset.pageTable[p].uncompressedSize;
        }
        worstNeed = std::max(worstNeed, need);
    }
    cyprisme::u64 total = 0;
    for (const auto& desc : asset.pageTable) {
        total += desc.uncompressedSize;
    }

    cyprisme::PageStreamerConfig config{};
    config.budgetBytes = worstNeed + worstNeed / 10u;
    config.maxLoadsPerFrame = 1000u;
    CYPRISME_CHECK(config.budgetBytes < total); // else nothing has to leave
    cyprisme::PageStreamer streamer;
    streamer.configure(asset, config);
    std::size_t evictions = 0;
    std::size_t visibleEvictions = 0;
    std::size_t degradedFrames = 0;
    for (cyprisme::u32 f = 0; f < kFrames; ++f) {
        cyprisme::DagViewParams view = viewAt(f);
        view.residentPageMask = streamer.residencyMask().data();
        view.residentPageMaskSize = static_cast<cyprisme::u32>(pageCount);
        cyprisme::selectDagCut(asset, view, scratch);
        const auto plan = streamer.planFrame(asset, scratch.requestedPages, scratch.usedPages, f + 1u);
        for (const cyprisme::u32 p : plan.pagesToEvict) {
            ++evictions;
            visibleEvictions += needed[f][p];
        }
        CYPRISME_CHECK(streamer.applyPlanFromMemory(bytes.value(), asset, plan, f + 1u).isOk());
        CYPRISME_CHECK(streamer.residentBytes() <= config.budgetBytes);
        bool complete = true;
        for (std::size_t p = 0; p < pageCount; ++p) {
            complete = complete && (needed[f][p] == 0u || streamer.isPageResident(static_cast<cyprisme::u32>(p)));
        }
        degradedFrames += complete ? 0u : 1u;
    }
    std::printf("[INFO] Streaming: %zu pages, budget %llu of %llu bytes, %zu evictions, %zu visible, %zu/%u degraded frames\n",
                pageCount, static_cast<unsigned long long>(config.budgetBytes),
                static_cast<unsigned long long>(total), evictions, visibleEvictions, degradedFrames, kFrames);
    CYPRISME_CHECK(evictions > 0u);
    CYPRISME_CHECK(visibleEvictions == 0u);
    CYPRISME_CHECK(degradedFrames == 0u);
}

/// A flat square of 200 m whose DAG is streamed from memory, one frame after the other.
struct StreamedGrid {
    std::vector<cyprisme::u8> bytes;
    cyprisme::CyprismeAsset asset;
    cyprisme::PageStreamer streamer;
    cyprisme::DagSelectionScratch scratch;
    cyprisme::u64 frame = 0;

    StreamedGrid() {
        cyprisme::CookSettings settings{};
        settings.buildClusterDag = true;
        settings.targetPageSizeBytes = 12u * 1024u;
        auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeGrid(128, 128, 20000.0f, 20000.0f), settings);
        CYPRISME_CHECK(cooked.hasValue());
        auto written = cyprisme::writeCyprismeToMemory(cooked.value().asset);
        CYPRISME_CHECK(written.hasValue());
        bytes = written.takeValue();
        cyprisme::ReadOptions rootOnly{};
        rootOnly.loadAllPages = false;
        rootOnly.loadRootPageOnly = true;
        auto read = cyprisme::readCyprismeFromMemory(bytes, rootOnly);
        CYPRISME_CHECK(read.hasValue());
        asset = read.takeValue();
    }
    void select(cyprisme::DagViewParams view) {
        view.residentPageMask = streamer.residencyMask().data();
        view.residentPageMaskSize = static_cast<cyprisme::u32>(streamer.residencyMask().size());
        cyprisme::selectDagCut(asset, view, scratch);
    }
    /// The largest projected error on screen, in pixels: what is drawn against what is wanted.
    [[nodiscard]] float visibleError(const cyprisme::DagViewParams& view) const {
        float worst = 0.0f;
        for (const auto& c : scratch.selectedClusters) {
            const auto& node = asset.dagNodes[c.dagNodeIndex];
            const auto& s = node.boundingSphere;
            worst = std::max(worst, cyprisme::computeProjectedErrorPixels({{s.x, s.y, s.z}, s.w}, node.error, view));
        }
        return worst;
    }
    /// For each page the view needs, the error that stays on screen without it; 0 for the others.
    [[nodiscard]] std::vector<float> errorWithoutPages(const cyprisme::DagViewParams& view) const {
        std::vector<float> out(asset.pageTable.size(), 0.0f);
        for (const auto& node : asset.dagNodes) {
            const auto& s = node.parentBoundingSphere;
            const float error = node.groupIndex >= asset.dagGroups.size()
                                    ? std::numeric_limits<float>::max()
                                    : cyprisme::computeProjectedErrorPixels({{s.x, s.y, s.z}, s.w}, node.parentError, view);
            if (error > view.maxErrorPixels) {
                out[node.pageIndex] = std::max(out[node.pageIndex], error);
            }
        }
        return out;
    }
};

// A1 (audit of 2026-12-22): the missing pages come in the order of the error they leave on screen, from
// both traversals; with one page a frame, the picture gets better at every step.
void testLargestVisibleErrorIsLoadedFirst() {
    for (const bool flat : {false, true}) {
        StreamedGrid grid;
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = {-9000.0f, 2000.0f, 300.0f};
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 8.0f;
        view.forceFlatTraversal = flat;
        grid.streamer.configure(grid.asset, {1ull << 40u, 1u});
        const std::vector<float> without = grid.errorWithoutPages(view);
        float shown = std::numeric_limits<float>::max();
        std::size_t loads = 0;
        std::size_t outOfOrder = 0;
        for (;;) {
            grid.select(view);
            const float now = grid.visibleError(view);
            CYPRISME_CHECK(now <= shown);
            shown = now;
            for (std::size_t i = 1; i < grid.scratch.requestedPages.size(); ++i) {
                outOfOrder += without[grid.scratch.requestedPages[i - 1u]] < without[grid.scratch.requestedPages[i]] ? 1u : 0u;
            }
            const auto plan =
                grid.streamer.planFrame(grid.asset, grid.scratch.requestedPages, grid.scratch.usedPages, ++grid.frame);
            if (plan.pagesToLoad.empty()) {
                break;
            }
            CYPRISME_CHECK(plan.pagesToLoad.size() == 1u && plan.pagesToEvict.empty());
            for (std::size_t p = 0; p < without.size(); ++p) {
                outOfOrder += !grid.streamer.isPageResident(static_cast<cyprisme::u32>(p)) &&
                                      without[p] > without[plan.pagesToLoad[0]]
                                  ? 1u
                                  : 0u;
            }
            CYPRISME_CHECK(grid.streamer.applyPlanFromMemory(grid.bytes, grid.asset, plan, grid.frame).isOk());
            ++loads;
        }
        CYPRISME_CHECK(loads > 10u);
        CYPRISME_CHECK(shown <= view.maxErrorPixels);
        CYPRISME_CHECK(outOfOrder == 0u);
    }
}

// A1: a view that needs twice the budget. The memory goes to the largest errors on screen wherever the
// camera went before, and pages stop moving when the camera does.
void testShortBudgetGoesToTheVisibleError() {
    StreamedGrid grid;
    const auto viewAt = [](float x) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = {x, 0.0f, 300.0f};
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 8.0f;
        return view;
    };
    const auto pageBytes = [&](cyprisme::u32 p) { return grid.asset.pageTable[p].uncompressedSize; };
    const std::vector<float> atStart = grid.errorWithoutPages(viewAt(-9000.0f));
    cyprisme::u64 need = 0;
    for (std::size_t p = 0; p < atStart.size(); ++p) {
        need += atStart[p] > 0.0f ? pageBytes(static_cast<cyprisme::u32>(p)) : 0u;
    }
    cyprisme::PageStreamerConfig config{};
    config.budgetBytes = need / 2u;
    config.maxLoadsPerFrame = 8u;
    grid.streamer.configure(grid.asset, config);

    const auto step = [&](const cyprisme::DagViewParams& view) {
        grid.select(view);
        const auto plan = grid.streamer.planFrame(grid.asset, grid.scratch.requestedPages, grid.scratch.usedPages,
                                                  ++grid.frame, grid.scratch.pagePriorities);
        CYPRISME_CHECK(plan.loadPriorities.size() == plan.pagesToLoad.size());
        CYPRISME_CHECK(std::is_sorted(plan.loadPriorities.rbegin(), plan.loadPriorities.rend()));
        CYPRISME_CHECK(grid.streamer.applyPlanFromMemory(grid.bytes, grid.asset, plan, grid.frame).isOk());
        CYPRISME_CHECK(grid.streamer.residentBytes() <= config.budgetBytes);
        return plan.pagesToLoad.size() + plan.pagesToEvict.size();
    };
    // Across the square, a stop at each end.
    for (int i = 0; i <= 120; ++i) {
        (void)step(viewAt(-9000.0f + 150.0f * static_cast<float>(i)));
    }
    const cyprisme::DagViewParams last = viewAt(9000.0f);
    std::size_t moves = 1;
    for (int i = 0; i < 60; ++i) {
        moves = step(last);
    }
    CYPRISME_CHECK(moves == 0u); // settled: no page takes the place of another for ever

    // No missing page is worth clearly more than one that is kept.
    grid.select(last);
    const std::vector<float> without = grid.errorWithoutPages(last);
    float bestMissing = 0.0f;
    float worstKept = std::numeric_limits<float>::max();
    std::size_t missing = 0;
    for (std::size_t p = 1; p < without.size(); ++p) {
        if (grid.streamer.isPageResident(static_cast<cyprisme::u32>(p))) {
            worstKept = std::min(worstKept, without[p]);
        } else if (without[p] > 0.0f) {
            bestMissing = std::max(bestMissing, without[p]);
            ++missing;
        }
    }
    std::printf("[INFO] Short budget: %zu pages missing, error %.1f px, missing at most %.1f px, kept at least %.1f px\n",
                missing, static_cast<double>(grid.visibleError(last)), static_cast<double>(bestMissing),
                static_cast<double>(worstKept));
    CYPRISME_CHECK(missing > 0u);
    CYPRISME_CHECK(bestMissing <= worstKept * cyprisme::PageStreamer::kSwapMargin * 1.001f);

    // Starting there with nothing in memory does not give a better picture.
    StreamedGrid fresh;
    fresh.streamer.configure(fresh.asset, config);
    for (int i = 0; i < 60; ++i) {
        fresh.select(last);
        const auto plan = fresh.streamer.planFrame(fresh.asset, fresh.scratch.requestedPages, fresh.scratch.usedPages,
                                                   ++fresh.frame, fresh.scratch.pagePriorities);
        CYPRISME_CHECK(fresh.streamer.applyPlanFromMemory(fresh.bytes, fresh.asset, plan, fresh.frame).isOk());
    }
    fresh.select(last);
    std::printf("[INFO] Short budget: %.1f px from an empty memory\n", static_cast<double>(fresh.visibleError(last)));
    CYPRISME_CHECK(grid.visibleError(last) <= fresh.visibleError(last) * cyprisme::PageStreamer::kSwapMargin * 1.001f);
}

/// The bytes of a file in memory, of which some pages cannot be read.
class FailingBackend final : public cyprisme::IPageIoBackend {
public:
    FailingBackend(const StreamedGrid& grid, cyprisme::u32 failingPage) : bytes_(grid.bytes) {
        const auto head = cyprisme::inspectCyprismeHeader(grid.bytes);
        for (const auto& s : head.value().sections) {
            base_ = s.type == cyprisme::SectionType::StreamingPagesBlob ? s.offset : base_;
        }
        failingOffset_ = base_ + grid.asset.pageTable[failingPage].blobOffset;
    }
    [[nodiscard]] cyprisme::Status readRange(cyprisme::u64 offset, std::size_t size,
                                             cyprisme::MutableByteSpan out) const override {
        if (broken && offset == failingOffset_) {
            ++failures;
            return cyprisme::Status::error(cyprisme::StatusCode::IoError, "The disk was removed");
        }
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), size, out.begin());
        return cyprisme::Status::ok();
    }
    [[nodiscard]] cyprisme::u64 pagesBlobBaseOffset() const noexcept override { return base_; }

    bool broken = true;
    mutable std::size_t failures = 0;

private:
    std::vector<cyprisme::u8> bytes_;
    cyprisme::u64 base_ = 0;
    cyprisme::u64 failingOffset_ = 0;
};

// B13 (audit of 2026-12-22): a page that cannot be read was asked for again at every frame, for ever,
// and nobody was told.
void testUnreadablePageIsNotRetriedForEver() {
    cyprisme::DagViewParams view{};
    view.cameraLocalPos = {-9000.0f, 2000.0f, 300.0f};
    view.projectionScale = 900.0f;
    view.maxErrorPixels = 8.0f;

    // From a file.
    StreamedGrid grid;
    grid.streamer.configure(grid.asset, {1ull << 40u, 8u});
    grid.select(view);
    const cyprisme::u32 failing = grid.scratch.requestedPages[1];
    const auto backend = std::make_shared<FailingBackend>(grid, failing);
    cyprisme::AsyncPageLoader loader;
    loader.initialize(backend, grid.asset);
    const auto run = [&](cyprisme::u32 frames) {
        for (cyprisme::u32 i = 0; i < frames; ++i) {
            grid.select(view);
            const auto plan = grid.streamer.planFrame(grid.asset, grid.scratch.requestedPages, grid.scratch.usedPages,
                                                      ++grid.frame, grid.scratch.pagePriorities);
            for (const cyprisme::u32 p : plan.pagesToLoad) {
                (void)loader.enqueue({p, 0u, false});
            }
            while (loader.pumpOne()) {
            }
            (void)loader.applyCompletions(grid.streamer, grid.asset, grid.frame);
        }
    };
    run(600u);
    std::printf("[INFO] Unreadable page: read %zu times in 600 frames\n", backend->failures);
    CYPRISME_CHECK(backend->failures >= 2u && backend->failures <= 8u);
    CYPRISME_CHECK(!grid.streamer.isPageResident(failing));
    CYPRISME_CHECK(grid.streamer.failedPages().size() == 1u);
    for (const auto& failure : grid.streamer.failedPages()) {
        CYPRISME_CHECK(failure.pageIndex == failing && failure.attempts == backend->failures);
        CYPRISME_CHECK(failure.status.code == cyprisme::StatusCode::IoError && !failure.status.message.empty());
    }
    grid.select(view); // the rest is there, and the surface is whole
    CYPRISME_CHECK(!grid.scratch.selectedClusters.empty() && grid.scratch.requestedPages.size() == 1u);
    backend->broken = false; // the disk is back
    run(1000u);
    grid.select(view);
    CYPRISME_CHECK(grid.streamer.isPageResident(failing) && grid.scratch.requestedPages.empty());
    CYPRISME_CHECK(grid.streamer.failedPages().empty());

    // From memory: the pages after the damaged one are loaded all the same.
    StreamedGrid damaged;
    damaged.streamer.configure(damaged.asset, {1ull << 40u, 8u});
    damaged.select(view);
    const auto plan = damaged.streamer.planFrame(damaged.asset, damaged.scratch.requestedPages, damaged.scratch.usedPages,
                                                 ++damaged.frame, damaged.scratch.pagePriorities);
    CYPRISME_CHECK(plan.pagesToLoad.size() == 8u);
    const auto& desc = damaged.asset.pageTable[plan.pagesToLoad[0]];
    const cyprisme::u64 blob = FailingBackend(damaged, 0u).pagesBlobBaseOffset();
    damaged.bytes[static_cast<std::size_t>(blob + desc.blobOffset) + desc.compressedSize / 2u] ^= 0x40u;
    const auto status = damaged.streamer.applyPlanFromMemory(damaged.bytes, damaged.asset, plan, damaged.frame);
    CYPRISME_CHECK(status.code == cyprisme::StatusCode::ChecksumMismatch);
    CYPRISME_CHECK(damaged.asset.pages.size() == 1u + 7u);
    CYPRISME_CHECK(damaged.streamer.failedPages().size() == 1u &&
                   damaged.streamer.failedPages()[0].pageIndex == plan.pagesToLoad[0]);
}

// B16 (audit of 2026-12-22): the pages being read did not count, so a slow disk and a fast camera went
// past the budget together.
void testPagesBeingReadCountInTheBudget() {
    const auto viewAt = [](float x) {
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = {x, 0.0f, 300.0f};
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 8.0f;
        return view;
    };
    StreamedGrid grid;
    cyprisme::PageStreamerConfig config{};
    config.budgetBytes = 600u * 1024u;
    config.maxLoadsPerFrame = 8u;
    grid.streamer.configure(grid.asset, config);
    const auto backend = cyprisme::MemoryPageIoBackend::create(grid.bytes);
    CYPRISME_CHECK(backend.hasValue());
    cyprisme::AsyncPageLoader loader;
    loader.initialize(backend.value(), grid.asset);

    cyprisme::u64 highest = 0;
    std::size_t loads = 0;
    std::size_t cancelled = 0;
    const auto step = [&](const cyprisme::DagViewParams& view, bool diskWorks) {
        grid.select(view);
        const auto plan = grid.streamer.planFrame(grid.asset, grid.scratch.requestedPages, grid.scratch.usedPages,
                                                  ++grid.frame, grid.scratch.pagePriorities);
        for (const cyprisme::u32 p : plan.pagesToEvict) {
            std::erase_if(grid.asset.pages, [p](const cyprisme::MeshletPageData& page) { return page.pageIndex == p; });
            grid.streamer.markPageEvicted(p);
        }
        for (const cyprisme::u32 p : plan.pagesToCancel) {
            if (loader.cancelPending(p)) {
                grid.streamer.markPageLoadCancelled(p);
                ++cancelled;
            }
        }
        for (std::size_t i = 0; i < plan.pagesToLoad.size(); ++i) {
            CYPRISME_CHECK(loader.enqueue({plan.pagesToLoad[i], plan.loadPriorities[i], false})); // each one once
            ++loads;
        }
        CYPRISME_CHECK(grid.streamer.residentBytes() + grid.streamer.loadingBytes() <= config.budgetBytes);
        while (diskWorks && loader.pumpOne()) {
        }
        (void)loader.applyCompletions(grid.streamer, grid.asset, grid.frame);
        highest = std::max(highest, grid.streamer.residentBytes());
    };
    // Across the square, twice; the disk only answers once in 20 frames, with all it was asked for.
    for (int i = 0; i < 400; ++i) {
        step(viewAt(-9000.0f + 90.0f * static_cast<float>(i % 200)), i % 20 == 19);
    }
    std::printf("[INFO] Slow disk: %llu bytes in memory at most, budget %llu, %zu loads\n",
                static_cast<unsigned long long>(highest), static_cast<unsigned long long>(config.budgetBytes), loads);
    CYPRISME_CHECK(highest <= config.budgetBytes);
    CYPRISME_CHECK(loads > 100u);

    // Once the camera stops, the picture is that of a disk without delay.
    for (int i = 0; i < 400; ++i) {
        step(viewAt(9000.0f), i % 20 == 19);
    }
    grid.select(viewAt(9000.0f));
    const float slow = grid.visibleError(viewAt(9000.0f));
    StreamedGrid fast;
    fast.streamer.configure(fast.asset, config);
    for (int i = 0; i < 100; ++i) {
        fast.select(viewAt(9000.0f));
        const auto plan = fast.streamer.planFrame(fast.asset, fast.scratch.requestedPages, fast.scratch.usedPages,
                                                  ++fast.frame, fast.scratch.pagePriorities);
        CYPRISME_CHECK(fast.streamer.applyPlanFromMemory(fast.bytes, fast.asset, plan, fast.frame).isOk());
    }
    fast.select(viewAt(9000.0f));
    CYPRISME_CHECK(slow <= fast.visibleError(viewAt(9000.0f)) * cyprisme::PageStreamer::kSwapMargin * 1.001f);
    CYPRISME_CHECK(grid.streamer.loadingBytes() == 0u);

    // The camera leaves before the disk has answered: what is not needed any more is given up.
    step(viewAt(-9000.0f), false);
    const cyprisme::u64 asked = grid.streamer.loadingBytes();
    CYPRISME_CHECK(asked > 0u && loader.pendingCount() > 0u);
    cancelled = 0;
    step(viewAt(1.0e9f), false);
    CYPRISME_CHECK(cancelled > 0u && loader.pendingCount() == 0u && grid.streamer.loadingBytes() == 0u);

    // A host that loses a page: its place comes back, and the page is asked for again.
    StreamedGrid lost;
    config.loadTimeoutFrames = 50u;
    lost.streamer.configure(lost.asset, config);
    const auto planOf = [&](cyprisme::u64 frame) {
        lost.select(viewAt(0.0f));
        return lost.streamer.planFrame(lost.asset, lost.scratch.requestedPages, lost.scratch.usedPages, frame,
                                       lost.scratch.pagePriorities);
    };
    const auto first = planOf(1u);
    CYPRISME_CHECK(first.pagesToLoad.size() == 8u && lost.streamer.loadingBytes() > 0u);
    for (cyprisme::u64 frame = 2; frame <= 50u; ++frame) {
        for (const cyprisme::u32 p : planOf(frame).pagesToLoad) {
            CYPRISME_CHECK(std::find(first.pagesToLoad.begin(), first.pagesToLoad.end(), p) == first.pagesToLoad.end());
        }
        CYPRISME_CHECK(lost.streamer.residentBytes() + lost.streamer.loadingBytes() <= config.budgetBytes);
    }
    CYPRISME_CHECK(planOf(51u).pagesToLoad == first.pagesToLoad);
}

// Without a DAG there is nothing coarser to draw, but a missing page is requested.
void testMissingPagesWithoutDagAreRequested() {
    cyprisme::CookSettings settings{};
    settings.targetPageSizeBytes = 16u * 1024u;
    auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeGrid(96, 96), settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    const auto& asset = cooked.value().asset;
    CYPRISME_CHECK(asset.dagNodes.empty());
    std::vector<cyprisme::u8> mask(asset.pageTable.size(), 0u);
    cyprisme::DagViewParams view{};
    view.residentPageMask = mask.data();
    view.residentPageMaskSize = static_cast<cyprisme::u32>(mask.size());
    cyprisme::DagSelectionScratch scratch;
    cyprisme::selectDagCut(asset, view, scratch);
    CYPRISME_CHECK(scratch.selectedClusters.empty());
    CYPRISME_CHECK(scratch.requestedPages.size() == asset.pageTable.size());
}

} // namespace

// Top-down traversal must select exactly the clusters of the flat (all-nodes) evaluation; with
// frustum culling, page requests may only shrink (culled subtrees are not streamed).
void testHierarchicalTraversalMatchesFlat() {
    struct MeshCase {
        cyprisme::RawMesh mesh;
        cyprisme::u32 pageBytes;
    };
    MeshCase cases[] = {
        {cyprisme::testutil::makeTorus(160, 80, 300.0f, 80.0f), 16u * 1024u},
        {cyprisme::testutil::makeGrid(96, 96), 8u * 1024u},
        {cyprisme::testutil::makeUvSphere(48, 72), 32u * 1024u},
    };
    for (auto& mc : cases) {
        cyprisme::CookSettings settings{};
        settings.buildClusterDag = true;
        settings.targetPageSizeBytes = mc.pageBytes;
        auto cooked = cyprisme::cookMesh(mc.mesh, settings);
        CYPRISME_CHECK(cooked.hasValue());
        if (!cooked) {
            continue;
        }
        auto bin = cyprisme::writeCyprismeToMemory(cooked.value().asset);
        CYPRISME_CHECK(bin.hasValue());
        if (!bin) {
            continue;
        }
        auto loaded = cyprisme::readCyprismeFromMemory(bin.value());
        CYPRISME_CHECK(loaded.hasValue());
        if (!loaded) {
            continue;
        }
        const auto& asset = loaded.value();
        const auto& trav = asset.dagTraversal;
        CYPRISME_CHECK(!trav.empty());
        CYPRISME_CHECK(trav.nodeCreatedByGroup.size() == asset.dagNodes.size());
        CYPRISME_CHECK(trav.groupCullSpheres.size() == asset.dagGroups.size());

        // Layout contract + subtree cull spheres enclose every reachable meshlet sphere.
        for (cyprisme::u32 g = 0; g < static_cast<cyprisme::u32>(asset.dagGroups.size()); ++g) {
            const auto& grp = asset.dagGroups[g];
            for (cyprisme::u32 n = grp.clusterStart; n < grp.clusterStart + grp.clusterCount; ++n) {
                CYPRISME_CHECK(asset.dagNodes[n].groupIndex == g);
                const auto& node = asset.dagNodes[n];
                const auto* page = asset.findResidentPage(node.pageIndex);
                CYPRISME_CHECK(page != nullptr);
                if (page) {
                    const auto& m = page->meshlets[node.childOffset];
                    const cyskalyr::Sphere ms{
                        {m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z},
                        m.boundingSphere.w};
                    CYPRISME_CHECK(encloses(trav.groupCullSpheres[g], ms, 0.1f));
                }
                const cyprisme::u32 cg = trav.nodeCreatedByGroup[n];
                if (cg != cyprisme::kInvalidId) {
                    CYPRISME_CHECK(encloses(trav.groupCullSpheres[g], trav.groupCullSpheres[cg], 0.1f));
                }
            }
        }

        std::vector<cyprisme::u8> mask(asset.pageTable.size(), 1u);
        for (std::size_t i = 1; i < mask.size(); i += 3) {
            mask[i] = 0u;
        }

        const cyskalyr::Vec3 cams[] = {
            {0.0f, 250.0f, 0.0f}, {300.0f, 120.0f, 40.0f}, {0.0f, 1500.0f, 300.0f}, {0.0f, 6000.0f, 800.0f},
            {0.0f, 60000.0f, 1000.0f}, {-100.0f, 30.0f, 20.0f},
        };
        cyprisme::DagSelectionScratch hs;
        cyprisme::DagSelectionScratch fs;
        hs.reserveForAsset(asset);
        fs.reserveForAsset(asset);
        for (const auto& cam : cams) {
            for (int variant = 0; variant < 4; ++variant) {
                cyprisme::DagViewParams view{};
                view.cameraLocalPos = cam;
                view.projectionScale = 900.0f;
                view.maxErrorPixels = (variant & 1) ? 4.0f : 1.0f;
                if (variant & 2) {
                    view.residentPageMask = mask.data();
                    view.residentPageMaskSize = static_cast<cyprisme::u32>(mask.size());
                }
                // Without frustum: identical selection and requests (as sets).
                for (int frustum = 0; frustum < 2; ++frustum) {
                    view.enableFrustumCull = frustum != 0;
                    view.frustum.planes[0] = {{1.0f, 0.0f, 0.0f}, 50.0f}; // x > -50
                    view.frustum.planes[1] = {{0.0f, 0.0f, 1.0f}, 200.0f};
                    view.frustum.planes[2] = {{0.0f, 0.0f, -1.0f}, 200.0f};
                    view.frustum.planes[3] = {{0.0f, 1.0f, 0.0f}, 5000.0f};
                    view.frustum.planes[4] = {{0.0f, -1.0f, 0.0f}, 5000.0f};
                    view.frustum.planes[5] = {{-1.0f, 0.0f, 0.0f}, 5000.0f};

                    view.forceFlatTraversal = false;
                    cyprisme::selectDagCut(asset, view, hs);
                    view.forceFlatTraversal = true;
                    cyprisme::selectDagCut(asset, view, fs);

                    std::vector<cyprisme::u32> a;
                    std::vector<cyprisme::u32> b;
                    for (const auto& r : hs.selectedClusters) a.push_back(r.dagNodeIndex);
                    for (const auto& r : fs.selectedClusters) b.push_back(r.dagNodeIndex);
                    std::sort(a.begin(), a.end());
                    std::sort(b.begin(), b.end());
                    CYPRISME_CHECK(a == b);
                    CYPRISME_CHECK(std::adjacent_find(a.begin(), a.end()) == a.end());

                    std::vector<cyprisme::u32> ra(hs.requestedPages.begin(), hs.requestedPages.end());
                    std::vector<cyprisme::u32> rb(fs.requestedPages.begin(), fs.requestedPages.end());
                    std::sort(ra.begin(), ra.end());
                    std::sort(rb.begin(), rb.end());
                    if (frustum == 0) {
                        CYPRISME_CHECK(ra == rb);
                    } else {
                        CYPRISME_CHECK(std::includes(rb.begin(), rb.end(), ra.begin(), ra.end()));
                    }
                }
            }
        }
    }
}

int main() {
    testClusterDagInvariantsZeroCrackAndStreaming();
    testHierarchicalTraversalMatchesFlat();
    testMissingPagesLeaveNoHole();
    testMissingPagesWithoutDagAreRequested();
    testStreamerKeepsVisiblePages();
    testLargestVisibleErrorIsLoadedFirst();
    testShortBudgetGoesToTheVisibleError();
    testUnreadablePageIsNotRetriedForEver();
    testPagesBeingReadCountInTheBudget();

    if (gFailures != 0) {
        std::fprintf(stderr, "DagRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("DagRegression PASSED\n");
    return 0;
}
