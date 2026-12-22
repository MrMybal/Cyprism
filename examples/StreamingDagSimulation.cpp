#include "TraceSession.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"

#include <cyskalyr/core/Math.h>
#include <cyskalyr/lwc/WorldCoords.h>

#include <cstdio>

int main() {
    cyprisme::tools::TraceSession traceSession("Cyprisme.Example.StreamingDag");
    CYI_SCOPE("Cyprisme.Example.StreamingDag");
    // Build a procedural torus about the up axis (Cyngine's frame, cm) and cook a multi-page
    // Cluster DAG
    cyprisme::RawMesh torus{};
    torus.materials.push_back({"stone", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    constexpr cyprisme::u32 kMaj = 48, kMin = 24;
    constexpr float kPi = 3.14159265358979323846f;
    for (cyprisme::u32 i = 0; i < kMaj; ++i) {
        const float theta = static_cast<float>(i) / static_cast<float>(kMaj) * 2.0f * kPi;
        for (cyprisme::u32 j = 0; j < kMin; ++j) {
            const float phi = static_cast<float>(j) / static_cast<float>(kMin) * 2.0f * kPi;
            const float r = 300.0f + 80.0f * cyskalyr::cos(phi);
            torus.positions.push_back({r * cyskalyr::cos(theta), r * cyskalyr::sin(theta), 80.0f * cyskalyr::sin(phi)});
        }
    }
    for (cyprisme::u32 i = 0; i < kMaj; ++i) {
        const cyprisme::u32 ni = (i + 1u) % kMaj;
        for (cyprisme::u32 j = 0; j < kMin; ++j) {
            const cyprisme::u32 nj = (j + 1u) % kMin;
            const cyprisme::u32 a = i * kMin + j, b = ni * kMin + j;
            const cyprisme::u32 c = ni * kMin + nj, d = i * kMin + nj;
            torus.indices.insert(torus.indices.end(), {a, b, c, a, c, d});
        }
    }

    cyprisme::CookSettings cookCfg{};
    cookCfg.buildClusterDag = true;
    cookCfg.targetPageSizeBytes = 12u * 1024u;
    auto cooked = cyprisme::cookMesh(torus, cookCfg);
    if (!cooked) return 1;
    auto blob = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    if (!blob) return 1;

    // Load ONLY Root Page 0 initially (instant display without pop)
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto assetRes = cyprisme::readCyprismeFromMemory(blob.value(), rootOnly);
    if (!assetRes) return 1;
    auto asset = assetRes.takeValue();

    cyprisme::PageStreamer streamer;
    streamer.configure(asset, {1024ull * 1024ull, 4u});

    cyprisme::DagSelectionScratch scratch;
    scratch.reserveForAsset(asset);

    // Simulate camera approaching from 100 m to 5 m using LWC coordinates (world positions in cm,
    // the mesh 1000 km from the origin)
    const cyskalyr::DVec3 meshWorld{1.0e10, 0.0, 0.0};
    const double distances[] = {100.0, 40.0, 15.0, 5.0}; // metres, for the printout
    for (cyprisme::u64 frame = 1; frame <= 4; ++frame) {
        cyprisme::tools::TraceFrame traceFrame(frame);
        const cyskalyr::DVec3 camWorld{1.0e10, distances[frame - 1] * 100.0, 0.0};
        cyprisme::DagViewParams view{};
        view.cameraLocalPos = cyskalyr::toCameraRelative(camWorld, meshWorld);
        view.projectionScale = 900.0f;
        view.maxErrorPixels = 1.5f;
        view.residentPageMask = streamer.residencyMask().data();
        view.residentPageMaskSize = static_cast<cyprisme::u32>(streamer.residencyMask().size());

        cyprisme::selectDagCut(asset, view, scratch);
        const auto plan = streamer.planFrame(asset, scratch.requestedPages, scratch.usedPages, frame,
                                             scratch.pagePriorities);
        (void)streamer.applyPlanFromMemory(blob.value(), asset, plan, frame);

        std::printf("Frame %llu (dist=%.0fm): selected=%zu clusters, loaded=%zu pages, resident=%zu/%zu\n",
                    static_cast<unsigned long long>(frame), distances[frame - 1],
                    scratch.selectedClusters.size(), plan.pagesToLoad.size(), asset.pages.size(),
                    asset.pageTable.size());
    }
    return 0;
}
