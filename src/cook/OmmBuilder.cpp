#include "detail/Trace.h"
#include "cyprisme/cook/OmmBuilder.h"
#include "cyprisme/rt/AccelerationDesc.h"
#include "cyprisme/rt/OpacityMicromap.h"
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <vector>

namespace cyprisme {

namespace {

/// Measures, rasterizes and compacts the OMMs of one triangle list and appends them to `out`.
/// Writes one index per triangle to `outTriangleOmm` (entry index into `out.entries`, or special).
void appendOpacityMicromaps(const u32* indices, std::size_t indexCount, const cyskalyr::Vec2* uvs,
                            std::size_t vertexCount, const AlphaTextureView& tex, int states,
                            int maxLevel, float targetTexelEdge, OmmData& out,
                            i32* outTriangleOmm) {
    const u32 pitch = (tex.rowPitch > 0u) ? tex.rowPitch : (tex.width * tex.pixelStride);
    const std::size_t triCount = indexCount / 3u;

    std::vector<unsigned char> levels(triCount);
    std::vector<unsigned int> sources(triCount);
    std::vector<int> ommIndices(triCount);

    const std::size_t measuredCount = meshopt_opacityMapMeasure(
        levels.data(), sources.data(), ommIndices.data(), indices, triCount * 3u, &uvs[0].x,
        vertexCount, sizeof(cyskalyr::Vec2), tex.width, tex.height, maxLevel, targetTexelEdge);

    std::vector<unsigned int> offsets(measuredCount);
    std::size_t totalBytes = 0;
    for (std::size_t e = 0; e < measuredCount; ++e) {
        offsets[e] = static_cast<unsigned int>(totalBytes);
        totalBytes += meshopt_opacityMapEntrySize(levels[e], states);
    }

    std::vector<unsigned char> rawData(totalBytes, 0u);
    for (std::size_t e = 0; e < measuredCount; ++e) {
        const u32 srcTri = sources[e];
        const u32 i0 = indices[srcTri * 3u + 0u];
        const u32 i1 = indices[srcTri * 3u + 1u];
        const u32 i2 = indices[srcTri * 3u + 2u];
        meshopt_opacityMapRasterize(rawData.data() + offsets[e], levels[e], states, &uvs[i0].x,
                                    &uvs[i1].x, &uvs[i2].x, tex.alphaData, tex.pixelStride, pitch,
                                    tex.width, tex.height);
    }

    const std::size_t compactedCount =
        meshopt_opacityMapCompact(rawData.data(), rawData.size(), levels.data(), offsets.data(),
                                  measuredCount, ommIndices.data(), triCount, states);

    std::size_t compactedBytes = 0;
    if (compactedCount > 0u) {
        const std::size_t last = compactedCount - 1u;
        compactedBytes = static_cast<std::size_t>(offsets[last]) +
                         meshopt_opacityMapEntrySize(levels[last], states);
    }

    const u32 baseEntryOffset = static_cast<u32>(out.entries.size());
    const u32 baseByteOffset = static_cast<u32>(out.micromapArray.size());
    out.micromapArray.insert(out.micromapArray.end(), rawData.begin(),
                             rawData.begin() + static_cast<std::ptrdiff_t>(compactedBytes));
    out.entries.reserve(out.entries.size() + compactedCount);
    for (std::size_t e = 0; e < compactedCount; ++e) {
        out.entries.push_back(
            {static_cast<u32>(levels[e]), baseByteOffset + static_cast<u32>(offsets[e])});
    }
    for (std::size_t t = 0; t < triCount; ++t) {
        const i32 idx = ommIndices[t];
        outTriangleOmm[t] = idx >= 0 ? (idx + static_cast<i32>(baseEntryOffset)) : idx;
    }
}

[[nodiscard]] const AlphaTextureView* usableTexture(
    std::span<const AlphaTextureView> materialAlphaTextures, u32 matIdx) noexcept {
    if (matIdx >= materialAlphaTextures.size()) {
        return nullptr;
    }
    const auto& tex = materialAlphaTextures[matIdx];
    if (!tex.alphaData || tex.width == 0u || tex.height == 0u || tex.pixelStride == 0u) {
        return nullptr;
    }
    return &tex;
}

} // namespace

Result<OmmData> buildOpacityMicromaps(const CleanedMesh& cleaned,
                                      std::span<const AlphaTextureView> materialAlphaTextures,
                                      const OmmBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.OpacityMicromaps");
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
        const AlphaTextureView* tex = usableTexture(materialAlphaTextures, matIdx);
        const u32 triCount = sm.indexCount / 3u;
        if (tex == nullptr || triCount == 0u) {
            continue;
        }
        const u32 firstTri = static_cast<u32>(out.triangleOmmIndices.size());
        out.triangleOmmIndices.resize(firstTri + triCount);
        appendOpacityMicromaps(mesh.indices.data() + sm.firstIndex, triCount * 3u, mesh.uv0.data(),
                               mesh.positions.size(), *tex, states, maxLevel,
                               settings.targetTexelEdge, out,
                               out.triangleOmmIndices.data() + firstTri);
        out.submeshes.push_back({matIdx, firstTri, triCount});
    }

    return out;
}

Result<OmmData> buildOpacityMicromapsForBlas(const CyprismeAsset& asset, u32 targetLodLevel,
                                             std::span<const AlphaTextureView> materialAlphaTextures,
                                             const OmmBuildSettings& settings) {
    CYI_SCOPE("Cyprisme.Cook.BlasOpacityMicromaps");
    BlasBuildOptions opts{};
    opts.includeUv0 = true;
    auto blasRes = buildBlasBuildDesc(asset, targetLodLevel, opts);
    if (!blasRes) {
        return blasRes.status();
    }
    const BlasBuildDesc& blas = blasRes.value();
    if (blas.uv0.size() != blas.positions.size()) {
        return Result<OmmData>::error(StatusCode::InvalidArgument,
                                      "UV0 stream is required for Opacity Micromap cooking");
    }

    const int states = (settings.stateMode == 4u) ? 4 : 2;
    const int maxLevel = static_cast<int>(std::clamp(settings.maxSubdivisionLevel, 0u, 5u));

    OmmData out{};
    out.stateMode = static_cast<u32>(states);
    out.triangleOmmIndices.assign(blas.indices.size() / 3u,
                                  static_cast<i32>(OmmSpecialIndex::Opaque));
    bool any = false;
    for (const auto& slice : blas.geometries) {
        if (!hasFlag(slice.surfaceFlags, SurfaceFlags::AlphaTested)) {
            continue;
        }
        const AlphaTextureView* tex = usableTexture(materialAlphaTextures, slice.materialIndex);
        const u32 triCount = slice.indexCount / 3u;
        if (tex == nullptr || triCount == 0u) {
            continue;
        }
        const u32 firstTri = slice.firstIndex / 3u;
        appendOpacityMicromaps(blas.indices.data() + slice.firstIndex, triCount * 3u,
                               blas.uv0.data(), blas.uv0.size(), *tex, states, maxLevel,
                               settings.targetTexelEdge, out,
                               out.triangleOmmIndices.data() + firstTri);
        out.submeshes.push_back({slice.materialIndex, firstTri, triCount});
        any = true;
    }
    if (!any) {
        out.triangleOmmIndices.clear();
    }
    return out;
}

} // namespace cyprisme
