#include "TraceSession.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"

#include <cyskalyr/core/Math.h>

#include <cstdio>
#include <vector>

int main() {
    cyprisme::tools::TraceSession traceSession("Cyprisme.Example.SkeletalRefit");
    CYI_SCOPE("Cyprisme.Example.SkeletalRefit");
    cyprisme::RawMesh cyl{};
    cyl.materials.push_back({"character", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    cyl.skeleton = {
        {"root", -1, cyskalyr::Mat4::identity(), cyskalyr::Mat4::identity()},
        {"upper", 0, cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, -100.0f}),
         cyskalyr::Mat4::fromTranslation({0.0f, 0.0f, 100.0f})},
    };
    constexpr cyprisme::u32 kRings = 12, kSectors = 12;
    constexpr float kPi = 3.14159265358979323846f;
    for (cyprisme::u32 r = 0; r <= kRings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(kRings);
        for (cyprisme::u32 s = 0; s < kSectors; ++s) {
            const float th = static_cast<float>(s) / static_cast<float>(kSectors) * 2.0f * kPi;
            cyl.positions.push_back({cyskalyr::cos(th) * 40.0f, cyskalyr::sin(th) * 40.0f, v * 200.0f});
            cyl.skinBoneIndices.push_back({0, 1, 0, 0});
            cyl.skinBoneWeights.push_back({1.0f - v, v, 0.0f, 0.0f});
        }
    }
    for (cyprisme::u32 r = 0; r < kRings; ++r) {
        for (cyprisme::u32 s = 0; s < kSectors; ++s) {
            const cyprisme::u32 ns = (s + 1u) % kSectors;
            const cyprisme::u32 a = r * kSectors + s, b = (r + 1u) * kSectors + s;
            const cyprisme::u32 c = (r + 1u) * kSectors + ns, d = r * kSectors + ns;
            cyl.indices.insert(cyl.indices.end(), {a, c, b, a, d, c});
        }
    }

    cyprisme::CookSettings cfg{};
    cfg.dynamicPositions = true;
    auto cooked = cyprisme::cookMesh(cyl, cfg);
    if (!cooked) return 1;

    const auto& asset = cooked.value().asset;
    const auto& page = asset.pages[0];

    const cyskalyr::Mat4 pose[2] = {
        cyskalyr::Mat4::identity(),
        cyskalyr::Mat4::fromTRS({30.0f, 0.0f, 10.0f}, cyskalyr::normalizeOr(cyskalyr::Quat::identity(), cyskalyr::Quat::identity(), 1.0e-10f), {1.0f, 1.0f, 1.0f}),
    };
    std::vector<cyskalyr::Vec3> deformed(page.vertexCount);
    cyprisme::evaluatePageSkinning(asset, page, pose, deformed);

    std::vector<cyprisme::gpu::GpuMeshletBounds> bounds(page.meshlets.size());
    std::vector<cyskalyr::Aabb> aabbs(page.meshlets.size());
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);

    cyprisme::refitMeshletBounds(page, deformed, bounds, aabbs, scratch);

    std::printf("SkeletalBoundsRefit: refitted %zu meshlets (first sphere r=%.1f cm)\n", bounds.size(),
                bounds.empty() ? 0.0f : bounds[0].boundingSphere.w);
    return 0;
}
