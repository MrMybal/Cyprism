#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/runtime/Asset.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace cyprisme {

struct WriteOptions {
    /// Vertex compression level passed to meshoptimizer [0..3], default 2.
    int vertexCompressionLevel = 2;
    /// Worker threads for per-page stream encoding (0 = hardware concurrency). The written bytes
    /// are identical for any value.
    u32 workerThreadCount = 0;
};

/// Deterministically serializes a `CyprismeAsset` into the binary `.cyprisme` v1 format.
[[nodiscard]] Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                                            const WriteOptions& options = {});

/// Deterministically writes a `CyprismeAsset` to a `.cyprisme` file on disk.
[[nodiscard]] Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                                         const WriteOptions& options = {});

} // namespace cyprisme
