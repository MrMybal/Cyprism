#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/io/GltfImporter.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
#include <cstdio>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] GltfRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testProceduralGlbImportAndCook() {
    const auto glb = cyprisme::testutil::makeProceduralGlb();
    auto importRes = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(importRes.hasValue());
    if (!importRes.hasValue()) {
        return;
    }
    const auto& imported = importRes.value();

    CYPRISME_CHECK(imported.meshes.size() == 1u);
    CYPRISME_CHECK(imported.meshes[0].name == "root_node");
    // Verify double-precision world transform preserved
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 0) - 10.0) < 1e-9);
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 1) - 20.0) < 1e-9);
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 2) - 30.0) < 1e-9);

    // Verify material SurfaceFlags mapping (OPAQUE vs MASK+doubleSided)
    CYPRISME_CHECK(imported.mergedMesh.materials.size() == 2u);
    const auto& m0 = imported.mergedMesh.materials[0];
    const auto& m1 = imported.mergedMesh.materials[1];
    CYPRISME_CHECK(cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::Opaque));
    CYPRISME_CHECK(cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::BlocksCollision));
    CYPRISME_CHECK(!cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::AlphaTested));
    CYPRISME_CHECK(!cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::DoubleSided));

    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::AlphaTested));
    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::DoubleSided));
    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::BlocksVisibility));
    CYPRISME_CHECK(std::fabs(m1.alphaCutoff - 0.35f) < 1e-4f);

    // Verify mergedMesh applied node translation (10, 20, 30)
    auto cookRes = cyprisme::cookMesh(imported.mergedMesh);
    CYPRISME_CHECK(cookRes.hasValue());
    const auto& asset = cookRes.value().asset;
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.x - 10.0f) < 1e-3f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.y - 20.0f) < 1e-3f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.z - 30.0f) < 1e-3f);
    CYPRISME_CHECK(asset.submeshes.size() == 2u);
    CYPRISME_CHECK(asset.totalResidentTriangles() == 4u);

    auto binRes = cyprisme::writeCyprismeToMemory(asset);
    CYPRISME_CHECK(binRes.hasValue());
    auto reloadRes = cyprisme::readCyprismeFromMemory(binRes.value());
    CYPRISME_CHECK(reloadRes.hasValue());
    CYPRISME_CHECK(reloadRes.value().materials.size() == 2u);
    CYPRISME_CHECK(cyprisme::hasFlag(reloadRes.value().materials[1].flags,
                                     cyprisme::SurfaceFlags::AlphaTested));
}

} // namespace

int main() {
    testProceduralGlbImportAndCook();

    if (gFailures != 0) {
        std::fprintf(stderr, "GltfRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("GltfRegression PASSED\n");
    return 0;
}
