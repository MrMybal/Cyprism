#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/Cooker.h"

#include <span>
#include <vector>

namespace cyprisme {

struct BatchCookOptions {
    /// Number of worker threads (0 = auto-detect hardware concurrency, 1 = single-threaded).
    /// Output is guaranteed bit-for-bit identical regardless of thread count.
    u32 workerThreads = 0;
};

struct BatchCookItemResult {
    u32 inputIndex = 0;
    Status status = Status::ok();
    CookedResult cooked{};
};

/// Deterministically cooks a batch of independent `RawMesh` inputs in parallel.
/// Results are returned in exact input order `[0 .. inputs.size() - 1]`.
[[nodiscard]] std::vector<BatchCookItemResult> cookMeshBatch(
    std::span<const RawMesh> inputs, const CookSettings& settings = {},
    const BatchCookOptions& batchOptions = {});

} // namespace cyprisme
