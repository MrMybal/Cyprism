#include "detail/Trace.h"
#include "cyprisme/cook/OmmBuilder.h"
#include "cyprisme/rt/AccelerationDesc.h"
#include "cyprisme/rt/OpacityMicromap.h"
#include "detail/MeshoptApi.h"

#include <algorithm>
#include <vector>

namespace cyprisme {

namespace {

/// The alpha of a texture for a material cutoff. meshoptimizer cuts at 0.5: an affine map brings the
/// cutoff there. It never clips (its slope is at most 1), so the interpolation between two texels
/// crosses 0.5 where the original crosses the cutoff, and every texel stays on its side: at or above
/// the cutoff is opaque, as glTF and an alpha test say. For a cutoff of 0.5 it is the texture itself.
class CutoffAlpha {
public:
    CutoffAlpha(const AlphaTextureView& tex, float cutoff) : view_(tex) {
        if (view_.rowPitch == 0u) {
            view_.rowPitch = tex.width * tex.pixelStride;
        }
        if (cutoff == 0.5f || !cyskalyr::isFinite(cutoff)) {
            return;
        }
        const double c = std::clamp(static_cast<double>(cutoff), -1.0, 2.0) * 255.0;
        const double slope = 127.5 / std::max(c, 255.0 - c);
        u8 table[256];
        for (int a = 0; a < 256; ++a) {
            const double d = static_cast<double>(a) - c;
            table[a] = static_cast<u8>(d >= 0.0 ? std::min(128 + static_cast<int>(d * slope), 255)
                                                : std::max(127 - static_cast<int>(-d * slope), 0));
        }
        texels_.resize(static_cast<std::size_t>(tex.width) * tex.height);
        for (u32 y = 0; y < tex.height; ++y) {
            const u8* row = view_.alphaData + static_cast<std::size_t>(y) * view_.rowPitch;
            for (u32 x = 0; x < tex.width; ++x) {
                texels_[static_cast<std::size_t>(y) * tex.width + x] =
                    table[row[static_cast<std::size_t>(x) * tex.pixelStride]];
            }
        }
        view_ = {texels_.data(), tex.width, tex.height, 1u, tex.width};
    }
    CutoffAlpha(const CutoffAlpha&) = delete;
    CutoffAlpha& operator=(const CutoffAlpha&) = delete;

    [[nodiscard]] const AlphaTextureView& view() const noexcept { return view_; }

private:
    AlphaTextureView view_;
    std::vector<u8> texels_;
};

/// Measures, rasterizes and compacts the OMMs of one triangle list and appends them to `out`.
/// Writes one index per triangle to `outTriangleOmm` (entry index into `out.entries`, or special).
void appendOpacityMicromaps(const u32* indices, std::size_t indexCount, const cyskalyr::Vec2* uvs,
                            std::size_t vertexCount, const AlphaTextureView& source,
                            float alphaCutoff, int states, int maxLevel, float targetTexelEdge,
                            OmmData& out, i32* outTriangleOmm) {
    const CutoffAlpha alpha(source, alphaCutoff);
    const AlphaTextureView& tex = alpha.view();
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
                                    &uvs[i1].x, &uvs[i2].x, tex.alphaData, tex.pixelStride, tex.rowPitch,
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
                               mesh.positions.size(), *tex, mesh.materials[matIdx].alphaCutoff,
                               states, maxLevel,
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
    // Without a measure, only an opaque material is known to be opaque. Everything else is unknown:
    // rays run the any-hit shader (or count it opaque when the host forces two states).
    out.triangleOmmIndices.assign(blas.indices.size() / 3u,
                                  static_cast<i32>(OmmSpecialIndex::UnknownOpaque));
    bool any = false;
    for (const auto& slice : blas.geometries) {
        if (slice.isOpaque()) {
            const auto first = out.triangleOmmIndices.begin() + static_cast<std::ptrdiff_t>(slice.firstIndex / 3u);
            std::fill(first, first + static_cast<std::ptrdiff_t>(slice.indexCount / 3u),
                      static_cast<i32>(OmmSpecialIndex::Opaque));
        }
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
                               blas.uv0.data(), blas.uv0.size(), *tex,
                               slice.materialIndex < asset.materials.size()
                                   ? asset.materials[slice.materialIndex].alphaCutoff
                                   : 0.5f,
                               states, maxLevel,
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
