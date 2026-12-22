#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"

#include <span>
#include <vector>

namespace cyprisme {

struct PageStreamerConfig {
    /// Maximum resident byte budget across all loaded streaming pages (Root Page 0 is always pinned).
    u64 budgetBytes = 64ull * 1024ull * 1024ull;
    /// Maximum new pages scheduled to load per frame.
    u32 maxLoadsPerFrame = 8u;
    /// A planned page that is neither loaded, failed nor cancelled after this many frames is taken for
    /// lost: its place in the budget is free again, and it is planned again if the view needs it.
    u32 loadTimeoutFrames = 600u;
};

struct StreamPlan {
    std::vector<u32> pagesToEvict;
    /// The largest priority first. Each page is given once: from then on it counts in the budget, until
    /// `markPageLoaded`, `markPageFailed` or `markPageLoadCancelled` (see also `loadTimeoutFrames`).
    std::vector<u32> pagesToLoad;
    /// For each of them, its priority as an integer in the same order: `PageLoadRequest::priority`.
    std::vector<u32> loadPriorities;
    /// Pages planned before, not loaded yet, that the view no longer needs. To make room for the others
    /// sooner: `if (loader.cancelPending(page)) streamer.markPageLoadCancelled(page);`.
    std::vector<u32> pagesToCancel;
    /// With the pages being loaded, those of this plan included.
    u64 residentBytes = 0;
    u64 budgetBytes = 0;
};

/// A page that could not be read or decoded.
struct PageFailure {
    u32 pageIndex = 0;
    /// Attempts that failed since the page was last loaded.
    u32 attempts = 0;
    /// Not planned again before this frame.
    u64 nextAttemptFrame = 0;
    /// Why the last one failed.
    Status status = Status::ok();
};

/// Deterministic LRU page residency planner with permanently pinned Root Page 0. A page the view
/// uses this frame is only evicted for a page that matters clearly more on screen.
class PageStreamer {
public:
    explicit PageStreamer(const PageStreamerConfig& config = {}) noexcept;

    void configure(const CyprismeAsset& asset, const PageStreamerConfig& config);

    /// Evictions and loads of one frame, from the two lists `selectDagCut` fills for the view (their
    /// concatenation, for an asset drawn by several views): `requestedPages`, needed and missing, and
    /// `usedPages`, needed and in memory. Without the second, a page drawn at every frame would look
    /// as old as one that left the screen, and would be evicted as soon as the budget is short.
    /// `pagePriorities`: `DagSelectionScratch::pagePriorities`, by page index (their largest values, for
    /// several views). The budget then goes to the largest errors on screen: the missing pages load in
    /// this order, and one may take the place of a page in use whose priority is `kSwapMargin` times
    /// smaller. Without them, pages load in the order of the list and no page in use is evicted: a view
    /// that needs more than the budget keeps the pages that came first, wherever the camera goes.
    [[nodiscard]] StreamPlan planFrame(const CyprismeAsset& asset, std::span<const u32> requestedPages,
                                       std::span<const u32> usedPages, u64 frameIndex,
                                       std::span<const float> pagePriorities = {});

    /// Two pages of nearly the same priority would take each other's place at every move of the camera.
    static constexpr float kSwapMargin = 1.25f;

    void markPageLoaded(u32 pageIndex, u64 byteSize, u64 frameIndex) noexcept;
    void markPageEvicted(u32 pageIndex) noexcept;
    /// The page could not be loaded. It is planned again after 32 frames, then 64, 128... up to 4096: a
    /// damaged page does not keep the disk busy, and one whose disk comes back ends up loaded.
    /// `AsyncPageLoader::applyCompletions` and `applyPlanFromMemory` call it.
    void markPageFailed(u32 pageIndex, const Status& status, u64 frameIndex);
    /// A planned page will not be loaded: it may be planned again at the next frame.
    void markPageLoadCancelled(u32 pageIndex) noexcept;

    /// The pages whose last load failed, for the host to report. Coarser clusters are drawn in their
    /// place. A page leaves the list once loaded.
    [[nodiscard]] const std::vector<PageFailure>& failedPages() const noexcept {
        return failures_;
    }

    [[nodiscard]] bool isPageResident(u32 pageIndex) const noexcept;
    [[nodiscard]] const std::vector<u8>& residencyMask() const noexcept {
        return resident_;
    }
    [[nodiscard]] u64 residentBytes() const noexcept {
        return residentBytes_;
    }
    /// The pages planned and not loaded yet. With `residentBytes()`, never above the budget (but for the
    /// pinned pages, which are always loaded).
    [[nodiscard]] u64 loadingBytes() const noexcept {
        return loadingBytes_;
    }
    [[nodiscard]] u64 budgetBytes() const noexcept {
        return config_.budgetBytes;
    }

    /// Synchronous helper: executes evictions and decodes newly scheduled pages from memory buffer.
    /// A page that cannot be decoded does not stop the others (see `markPageFailed`): the first error is
    /// returned once they are loaded.
    [[nodiscard]] Status applyPlanFromMemory(ByteSpan fileBytes, CyprismeAsset& asset,
                                             const StreamPlan& plan, u64 frameIndex,
                                             bool skipShadingAttributes = false);

private:
    void endLoad(u32 pageIndex) noexcept;

    PageStreamerConfig config_{};
    std::vector<u8> resident_;
    std::vector<u8> pinned_;
    std::vector<u64> pageSizes_;
    std::vector<u64> lastUsedFrame_;
    u64 residentBytes_ = 0;

    // Pages planned and not loaded yet: list, frame of the plan by page, total size.
    std::vector<u32> loadingList_;
    std::vector<u8> loading_;
    std::vector<u64> loadingSince_;
    u64 loadingBytes_ = 0;

    // Per-frame scratch reused across `planFrame` calls (no per-frame O(P) scans or allocations
    // beyond the returned plan).
    std::vector<u32> pinnedList_;
    std::vector<u8> mark_;
    std::vector<u32> missing_;
    std::vector<u32> candidates_;

    std::vector<PageFailure> failures_; ///< few: looked up one by one
};

} // namespace cyprisme
