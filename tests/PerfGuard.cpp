#include "TraceSession.h"
// Performance regression guard (run by `scripts/validate.py --run-measurements` in CI).
//
// Checks ratios and complexity rather than absolute times, so it stays stable on shared CI
// runners: each guard compares two runs on the same machine (best of N) with a generous margin.
// A failure means an algorithmic regression (quadratic pass, lost SIMD path, lost traversal),
// not a few percent of noise.
#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DagSelector.h"
#include "cyprisme/runtime/DynamicRefit.h"
#include "cyprisme/runtime/PageStreamer.h"
#include "cyprisme/runtime/Reader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
int gFailures = 0;

template <typename Fn>
double bestMs(int reps, Fn&& fn) {
    double best = std::numeric_limits<double>::max();
    for (int r = 0; r < reps; ++r) {
        const auto a = Clock::now();
        fn();
        const auto b = Clock::now();
        best = std::min(best, std::chrono::duration<double, std::milli>(b - a).count());
    }
    return best;
}

void guard(bool ok, const char* what, double value, double limit) {
    std::printf("[%s] %-58s %10.4f (limit %.4f)\n", ok ? " ok " : "FAIL", what, value, limit);
    if (!ok) {
        ++gFailures;
    }
}

cyprisme::CyprismeAsset cookDagAsset(cyprisme::u32 u, cyprisme::u32 v) {
    cyprisme::CookSettings cs{};
    cs.buildClusterDag = true;
    cs.targetPageSizeBytes = 16u * 1024u;
    auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeTorus(u, v, 400.0f, 100.0f), cs);
    auto bin = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    return cyprisme::readCyprismeFromMemory(bin.value()).takeValue();
}

/// Top-down DAG traversal must stay much cheaper than evaluating every node for a far view.
void guardDagTraversal(const cyprisme::CyprismeAsset& asset) {
    cyprisme::DagViewParams view{};
    view.cameraLocalPos = {0.0f, 30000.0f, 0.0f};
    view.projectionScale = 1000.0f;
    view.maxErrorPixels = 1.0f;
    cyprisme::DagSelectionScratch scratch;
    scratch.reserveForAsset(asset);
    view.forceFlatTraversal = true;
    const double flat = bestMs(7, [&] {
        for (int i = 0; i < 20; ++i) cyprisme::selectDagCut(asset, view, scratch);
    });
    const std::size_t flatCount = scratch.selectedClusters.size();
    view.forceFlatTraversal = false;
    const double hier = bestMs(7, [&] {
        for (int i = 0; i < 20; ++i) cyprisme::selectDagCut(asset, view, scratch);
    });
    guard(scratch.selectedClusters.size() == flatCount, "DAG traversal selects the flat cut",
          static_cast<double>(scratch.selectedClusters.size()), static_cast<double>(flatCount));
    const double ratio = flat / std::max(hier, 1e-6);
    guard(ratio >= 4.0, "DAG far view: flat / hierarchical time ratio", ratio, 4.0);
}

/// The active SIMD culling backend must beat the scalar kernel clearly.
void guardCulling(const cyprisme::CyprismeAsset& asset) {
    if (cyprisme::resolveBackend(cyprisme::CpuBackend::automatic) == cyprisme::CpuBackend::scalar) {
        std::printf("[skip] culling SIMD guard (scalar-only build)\n");
        return;
    }
    std::vector<cyprisme::gpu::GpuMeshletBounds> bounds;
    for (const auto& p : asset.pages) {
        for (const auto& m : p.meshlets) {
            bounds.push_back({m.boundingSphere, m.normalCone});
        }
    }
    while (bounds.size() < 65536u) {
        bounds.insert(bounds.end(), bounds.begin(), bounds.end());
    }
    cyskalyr::Frustum f{};
    f.planes[0] = {{1, 0, 0}, 2};
    f.planes[1] = {{-1, 0, 0}, 2};
    f.planes[2] = {{0, 1, 0}, 2};
    f.planes[3] = {{0, -1, 0}, 2};
    f.planes[4] = {{0, 0, 1}, 2};
    f.planes[5] = {{0, 0, -1}, 2};
    std::vector<cyprisme::u8> mask(bounds.size());
    const auto run = [&](cyprisme::CpuBackend be) {
        return bestMs(7, [&] {
            for (int i = 0; i < 20; ++i)
                cyprisme::cullMeshletsBatch(bounds, f, {0, 0, 5}, true, mask, be);
        });
    };
    const double scalar = run(cyprisme::CpuBackend::scalar);
    const double simd = run(cyprisme::CpuBackend::automatic);
    const double ratio = simd / std::max(scalar, 1e-6);
    guard(ratio <= 0.7, "culling: SIMD / scalar time ratio", ratio, 0.7);
}

/// Backend resolution is cached (it used to run CPUID/XGETBV on every call).
void guardResolveBackend() {
    volatile int sink = 0;
    const double t = bestMs(5, [&] {
        for (int i = 0; i < 100000; ++i)
            sink = sink + static_cast<int>(cyprisme::resolveBackend(cyprisme::CpuBackend::automatic));
    });
    const double ns = t * 1e6 / 100000.0;
    guard(ns <= 100.0, "resolveBackend ns/call", ns, 100.0);
}

/// Streaming planner: a frame requesting every page under a tight budget stays far from O(P^2).
void guardPlanFrame(const cyprisme::CyprismeAsset& asset) {
    cyprisme::u64 unc = 0;
    for (const auto& d : asset.pageTable) unc += d.uncompressedSize;
    cyprisme::PageStreamerConfig pc{};
    pc.budgetBytes = unc / 4u;
    pc.maxLoadsPerFrame = 64;
    cyprisme::PageStreamer ps;
    cyprisme::CyprismeAsset tableOnly{};
    tableOnly.pageTable = asset.pageTable;
    ps.configure(tableOnly, pc);
    std::vector<cyprisme::u32> req;
    for (const auto& d : asset.pageTable) req.push_back(d.pageIndex);
    // One frame out of two with priorities: every page in use is then a candidate for eviction.
    std::vector<float> priorities;
    for (const auto& d : asset.pageTable) priorities.push_back(1.0f + static_cast<float>((d.pageIndex * 7919u) % 1000u));
    double worst = 0.0;
    for (cyprisme::u64 frame = 1; frame <= 20; ++frame) {
        const auto a = Clock::now();
        auto plan = (frame & 1u) != 0u ? ps.planFrame(tableOnly, req, {}, frame)
                                       : ps.planFrame(tableOnly, req, {}, frame, priorities);
        worst = std::max(worst, std::chrono::duration<double, std::milli>(Clock::now() - a).count());
        for (auto e : plan.pagesToEvict) ps.markPageEvicted(e);
        for (auto l : plan.pagesToLoad) ps.markPageLoaded(l, 0, frame);
    }
    // ~2-4k pages: the linear planner takes well under 0.1 ms; the old one took ~10 ms at 4.5k.
    guard(worst <= 2.0, "planFrame worst frame ms (all pages requested)", worst, 2.0);
}

/// Cooking must scale linearly: 4x the triangles may not cost more than ~6x the time.
void guardCookLinearity() {
    cyprisme::CookSettings cs{};
    cs.buildClusterDag = true;
    cs.workerThreadCount = 1; // complexity, not thread scaling
    const auto small = cyprisme::testutil::makeTorus(256, 128, 400.0f, 100.0f);
    const auto large = cyprisme::testutil::makeTorus(512, 256, 400.0f, 100.0f);
    const double ts = bestMs(3, [&] { (void)cyprisme::cookMesh(small, cs); });
    const double tl = bestMs(3, [&] { (void)cyprisme::cookMesh(large, cs); });
    const double ratio = tl / std::max(ts, 1e-6);
    guard(ratio <= 6.0, "cook 262k / 65k tris time ratio (1 thread)", ratio, 6.0);
}

} // namespace

int main() {
    cyprisme::tools::TraceSession traceSession("Cyprisme.PerfGuard");
    CYI_SCOPE("Cyprisme.PerfGuard");
    const auto asset = cookDagAsset(1024, 512);
    std::printf("PerfGuard: %zu DAG nodes, %zu pages, backend %s\n", asset.dagNodes.size(),
                asset.pageTable.size(),
                cyprisme::backendName(cyprisme::resolveBackend(cyprisme::CpuBackend::automatic)));
    guardDagTraversal(asset);
    guardCulling(asset);
    guardResolveBackend();
    guardPlanFrame(asset);
    guardCookLinearity();
    if (gFailures != 0) {
        std::fprintf(stderr, "PerfGuard FAILED (%d guards)\n", gFailures);
        return 1;
    }
    std::printf("PerfGuard PASSED\n");
    return 0;
}
