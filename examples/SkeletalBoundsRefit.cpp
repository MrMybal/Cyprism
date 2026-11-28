#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"

#include <cmath>
#include <cstdio>
#include <vector>

int main() {
    cyprisme::RawMesh cyl{};
    cyl.materials.push_back({"character", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    cyl.skeleton = {
        {"root", -1, cyprisme::Mat4::identity(), cyprisme::Mat4::identity()},
        {"upper", 0, cyprisme::Mat4::translation({0.0f, -1.0f, 0.0f}),
         cyprisme::Mat4::translation({0.0f, 1.0f, 0.0f})},
    };
    constexpr cyprisme::u32 kRings = 12, kSectors = 12;
    constexpr float kPi = 3.14159265358979323846f;
    for (cyprisme::u32 r = 0; r <= kRings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(kRings);
        for (cyprisme::u32 s = 0; s < kSectors; ++s) {
            const float th = static_cast<float>(s) / static_cast<float>(kSectors) * 2.0f * kPi;
            cyl.positions.push_back({std::cos(th) * 0.4f, v * 2.0f, std::sin(th) * 0.4f});
            cyl.skinBoneIndices.push_back({0, 1, 0, 0});
            cyl.skinBoneWeights.push_back({1.0f - v, v, 0.0f, 0.0f});
        }
    }
    for (cyprisme::u32 r = 0; r < kRings; ++r) {
        for (cyprisme::u32 s = 0; s < kSectors; ++s) {
            const cyprisme::u32 ns = (s + 1u) % kSectors;
            const cyprisme::u32 a = r * kSectors + s, b = (r + 1u) * kSectors + s;
            const cyprisme::u32 c = (r + 1u) * kSectors + ns, d = r * kSectors + ns;
            cyl.indices.insert(cyl.indices.end(), {a, b, c, a, c, d});
        }
    }

    cyprisme::CookSettings cfg{};
    cfg.dynamicPositions = true;
    auto cooked = cyprisme::cookMesh(cyl, cfg);
    if (!cooked) return 1;

    const auto& asset = cooked.value().asset;
    const auto& page = asset.pages[0];

    const cyprisme::Mat4 pose[2] = {
        cyprisme::Mat4::identity(),
        cyprisme::mat4FromTrs({0.3f, 0.1f, 0.0f}, cyprisme::Quat::identity(), {1.0f, 1.0f, 1.0f}),
    };
    std::vector<cyprisme::Vec3> deformed(page.vertexCount);
    cyprisme::evaluatePageSkinning(asset, page, pose, deformed);

    std::vector<cyprisme::gpu::GpuMeshletBounds> bounds(page.meshlets.size());
    std::vector<cyprisme::Aabb3f> aabbs(page.meshlets.size());
    cyprisme::DynamicRefitScratch scratch;
    scratch.reserveForMaxMeshletVertices(256);

    const auto backend = cyprisme::resolveBackend(cyprisme::CpuBackend::automatic);
    cyprisme::refitMeshletBounds(page, deformed, bounds, aabbs, scratch, backend);

    std::printf("SkeletalBoundsRefit (%s): refitted %zu meshlets (first sphere r=%.3f)\n",
                cyprisme::backendName(backend), bounds.size(),
                bounds.empty() ? 0.0f : bounds[0].boundingSphere.w);
    return 0;
}
