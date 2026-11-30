#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DynamicRefit.h"
#include "cyprisme/runtime/Reader.h"
#include <cysokl/platform/Cpu.h>
#include <cyskalyr/batch/Dispatch.h>

#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] SkeletalDynamicRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

cyprisme::RawMesh makeSkinnedCylinderWithMorph(cyprisme::u32 rings, cyprisme::u32 sectors) {
    cyprisme::RawMesh mesh{};
    mesh.materials.push_back(
        cyprisme::MaterialSlot{"skinned_mat", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});

    // 3-bone spine hierarchy along Z (up) in [0, 400] cm
    cyprisme::SkeletonBone b0{"root", -1, cyskalyr::Mat4::identity(), cyskalyr::Mat4::identity()};
    cyprisme::SkeletonBone b1{"mid", 0, cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, -200.0f}),
                              cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, 200.0f})};
    cyprisme::SkeletonBone b2{"tip", 1, cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, -400.0f}),
                              cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, 200.0f})};
    mesh.skeleton = {b0, b1, b2};

    cyprisme::MorphTargetData inflate{};
    inflate.name = "inflate";
    inflate.defaultWeight = 0.0f;

    const float height = 400.0f;
    const float radius = 60.0f;

    for (cyprisme::u32 r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float z = v * height;
        // Smooth linear blend weights across 3 bones
        float w0 = 0.0f, w1 = 0.0f, w2 = 0.0f;
        if (v < 0.5f) {
            w1 = v * 2.0f;
            w0 = 1.0f - w1;
        } else {
            w2 = (v - 0.5f) * 2.0f;
            w1 = 1.0f - w2;
        }

        for (cyprisme::u32 s = 0; s < sectors; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(sectors);
            const float theta = u * 2.0f * cyprisme::testutil::kPi;
            const cyskalyr::Vec3 radial{cyskalyr::cos(theta), cyskalyr::sin(theta), 0.0f};
            const cyprisme::u32 vid = static_cast<cyprisme::u32>(mesh.positions.size());

            mesh.positions.push_back({radial.x * radius, radial.y * radius, z});
            mesh.normals.push_back(radial);
            mesh.uv0.push_back({u, v});
            mesh.skinBoneIndices.push_back({0, 1, 2, 0});
            mesh.skinBoneWeights.push_back({w0, w1, w2, 0.0f});
            inflate.deltas.push_back({vid, radial * 25.0f, {0.0f, 0.0f, 0.0f}});
        }
    }

    for (cyprisme::u32 r = 0; r < rings; ++r) {
        for (cyprisme::u32 s = 0; s < sectors; ++s) {
            const cyprisme::u32 nextS = (s + 1u) % sectors;
            const cyprisme::u32 i00 = r * sectors + s;
            const cyprisme::u32 i10 = r * sectors + nextS;
            const cyprisme::u32 i01 = (r + 1u) * sectors + s;
            const cyprisme::u32 i11 = (r + 1u) * sectors + nextS;
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i10);
            mesh.indices.push_back(i11);
        }
    }

    mesh.submeshes.push_back(
        cyprisme::RawSubmesh{0u, 0u, static_cast<cyprisme::u32>(mesh.indices.size())});
    mesh.morphTargets.push_back(std::move(inflate));
    return mesh;
}

void testSkeletalCookingAndSimdRefitParity() {
    auto cyl = makeSkinnedCylinderWithMorph(24, 20);
    cyprisme::CookSettings settings{};
    settings.dynamicPositions = true;
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Unorm16;

    auto cookedRes = cyprisme::cookMesh(cyl, settings);
    CYPRISME_CHECK(cookedRes.hasValue());
    if (!cookedRes) return;

    auto binRes = cyprisme::writeCyprismeToMemory(cookedRes.value().asset);
    CYPRISME_CHECK(binRes.hasValue());
    if (!binRes) return;

    auto loadedRes = cyprisme::readCyprismeFromMemory(binRes.value());
    CYPRISME_CHECK(loadedRes.hasValue());
    if (!loadedRes) return;
    const auto& asset = loadedRes.value();

    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasSkinning));
    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::HasMorphTargets));
    CYPRISME_CHECK(cyprisme::hasFlag(asset.meshFlags, cyprisme::MeshFlags::DynamicPositions));
    CYPRISME_CHECK(asset.skeletal.bones.size() == 3u);
    CYPRISME_CHECK(asset.skeletal.meshletSkinInfos.size() == asset.pages[0].meshlets.size());
    CYPRISME_CHECK(!asset.skeletal.meshletBoneIndices.empty());
    CYPRISME_CHECK(asset.morphTargets.size() == 1u);
    CYPRISME_CHECK(!asset.morphTargets[0].deltas.empty());

    for (const auto& si : asset.skeletal.meshletSkinInfos) {
        CYPRISME_CHECK(si.boneCount >= 1u && si.boneCount <= 3u);
        CYPRISME_CHECK(si.envelopeSphere.w > 0.0f);
    }

    // Bend the upper bones significantly (about the horizontal Y axis) to deform the cylinder
    const float angle = 0.7f;
    const cyskalyr::Quat bend1{0.0f, -cyskalyr::sin(angle * 0.5f), 0.0f, cyskalyr::cos(angle * 0.5f)};
    const cyskalyr::Quat bend2{0.0f, -cyskalyr::sin(angle), 0.0f, cyskalyr::cos(angle)};
    const cyskalyr::Mat4 boneMats[3] = {
        cyskalyr::Mat4::identity(),
        cyskalyr::Mat4::fromTRS({50.0f, 0.0f, 20.0f}, cyskalyr::normalizeOr(bend1, cyskalyr::Quat::identity(), 1.0e-10f), {1.0f, 1.0f, 1.0f}),
        cyskalyr::Mat4::fromTRS({150.0f, 40.0f, -30.0f}, cyskalyr::normalizeOr(bend2, cyskalyr::Quat::identity(), 1.0e-10f), {1.1f, 1.1f, 1.0f}),
    };

    const auto& page = asset.pages[0];
    std::vector<cyskalyr::Vec3> deformed(page.vertexCount);
    cyprisme::evaluatePageSkinning(asset, page, boneMats, deformed);

    const float morphWeights[1] = {0.8f};
    cyprisme::applyPageMorphTargets(asset.morphTargets, morphWeights, page.pageIndex, deformed);

    const std::size_t mCount = page.meshlets.size();
    std::vector<cyprisme::gpu::GpuMeshletBounds> refBounds(mCount);
    std::vector<cyskalyr::Aabb> refAabbs(mCount);
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);

    cyprisme::refitMeshletBounds(page, deformed, refBounds, refAabbs, scratch);

    // Every deformed vertex must lie inside its refitted meshlet sphere and AABB!
    for (std::size_t mi = 0; mi < mCount; ++mi) {
        const auto& m = page.meshlets[mi];
        const cyskalyr::Vec3 c{refBounds[mi].boundingSphere.x, refBounds[mi].boundingSphere.y,
                               refBounds[mi].boundingSphere.z};
        const float r = refBounds[mi].boundingSphere.w;
        CYPRISME_CHECK(r > 0.0f);
        for (cyprisme::u32 v = 0; v < m.vertexCount; ++v) {
            const cyprisme::u32 pv = page.meshletVertices[m.vertexOffset + v];
            const cyskalyr::Vec3& p = deformed[pv];
            CYPRISME_CHECK(cyskalyr::length(p - c) <= r + 1e-2f);
            const cyskalyr::Vec3 slack{1e-3f, 1e-3f, 1e-3f};
            CYPRISME_CHECK(cyskalyr::contains(cyskalyr::Aabb{refAabbs[mi].lower - slack, refAabbs[mi].upper + slack}, p));
        }
    }

    // Build a synthetic frustum + large batch of meshlet bounds (non-multiple of 16) for SIMD culling parity
    constexpr std::size_t kCullBatch = 137;
    std::vector<cyprisme::gpu::GpuMeshletBounds> cullInput(kCullBatch);
    for (std::size_t i = 0; i < kCullBatch; ++i) {
        const float x = -12.0f + static_cast<float>(i % 15) * 1.8f;
        const float y = -8.0f + static_cast<float>((i / 15) % 9) * 2.0f;
        const float z = -2.0f - static_cast<float>(i % 7) * 3.0f;
        cullInput[i].boundingSphere = {x, y, z, 0.75f};
        const cyskalyr::Vec3 ax =
            cyskalyr::normalizeOr({std::sin(static_cast<float>(i)), 0.1f, std::cos(static_cast<float>(i))}, cyskalyr::Vec3::up(), 1.0e-10f);
        cullInput[i].normalCone = {ax.x, ax.y, ax.z, (i % 3 == 0) ? 0.25f : 1.0f};
    }

    cyskalyr::Frustum frustum{};
    // Box frustum: x in [-6, 6], y in [-5, 5], z in [-15, -1]
    frustum.planes[0] = {{1.0f, 0.0f, 0.0f}, 6.0f};
    frustum.planes[1] = {{-1.0f, 0.0f, 0.0f}, 6.0f};
    frustum.planes[2] = {{0.0f, 1.0f, 0.0f}, 5.0f};
    frustum.planes[3] = {{0.0f, -1.0f, 0.0f}, 5.0f};
    frustum.planes[4] = {{0.0f, 0.0f, -1.0f}, -1.0f};
    frustum.planes[5] = {{0.0f, 0.0f, 1.0f}, 15.0f};
    const cyskalyr::Vec3 camPos{0.0f, 0.0f, 0.0f};

    std::vector<cyprisme::u8> refMask(kCullBatch, 0u);
    cyprisme::cullMeshletsBatch(cullInput, frustum, camPos, true, refMask,
                                cyprisme::CpuBackend::scalar);

    // Check some are visible and some are culled
    int visCount = 0;
    for (auto v : refMask) visCount += v;
    CYPRISME_CHECK(visCount > 0 && visCount < static_cast<int>(kCullBatch));

    // Verify strict parity across every available SIMD backend (SSE2, AVX2, AVX-512, NEON)
    const cyprisme::CpuBackend backends[] = {
        cyprisme::CpuBackend::sse2,
        cyprisme::CpuBackend::avx2,
        cyprisme::CpuBackend::avx512,
        cyprisme::CpuBackend::neon,
    };

    for (const auto backend : backends) {
        if (!cyprisme::isBackendAvailable(backend)) {
            continue;
        }
        // The refit runs on CySkalyr's kernels: capped to this instruction set, the same bits.
        const cysokl::CpuBackend cap = backend == cyprisme::CpuBackend::sse2     ? cysokl::CpuBackend::Sse2
                                       : backend == cyprisme::CpuBackend::avx2   ? cysokl::CpuBackend::Avx2
                                       : backend == cyprisme::CpuBackend::avx512 ? cysokl::CpuBackend::Avx512
                                                                                 : cysokl::CpuBackend::Neon;
        cysokl::setMaxCpuBackend(cap);
        cyskalyr::selectKernels();
        std::vector<cyprisme::gpu::GpuMeshletBounds> simdBounds(mCount);
        std::vector<cyskalyr::Aabb> simdAabbs(mCount);
        cyprisme::refitMeshletBounds(page, deformed, simdBounds, simdAabbs, scratch);
        CYPRISME_CHECK(std::memcmp(simdBounds.data(), refBounds.data(), mCount * sizeof(simdBounds[0])) == 0);
        CYPRISME_CHECK(std::memcmp(simdAabbs.data(), refAabbs.data(), mCount * sizeof(simdAabbs[0])) == 0);
        cysokl::resetMaxCpuBackend();
        cyskalyr::selectKernels();

        std::vector<cyprisme::u8> simdMask(kCullBatch, 0u);
        cyprisme::cullMeshletsBatch(cullInput, frustum, camPos, true, simdMask, backend);
        CYPRISME_CHECK(simdMask == refMask);
    }
}

} // namespace

// Morph deltas must land on the right page-local vertices, for flat and DAG layouts (where a
// source vertex is duplicated across pages and LODs), and survive a write/read round trip.
void testMorphTargetsArePageLocal() {
    for (int dag = 0; dag < 2; ++dag) {
        cyprisme::RawMesh mesh = cyprisme::testutil::makeTorus(96, 48, 300.0f, 80.0f);
        // Delta depends only on the position: +0.25 * (x, 0, 0) on the upper (z > 0) half.
        cyprisme::MorphTargetData mt{};
        mt.name = "push";
        for (cyprisme::u32 v = 0; v < static_cast<cyprisme::u32>(mesh.positions.size()); ++v) {
            const auto& pos = mesh.positions[v];
            if (pos.z > 0.0f) {
                cyprisme::MorphTargetDelta d{};
                d.vertexIndex = v;
                d.positionDelta = {pos.x * 0.25f, 0.0f, 0.0f};
                mt.deltas.push_back(d);
            }
        }
        mesh.morphTargets.push_back(std::move(mt));

        cyprisme::CookSettings settings{};
        settings.buildClusterDag = dag != 0;
        settings.targetPageSizeBytes = 16u * 1024u;
        settings.positionQuantization = cyprisme::PositionQuantizationMode::Float32;
        auto cooked = cyprisme::cookMesh(mesh, settings);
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
        CYPRISME_CHECK(asset.morphTargets.size() == 1u);
        CYPRISME_CHECK(asset.morphTargets[0].pageDeltaOffsets.size() == asset.pageTable.size() + 1u);
        if (dag != 0) {
            CYPRISME_CHECK(asset.pages.size() > 1u);
        }
        const float w[1] = {1.0f};
        std::size_t moved = 0;
        for (const auto& page : asset.pages) {
            std::vector<cyskalyr::Vec3> base(page.vertexCount);
            asset.decodePositions(page, base);
            std::vector<cyskalyr::Vec3> morphed = base;
            cyprisme::applyPageMorphTargets(asset.morphTargets, w, page.pageIndex, morphed);
            for (std::size_t v = 0; v < base.size(); ++v) {
                const float ex = base[v].z > 0.0f ? base[v].x * 0.25f : 0.0f;
                CYPRISME_CHECK(std::fabs((morphed[v].x - base[v].x) - ex) < 1e-2f);
                CYPRISME_CHECK(morphed[v].y == base[v].y && morphed[v].z == base[v].z);
                moved += ex != 0.0f ? 1u : 0u;
            }
        }
        CYPRISME_CHECK(moved > 0u);
    }
}

// Recomputed refit cones must be conservative (a cone-culled meshlet only has back faces) and
// still useful (some meshlets culled), after a non-rigid deformation.
void testRefitNormalConesAreConservative() {
    const auto torus = cyprisme::testutil::makeTorus(128, 64, 300.0f, 80.0f);
    cyprisme::CookSettings settings{};
    settings.positionQuantization = cyprisme::PositionQuantizationMode::Float32;
    auto cooked = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    const auto& asset = cooked.value().asset;
    const auto& page = asset.pages[0];
    std::vector<cyskalyr::Vec3> deformed(page.vertexCount);
    asset.decodePositions(page, deformed);
    for (auto& v : deformed) { // twist about the up axis (Z) + non-uniform scale
        const float a = 0.0015f * v.z;
        const float c = cyskalyr::cos(a), sn = cyskalyr::sin(a);
        v = {1.3f * (c * v.x - sn * v.y), c * v.y + sn * v.x, 0.7f * v.z};
    }
    const std::size_t mCount = page.meshlets.size();
    std::vector<cyprisme::gpu::GpuMeshletBounds> bounds(mCount);
    std::vector<cyskalyr::Aabb> aabbs(mCount);
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);
    cyprisme::refitMeshletBounds(page, deformed, bounds, aabbs, scratch, true);

    const cyskalyr::Vec3 cams[] = {{0, 900, 0}, {700, 0, 200}, {-300, 300, 600}, {0, 50, -800}, {100, 0, 20}};
    std::size_t culled = 0;
    for (const auto& cam : cams) {
        for (std::size_t mi = 0; mi < mCount; ++mi) {
            const auto& b = bounds[mi];
            const cyskalyr::Vec3 center{b.boundingSphere.x, b.boundingSphere.y, b.boundingSphere.z};
            const cyskalyr::Vec3 delta = center - cam;
            const cyskalyr::Vec3 axis{b.normalCone.x, b.normalCone.y, b.normalCone.z};
            if (!(cyskalyr::dot(delta, axis) >=
                  b.normalCone.w * cyskalyr::length(delta) + b.boundingSphere.w)) {
                continue;
            }
            ++culled;
            const auto& m = page.meshlets[mi];
            for (cyprisme::u32 t = 0; t < m.triangleCount; ++t) {
                const cyprisme::u8* tri = &page.meshletTriangles[m.triangleOffset + t * 3u];
                const auto& p0 = deformed[page.meshletVertices[m.vertexOffset + tri[0]]];
                const auto& p1 = deformed[page.meshletVertices[m.vertexOffset + tri[1]]];
                const auto& p2 = deformed[page.meshletVertices[m.vertexOffset + tri[2]]];
                const cyskalyr::Vec3 nrm = cyskalyr::cross(p1 - p0, p2 - p0);
                // Front facing would be dot(n, cam - p0) > 0 (tolerance relative to the magnitudes).
                const cyskalyr::Vec3 toCam = cam - p0;
                CYPRISME_CHECK(cyskalyr::dot(nrm, toCam) <=
                               1e-6f * cyskalyr::length(nrm) * cyskalyr::length(toCam));
            }
        }
    }
    CYPRISME_CHECK(culled > 0u);

    // Double-sided materials are never cone culled, cooked or refit.
    auto twoSided = torus;
    twoSided.materials[0].flags = twoSided.materials[0].flags | cyprisme::SurfaceFlags::DoubleSided;
    auto cooked2 = cyprisme::cookMesh(twoSided, settings);
    CYPRISME_CHECK(cooked2.hasValue());
    if (cooked2) {
        const auto& p2 = cooked2.value().asset.pages[0];
        std::vector<cyskalyr::Vec3> pos(p2.vertexCount);
        cooked2.value().asset.decodePositions(p2, pos);
        std::vector<cyprisme::gpu::GpuMeshletBounds> b2(p2.meshlets.size());
        std::vector<cyskalyr::Aabb> a2(p2.meshlets.size());
        cyprisme::refitMeshletBounds(p2, pos, b2, a2, scratch, true);
        for (std::size_t mi = 0; mi < p2.meshlets.size(); ++mi) {
            CYPRISME_CHECK(p2.meshlets[mi].normalCone.w == 1.0f);
            CYPRISME_CHECK(b2[mi].normalCone.w == 1.0f);
        }
    }
}

int main() {
    testSkeletalCookingAndSimdRefitParity();
    testMorphTargetsArePageLocal();
    testRefitNormalConesAreConservative();

    if (gFailures != 0) {
        std::fprintf(stderr, "SkeletalDynamicRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("SkeletalDynamicRegression PASSED\n");
    return 0;
}
