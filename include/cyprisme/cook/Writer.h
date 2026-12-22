#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/CookJobs.h"
#include "cyprisme/runtime/Asset.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace cyprisme {

struct WriteOptions {
    /// Vertex compression level passed to meshoptimizer [0..3], default 2.
    int vertexCompressionLevel = 2;
    /// Workers for per-page stream encoding (0 = every lane of `jobs`, or the hardware
    /// concurrency). The written bytes are identical for any value.
    u32 workerThreadCount = 0;
    /// Runs the parallel loops (see ICookJobs). Null: a CookThreadPool created for this call when
    /// more than one worker is wanted. The host's own jobs mean Cyprisme creates no thread.
    ICookJobs* jobs = nullptr;
};

/// Deterministically serializes a `CyprismeAsset` into the binary `.cyprisme` format.
/// The asset must be whole: `InvalidArgument` when it was read in part (`ReadOptions`) and what is
/// missing would be lost (pages of its table, skipped sections, skipped shading attributes).
[[nodiscard]] Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                                            const WriteOptions& options = {});

/// Deterministically writes a `CyprismeAsset` to a `.cyprisme` file on disk (see `writeCyprismeToMemory`).
/// The file is written beside `filePath`, then takes its place: it is never seen incomplete, and the one
/// that was there stays when the writing fails or is stopped. On Windows, a file that a page backend has
/// open cannot be replaced (`IoError`).
[[nodiscard]] Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                                         const WriteOptions& options = {});

} // namespace cyprisme
