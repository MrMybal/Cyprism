#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"

#include <vector>

namespace cyprisme {

struct PageStreamerConfig {
    /// Maximum resident byte budget across all loaded streaming pages (Root Page 0 is always pinned).
    u64 budgetBytes = 64ull * 1024ull * 1024ull;
    /// Maximum new pages scheduled to load per frame.
    u32 maxLoadsPerFrame = 8u;
};

struct StreamPlan {
    std::vector<u32> pagesToEvict;
    std::vector<u32> pagesToLoad;
    u64 residentBytes = 0;
    u64 budgetBytes = 0;
};

/// Deterministic LRU page residency planner with permanently pinned Root Page 0.
class PageStreamer {
public:
    explicit PageStreamer(const PageStreamerConfig& config = {}) noexcept;

    void configure(const CyprismeAsset& asset, const PageStreamerConfig& config);

    [[nodiscard]] StreamPlan planFrame(const CyprismeAsset& asset,
                                       const std::vector<u32>& requestedPages, u64 frameIndex);

    void markPageLoaded(u32 pageIndex, u64 byteSize, u64 frameIndex) noexcept;
    void markPageEvicted(u32 pageIndex) noexcept;

    [[nodiscard]] bool isPageResident(u32 pageIndex) const noexcept;
    [[nodiscard]] const std::vector<u8>& residencyMask() const noexcept {
        return resident_;
    }
    [[nodiscard]] u64 residentBytes() const noexcept {
        return residentBytes_;
    }
    [[nodiscard]] u64 budgetBytes() const noexcept {
        return config_.budgetBytes;
    }

    /// Synchronous helper: executes evictions and decodes newly scheduled pages from memory buffer.
    [[nodiscard]] Status applyPlanFromMemory(ByteSpan fileBytes, CyprismeAsset& asset,
                                             const StreamPlan& plan, u64 frameIndex,
                                             bool skipShadingAttributes = false);

private:
    PageStreamerConfig config_{};
    std::vector<u8> resident_;
    std::vector<u8> pinned_;
    std::vector<u64> pageSizes_;
    std::vector<u64> lastUsedFrame_;
    u64 residentBytes_ = 0;

    // Per-frame scratch reused across `planFrame` calls (no per-frame O(P) scans or allocations
    // beyond the returned plan).
    std::vector<u32> pinnedList_;
    std::vector<u8> mark_;
    std::vector<u32> missing_;
    std::vector<u32> candidates_;
};

} // namespace cyprisme
