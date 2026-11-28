#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

/// Special OMM triangle indices matching VK_EXT_opacity_micromap / DXR OMM conventions.
enum class OmmSpecialIndex : i32 {
    Transparent = -1,
    Opaque = -2,
    UnknownTransparent = -3,
    UnknownOpaque = -4,
};

/// API-agnostic Opacity Micromap (OMM) build descriptor for `Cyveyl` (zero GPU headers).
struct OmmBuildDesc {
    u32 stateMode = 2; // 2 (TwoState) or 4 (FourState)
    u32 totalEntries = 0;
    u32 totalTriangles = 0;
    u32 specialOpaqueTriangles = 0;
    u32 specialTransparentTriangles = 0;
    const u8* micromapArrayData = nullptr;
    std::size_t micromapArraySize = 0;
    std::vector<OmmEntryDesc> entries;
    std::vector<i32> triangleOmmIndices;
    std::vector<OmmSubmeshRange> submeshes;
};

/// Builds a lightweight API-agnostic OMM descriptor view from `asset.ommData`.
[[nodiscard]] Result<OmmBuildDesc> buildOmmBuildDesc(const CyprismeAsset& asset);

} // namespace cyprisme
