#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DynamicRefit.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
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

    // 3-bone spine hierarchy along Y in [0, 4]
    cyprisme::SkeletonBone b0{"root", -1, cyprisme::Mat4::identity(), cyprisme::Mat4::identity()};
    cyprisme::SkeletonBone b1{"mid", 0, cyprisme::Mat4::translation({0.0f, -2.0f, 0.0f}),
                              cyprisme::Mat4::translation({0.0f, 2.0f, 0.0f})};
    cyprisme::SkeletonBone b2{"tip", 1, cyprisme::Mat4::translation({0.0f, -4.0f, 0.0f}),
                              cyprisme::Mat4::translation({0.0f, 2.0f, 0.0f})};
    mesh.skeleton = {b0, b1, b2};

    cyprisme::MorphTargetData inflate{};
    inflate.name = "inflate";
    inflate.defaultWeight = 0.0f;

    const float height = 4.0f;
    const float radius = 0.6f;

    for (cyprisme::u32 r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float y = v * height;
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
            const cyprisme::Vec3 radial{std::cos(theta), 0.0f, std::sin(theta)};
            const cyprisme::u32 vid = static_cast<cyprisme::u32>(mesh.positions.size());

            mesh.positions.push_back({radial.x * radius, y, radial.z * radius});
            mesh.normals.push_back(radial);
            mesh.uv0.push_back({u, v});
            mesh.skinBoneIndices.push_back({0, 1, 2, 0});
            mesh.skinBoneWeights.push_back({w0, w1, w2, 0.0f});
            inflate.deltas.push_back({vid, radial * 0.25f, {0.0f, 0.0f, 0.0f}});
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
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i10);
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

    // Bend the upper bones significantly to deform the cylinder
    const float angle = 0.7f;
    const cyprisme::Quat bend1{0.0f, 0.0f, std::sin(angle * 0.5f), std::cos(angle * 0.5f)};
    const cyprisme::Quat bend2{0.0f, 0.0f, std::sin(angle), std::cos(angle)};
    const cyprisme::Mat4 boneMats[3] = {
        cyprisme::Mat4::identity(),
        cyprisme::mat4FromTrs({0.5f, 0.2f, 0.0f}, bend1, {1.0f, 1.0f, 1.0f}),
        cyprisme::mat4FromTrs({1.5f, -0.3f, 0.4f}, bend2, {1.1f, 1.0f, 1.1f}),
    };

    const auto& page = asset.pages[0];
    std::vector<cyprisme::Vec3> deformed(page.vertexCount);
    cyprisme::evaluatePageSkinning(asset, page, boneMats, deformed);

    const float morphWeights[1] = {0.8f};
    cyprisme::applyMorphTargets(asset.morphTargets, morphWeights, deformed);

    const std::size_t mCount = page.meshlets.size();
    std::vector<cyprisme::gpu::GpuMeshletBounds> refBounds(mCount);
    std::vector<cyprisme::Aabb3f> refAabbs(mCount);
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);

    cyprisme::refitMeshletBounds(page, deformed, refBounds, refAabbs, scratch,
                                 cyprisme::CpuBackend::scalar);

    // Every deformed vertex must lie inside its refitted meshlet sphere and AABB!
    for (std::size_t mi = 0; mi < mCount; ++mi) {
        const auto& m = page.meshlets[mi];
        const cyprisme::Vec3 c{refBounds[mi].boundingSphere.x, refBounds[mi].boundingSphere.y,
                               refBounds[mi].boundingSphere.z};
        const float r = refBounds[mi].boundingSphere.w;
        CYPRISME_CHECK(r > 0.0f);
        for (cyprisme::u32 v = 0; v < m.vertexCount; ++v) {
            const cyprisme::u32 pv = page.meshletVertices[m.vertexOffset + v];
            const cyprisme::Vec3& p = deformed[pv];
            CYPRISME_CHECK(cyprisme::length(p - c) <= r + 1e-4f);
            CYPRISME_CHECK(refAabbs[mi].contains(p, 1e-5f));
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
        const cyprisme::Vec3 ax =
            cyprisme::normalizeSafe({std::sin(static_cast<float>(i)), 0.1f, std::cos(static_cast<float>(i))});
        cullInput[i].normalCone = {ax.x, ax.y, ax.z, (i % 3 == 0) ? 0.25f : 1.0f};
    }

    cyprisme::FrustumPlanes frustum{};
    // Box frustum: x in [-6, 6], y in [-5, 5], z in [-15, -1]
    frustum.planes[0] = {1.0f, 0.0f, 0.0f, 6.0f};
    frustum.planes[1] = {-1.0f, 0.0f, 0.0f, 6.0f};
    frustum.planes[2] = {0.0f, 1.0f, 0.0f, 5.0f};
    frustum.planes[3] = {0.0f, -1.0f, 0.0f, 5.0f};
    frustum.planes[4] = {0.0f, 0.0f, -1.0f, -1.0f};
    frustum.planes[5] = {0.0f, 0.0f, 1.0f, 15.0f};
    const cyprisme::Vec3 camPos{0.0f, 0.0f, 0.0f};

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
        std::vector<cyprisme::gpu::GpuMeshletBounds> simdBounds(mCount);
        std::vector<cyprisme::Aabb3f> simdAabbs(mCount);
        cyprisme::refitMeshletBounds(page, deformed, simdBounds, simdAabbs, scratch, backend);
        for (std::size_t mi = 0; mi < mCount; ++mi) {
            CYPRISME_CHECK(std::fabs(simdBounds[mi].boundingSphere.x - refBounds[mi].boundingSphere.x) < 1e-5f);
            CYPRISME_CHECK(std::fabs(simdBounds[mi].boundingSphere.y - refBounds[mi].boundingSphere.y) < 1e-5f);
            CYPRISME_CHECK(std::fabs(simdBounds[mi].boundingSphere.z - refBounds[mi].boundingSphere.z) < 1e-5f);
            CYPRISME_CHECK(std::fabs(simdBounds[mi].boundingSphere.w - refBounds[mi].boundingSphere.w) < 1e-5f);
        }

        std::vector<cyprisme::u8> simdMask(kCullBatch, 0u);
        cyprisme::cullMeshletsBatch(cullInput, frustum, camPos, true, simdMask, backend);
        CYPRISME_CHECK(simdMask == refMask);
    }
}

} // namespace

int main() {
    testSkeletalCookingAndSimdRefitParity();

    if (gFailures != 0) {
        std::fprintf(stderr, "SkeletalDynamicRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("SkeletalDynamicRegression PASSED\n");
    return 0;
}
