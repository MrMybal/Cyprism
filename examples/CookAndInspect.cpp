#include "TraceSession.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"

#include <cyskalyr/core/Math.h>

#include <cstdio>

int main() {
    cyprisme::tools::TraceSession traceSession("Cyprisme.Example.CookAndInspect");
    CYI_SCOPE("Cyprisme.Example.CookAndInspect");
    // Build a procedural UV sphere in memory: Cyngine's frame (+Z up), radius 2 m = 200 cm, with
    // triangles wound so that cross(b - a, c - a) points outward.
    cyprisme::RawMesh raw{};
    raw.materials.push_back({"metal", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});

    constexpr cyprisme::u32 kRings = 16;
    constexpr cyprisme::u32 kSectors = 24;
    constexpr float kPi = 3.14159265358979323846f;
    for (cyprisme::u32 r = 0; r <= kRings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(kRings);
        const float phi = v * kPi;
        for (cyprisme::u32 s = 0; s <= kSectors; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(kSectors);
            const float theta = u * 2.0f * kPi;
            const cyskalyr::Vec3 n{cyskalyr::cos(theta) * cyskalyr::sin(phi),
                                   cyskalyr::sin(theta) * cyskalyr::sin(phi), cyskalyr::cos(phi)};
            raw.positions.push_back(n * 200.0f);
            raw.normals.push_back(n);
            raw.uv0.push_back({u, v});
        }
    }
    const cyprisme::u32 stride = kSectors + 1u;
    for (cyprisme::u32 r = 0; r < kRings; ++r) {
        for (cyprisme::u32 s = 0; s < kSectors; ++s) {
            const cyprisme::u32 a = r * stride + s;
            const cyprisme::u32 b = (r + 1u) * stride + s;
            const cyprisme::u32 c = (r + 1u) * stride + s + 1u;
            const cyprisme::u32 d = r * stride + s + 1u;
            if (r > 0) {
                raw.indices.insert(raw.indices.end(), {a, b, d});
            }
            if (r + 1u < kRings) {
                raw.indices.insert(raw.indices.end(), {b, c, d});
            }
        }
    }

    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.buildCollisionProxy = true;
    auto cookRes = cyprisme::cookMesh(raw, settings);
    if (!cookRes) {
        std::fprintf(stderr, "Cook failed: %s\n", cookRes.status().message.c_str());
        return 1;
    }

    auto binRes = cyprisme::writeCyprismeToMemory(cookRes.value().asset);
    if (!binRes) {
        std::fprintf(stderr, "Serialize failed: %s\n", binRes.status().message.c_str());
        return 1;
    }

    auto loadRes = cyprisme::readCyprismeFromMemory(binRes.value());
    if (!loadRes) {
        std::fprintf(stderr, "Read failed: %s\n", loadRes.status().message.c_str());
        return 1;
    }

    const auto& asset = loadRes.value();
    std::printf("CookAndInspect: format=%u.%u hash=0x%016llx pages=%zu meshlets=%llu maxLod=%u\n",
                asset.formatMajor, asset.formatMinor,
                static_cast<unsigned long long>(asset.contentHash64), asset.pages.size(),
                static_cast<unsigned long long>(asset.totalResidentMeshlets()), asset.maxLodLevel);
    return 0;
}
