#include "cyprisme/cook/OmmBuilder.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <vector>

namespace cyprisme {

Result<OmmData> buildOpacityMicromaps(const CleanedMesh& cleaned,
                                      std::span<const AlphaTextureView> materialAlphaTextures,
                                      const OmmBuildSettings& settings) {
    const auto& mesh = cleaned.mesh;
    if (mesh.positions.empty() || mesh.indices.empty()) {
        return Result<OmmData>::error(StatusCode::EmptyInput, "CleanedMesh is empty");
    }
    if (mesh.uv0.size() != mesh.positions.size()) {
        return Result<OmmData>::error(StatusCode::InvalidArgument,
                                      "UV0 stream is required for Opacity Micromap cooking");
    }

    const int states = (settings.stateMode == 4u) ? 4 : 2;
    const int maxLevel = static_cast<int>(std::clamp(settings.maxSubdivisionLevel, 0u, 5u));

    OmmData out{};
    out.stateMode = static_cast<u32>(states);

    for (const auto& sm : mesh.submeshes) {
        const u32 matIdx = sm.materialIndex < mesh.materials.size() ? sm.materialIndex : 0u;
        const SurfaceFlags sf = mesh.materials[matIdx].flags;
        if (!hasFlag(sf, SurfaceFlags::AlphaTested)) {
            continue;
        }
        if (matIdx >= materialAlphaTextures.size()) {
            continue;
        }
        const auto& tex = materialAlphaTextures[matIdx];
        if (!tex.alphaData || tex.width == 0u || tex.height == 0u || tex.pixelStride == 0u) {
            continue;
        }
        const u32 pitch = (tex.rowPitch > 0u) ? tex.rowPitch : (tex.width * tex.pixelStride);
        const u32 triCount = sm.indexCount / 3u;
        if (triCount == 0u) {
            continue;
        }

        const u32* subIndices = mesh.indices.data() + sm.firstIndex;

        std::vector<unsigned char> levels(triCount);
        std::vector<unsigned int> sources(triCount);
        std::vector<int> ommIndices(triCount);

        const std::size_t measuredCount = meshopt_opacityMapMeasure(
            levels.data(), sources.data(), ommIndices.data(), subIndices, sm.indexCount,
            &mesh.uv0[0].x, mesh.positions.size(), sizeof(Vec2), tex.width, tex.height, maxLevel,
            settings.targetTexelEdge);

        std::vector<unsigned int> offsets(measuredCount);
        std::size_t totalBytes = 0;
        for (std::size_t e = 0; e < measuredCount; ++e) {
            offsets[e] = static_cast<unsigned int>(totalBytes);
            totalBytes += meshopt_opacityMapEntrySize(levels[e], states);
        }

        std::vector<unsigned char> rawData(totalBytes, 0u);
        for (std::size_t e = 0; e < measuredCount; ++e) {
            const u32 srcTri = sources[e];
            const u32 i0 = subIndices[srcTri * 3u + 0u];
            const u32 i1 = subIndices[srcTri * 3u + 1u];
            const u32 i2 = subIndices[srcTri * 3u + 2u];
            meshopt_opacityMapRasterize(rawData.data() + offsets[e], levels[e], states,
                                        &mesh.uv0[i0].x, &mesh.uv0[i1].x, &mesh.uv0[i2].x,
                                        tex.alphaData, tex.pixelStride, pitch, tex.width,
                                        tex.height);
        }

        const std::size_t compactedCount = meshopt_opacityMapCompact(
            rawData.data(), rawData.size(), levels.data(), offsets.data(), measuredCount,
            ommIndices.data(), triCount, states);

        std::size_t compactedBytes = 0;
        if (compactedCount > 0u) {
            const std::size_t last = compactedCount - 1u;
            compactedBytes = static_cast<std::size_t>(offsets[last]) +
                             meshopt_opacityMapEntrySize(levels[last], states);
        }

        const u32 baseEntryOffset = static_cast<u32>(out.entries.size());
        const u32 baseByteOffset = static_cast<u32>(out.micromapArray.size());
        const u32 firstTri = static_cast<u32>(out.triangleOmmIndices.size());

        out.micromapArray.insert(out.micromapArray.end(), rawData.begin(),
                                 rawData.begin() + static_cast<std::ptrdiff_t>(compactedBytes));

        out.entries.reserve(out.entries.size() + compactedCount);
        for (std::size_t e = 0; e < compactedCount; ++e) {
            out.entries.push_back(
                {static_cast<u32>(levels[e]), baseByteOffset + static_cast<u32>(offsets[e])});
        }

        out.triangleOmmIndices.reserve(out.triangleOmmIndices.size() + triCount);
        for (u32 t = 0; t < triCount; ++t) {
            const i32 idx = ommIndices[t];
            out.triangleOmmIndices.push_back(idx >= 0 ? (idx + static_cast<i32>(baseEntryOffset))
                                                      : idx);
        }

        out.submeshes.push_back({matIdx, firstTri, triCount});
    }

    return out;
}

} // namespace cyprisme
