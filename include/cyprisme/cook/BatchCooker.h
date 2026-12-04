#pragma once

#include "cyprisme/core/Status.h"
#include "cyprisme/cook/Cooker.h"

#include <span>
#include <vector>

namespace cyprisme {

struct BatchCookOptions {
    /// Meshes cooked at the same time (0 = every lane of `CookSettings::jobs`, or the hardware
    /// concurrency; 1 = one after the other). Output is bit-for-bit identical for any value.
    /// Without `CookSettings::jobs`, the batch creates one CookThreadPool, shared by every mesh.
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
