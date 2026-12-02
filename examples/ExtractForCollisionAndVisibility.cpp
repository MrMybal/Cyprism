#include "TraceSession.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"

#include <cstdio>

int main() {
    cyprisme::tools::TraceSession traceSession("Cyprisme.Example.Extraction");
    CYI_SCOPE("Cyprisme.Example.Extraction");
    // 2 vertical quads 2 m wide (Cyngine's frame, cm, +Z up): 1 solid opaque wall (collision +
    // visibility), 1 alpha-tested grille 1 m behind it (visibility only)
    cyprisme::RawMesh scene{};
    scene.materials = {
        {"wall", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u},
        {"grille",
         cyprisme::SurfaceFlags::AlphaTested | cyprisme::SurfaceFlags::DoubleSided |
             cyprisme::SurfaceFlags::BlocksVisibility,
         0.5f, 1u},
    };
    scene.positions = {
        {0, 0, 0}, {200, 0, 0}, {200, 0, 200}, {0, 0, 200},
        {0, 100, 0}, {200, 100, 0}, {200, 100, 200}, {0, 100, 200},
    };
    scene.uv0 = {
        {0, 0}, {1, 0}, {1, 1}, {0, 1},
        {0, 0}, {1, 0}, {1, 1}, {0, 1},
    };
    scene.indices = {0, 2, 1, 0, 3, 2, 4, 6, 5, 4, 7, 6};
    scene.submeshes = {
        {0u, 0u, 6u},
        {1u, 6u, 6u},
    };

    cyprisme::CookSettings cfg{};
    cfg.buildCollisionProxy = true;
    cfg.buildVisibilityProxy = true;
    auto cooked = cyprisme::cookMesh(scene, cfg);
    if (!cooked) return 1;
    const auto& asset = cooked.value().asset;

    // 1. Extract Collision source for Cyphys (filters BlocksCollision, welds cluster seams)
    auto colRes = cyprisme::extractCollisionSource(asset);
    if (!colRes) return 1;

    // 2. Extract Visibility geometry (includes wall + grille, UV0 ONLY for AlphaTested grille!)
    cyprisme::VisibilityExtractOptions visOpts{};
    visOpts.includeAlphaTestUvs = true;
    visOpts.includeFaceNormals = true;
    auto visRes = cyprisme::extractVisibilityGeometry(asset, visOpts);
    if (!visRes) return 1;

    // 3. Zero-copy triangle visitor
    cyprisme::u64 streamedCount = 0;
    cyprisme::TriangleVisitOptions vOpts{};
    vOpts.requiredFlags = cyprisme::SurfaceFlags::BlocksVisibility;
    vOpts.includeAlphaTestUvs = true;
    cyprisme::visitTriangles(asset, vOpts, [&](const cyprisme::TriangleView&) { ++streamedCount; });

    std::printf("Collision tris=%zu | Visibility tris=%zu (alphaTestUvs=%zu) | Visited=%llu\n",
                colRes.value().triangleMaterialIds.size(),
                visRes.value().triangleMaterialIds.size(),
                visRes.value().alphaTestTriangles.size(),
                static_cast<unsigned long long>(streamedCount));
    return 0;
}
