#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/runtime/Asset.h"

#include <span>

namespace cyprisme {

/// Non-owning view over an 8-bit UNORM alpha channel for a single material slot.
struct AlphaTextureView {
    /// Pointer to the first pixel's alpha byte (e.g., `&rgba[3]` for RGBA8).
    const u8* alphaData = nullptr;
    u32 width = 0;
    u32 height = 0;
    /// Byte distance between horizontally adjacent pixels (e.g., 4 for RGBA8, 1 for R8).
    u32 pixelStride = 1;
    /// Byte distance between consecutive rows (e.g., `width * pixelStride`).
    u32 rowPitch = 0;
};

struct OmmBuildSettings {
    /// 2 for 2-state (opaque/transparent) or 4 for 4-state (includes unknown states).
    u32 stateMode = 2;
    /// Maximum subdivision level in [0..5] (4^level micro-triangles per triangle).
    u32 maxSubdivisionLevel = 3;
    /// Adaptive texel edge target (0 = always use maxSubdivisionLevel).
    float targetTexelEdge = 2.0f;
};

/// Cooks compacted Opacity Micromap (OMM) data for `SurfaceFlags::AlphaTested` submeshes
/// using `meshoptimizer` OMM measure/rasterize/compact APIs.
/// `materialAlphaTextures` is indexed by `materialIndex`; null entries are skipped.
/// Alpha at or above the material's `alphaCutoff` is opaque, as for a rasterized alpha test.
/// NOTE: triangles are indexed in the cleaned SOURCE order, which is not the order (nor the corner
/// rotation) of cooked meshlets/BLAS geometry. For ray tracing use `buildOpacityMicromapsForBlas`.
[[nodiscard]] Result<OmmData> buildOpacityMicromaps(
    const CleanedMesh& cleaned, std::span<const AlphaTextureView> materialAlphaTextures,
    const OmmBuildSettings& settings = {});

/// Cooks OMMs in the exact triangle and corner order of `buildBlasBuildDesc(asset, lod)`.
/// `triangleOmmIndices` covers every BLAS triangle: the slices that are not measured are
/// `OmmSpecialIndex::Opaque` when their material is opaque (`SurfaceFlags::Opaque`, neither
/// alpha-tested nor translucent), else `UnknownOpaque` (translucent, or alpha-tested without a texture:
/// their any-hit shader must run); one `OmmSubmeshRange` per alpha-tested BLAS geometry slice, whose
/// `firstTriangle` is both the offset into `triangleOmmIndices` and the BLAS triangle index
/// (`slice.firstIndex / 3`). Requires resident pages with UV0.
[[nodiscard]] Result<OmmData> buildOpacityMicromapsForBlas(
    const CyprismeAsset& asset, u32 targetLodLevel,
    std::span<const AlphaTextureView> materialAlphaTextures, const OmmBuildSettings& settings = {});

} // namespace cyprisme
