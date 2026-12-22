#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"

#include <string_view>
#include <vector>

namespace cyprisme {

enum class DebugColorMode : u8 {
    Meshlets = 0,
    LodLevel = 1,
    CollisionProxy = 2,
    VisibilityProxy = 3,
};

struct DebugGlbExportOptions {
    DebugColorMode mode = DebugColorMode::Meshlets;
    /// When `mode == Meshlets` or `LodLevel`, optional LOD filter: the whole surface at that level
    /// (`isNodeAtLod`; past the last level, the last one). `kInvalidId` exports every resident cluster.
    u32 filterLodLevel = kInvalidId;
};

/// Exports a colorized glTF 2.0 binary (`.glb`) with `POSITION` + `COLOR_0` for inspection in Cy3DView/Blender.
[[nodiscard]] Result<std::vector<u8>> exportDebugGlbToMemory(
    const CyprismeAsset& asset, const DebugGlbExportOptions& options = {});

/// Exports a colorized glTF 2.0 binary (`.glb`) to disk. Replaces the file whole, as `writeCyprismeToFile`.
[[nodiscard]] Status exportDebugGlbToFile(const CyprismeAsset& asset, std::string_view filePath,
                                          const DebugGlbExportOptions& options = {});

} // namespace cyprisme
