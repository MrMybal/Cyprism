#include "detail/Trace.h"
#include "cyprisme/runtime/PageStreamer.h"
#include "cyprisme/runtime/Reader.h"

#include <algorithm>

namespace cyprisme {

PageStreamer::PageStreamer(const PageStreamerConfig& config) noexcept : config_(config) {}

void PageStreamer::configure(const CyprismeAsset& asset, const PageStreamerConfig& config) {
    config_ = config;
    const std::size_t pageCount = asset.pageTable.size();
    resident_.assign(pageCount, 0u);
    pinned_.assign(pageCount, 0u);
    pageSizes_.assign(pageCount, 0u);
    lastUsedFrame_.assign(pageCount, 0u);
    residentBytes_ = 0;

    for (const auto& desc : asset.pageTable) {
        if (desc.pageIndex < pageCount) {
            const u64 estSize = desc.uncompressedSize > 0u ? desc.uncompressedSize
                                                           : std::max<u64>(desc.compressedSize, 1u);
            pageSizes_[desc.pageIndex] = estSize;
            if (desc.isRootPage() || desc.pageIndex == 0u) {
                pinned_[desc.pageIndex] = 1u;
            }
        }
    }

    for (const auto& p : asset.pages) {
        if (p.pageIndex < pageCount && resident_[p.pageIndex] == 0u) {
            resident_[p.pageIndex] = 1u;
            residentBytes_ += pageSizes_[p.pageIndex];
        }
    }

    pinnedList_.clear();
    for (u32 pi = 0; pi < static_cast<u32>(pageCount); ++pi) {
        if (pinned_[pi] != 0u) {
            pinnedList_.push_back(pi);
        }
    }
    mark_.assign(pageCount, 0u);
    missing_.clear();
    candidates_.clear();
}

StreamPlan PageStreamer::planFrame(const CyprismeAsset& asset, std::span<const u32> requestedPages,
                                   std::span<const u32> usedPages, u64 frameIndex) {
    CYI_SCOPE("Cyprisme.Streaming.PlanFrame");
    CYI_VALUE_SET(trace::requestedPages, requestedPages.size());
    CYI_VALUE_SET(trace::residentBytes, residentBytes_);
    (void)asset;
    StreamPlan plan{};
    plan.budgetBytes = config_.budgetBytes;
    const std::size_t pageCount = resident_.size();
    if (mark_.size() != pageCount) {
        mark_.assign(pageCount, 0u);
    }

    // Touch used, requested and pinned pages so LRU stays fresh.
    for (u32 pi : pinnedList_) {
        lastUsedFrame_[pi] = frameIndex;
    }
    for (u32 pi : usedPages) {
        if (pi < pageCount) {
            lastUsedFrame_[pi] = frameIndex;
        }
    }

    // Missing pages: non-resident pinned pages first (descending index, as before), then the
    // requested pages in request order. Deduplicated with a reusable bitmap (O(requests)).
    missing_.clear();
    for (u32 pi : requestedPages) {
        if (pi >= pageCount) {
            continue;
        }
        lastUsedFrame_[pi] = frameIndex;
        if (resident_[pi] == 0u && mark_[pi] == 0u) {
            mark_[pi] = 1u;
            missing_.push_back(pi);
        }
    }
    std::size_t pinnedFront = 0;
    for (auto it = pinnedList_.rbegin(); it != pinnedList_.rend(); ++it) {
        const u32 pi = *it;
        if (resident_[pi] == 0u && mark_[pi] == 0u) {
            mark_[pi] = 1u;
            missing_.push_back(pi);
            ++pinnedFront;
        }
    }
    if (pinnedFront > 0u) {
        std::rotate(missing_.begin(), missing_.end() - static_cast<std::ptrdiff_t>(pinnedFront),
                    missing_.end());
    }
    for (u32 pi : missing_) {
        mark_[pi] = 0u;
    }

    // Eviction candidates, built lazily once per frame: resident, unpinned and not used this frame,
    // in LRU order (oldest first, lowest index on ties, i.e. the previous scan order).
    bool candidatesBuilt = false;
    std::size_t cursor = 0;
    u64 candidateBytes = 0;
    const auto buildCandidates = [&]() {
        candidates_.clear();
        for (u32 cand = 0; cand < static_cast<u32>(pageCount); ++cand) {
            if (resident_[cand] != 0u && pinned_[cand] == 0u &&
                lastUsedFrame_[cand] < frameIndex) {
                candidates_.push_back(cand);
                candidateBytes += pageSizes_[cand];
            }
        }
        std::sort(candidates_.begin(), candidates_.end(), [this](u32 a, u32 b) {
            return lastUsedFrame_[a] != lastUsedFrame_[b] ? lastUsedFrame_[a] < lastUsedFrame_[b]
                                                          : a < b;
        });
        candidatesBuilt = true;
    };

    u64 projectedBytes = residentBytes_;
    u32 scheduledLoads = 0;

    for (u32 pi : missing_) {
        if (scheduledLoads >= config_.maxLoadsPerFrame) {
            break;
        }
        const u64 neededBytes = pageSizes_[pi];
        const bool pinned = pinned_[pi] != 0u;

        if (projectedBytes + neededBytes > config_.budgetBytes) {
            if (!candidatesBuilt) {
                buildCandidates();
            }
            // Only evict when the evictions actually make room for this page (pinned pages are
            // always loaded, so they evict as much as they can). Avoids thrashing resident pages
            // for a page that would not fit anyway.
            const u64 reachable = projectedBytes >= candidateBytes ? projectedBytes - candidateBytes
                                                                   : 0u;
            if (!pinned && reachable + neededBytes > config_.budgetBytes) {
                continue;
            }
            while (projectedBytes + neededBytes > config_.budgetBytes &&
                   cursor < candidates_.size()) {
                const u32 victim = candidates_[cursor++];
                plan.pagesToEvict.push_back(victim);
                const u64 sz = pageSizes_[victim];
                candidateBytes -= sz;
                projectedBytes = (projectedBytes >= sz) ? (projectedBytes - sz) : 0u;
            }
        }

        if (pinned || projectedBytes + neededBytes <= config_.budgetBytes) {
            plan.pagesToLoad.push_back(pi);
            projectedBytes += neededBytes;
            ++scheduledLoads;
        }
    }

    plan.residentBytes = projectedBytes;
    return plan;
}

void PageStreamer::markPageLoaded(u32 pageIndex, u64 byteSize, u64 frameIndex) noexcept {
    if (pageIndex >= resident_.size()) {
        return;
    }
    if (resident_[pageIndex] == 0u) {
        resident_[pageIndex] = 1u;
        if (byteSize > 0u) {
            pageSizes_[pageIndex] = byteSize;
        }
        residentBytes_ += pageSizes_[pageIndex];
    }
    lastUsedFrame_[pageIndex] = frameIndex;
}

void PageStreamer::markPageEvicted(u32 pageIndex) noexcept {
    if (pageIndex >= resident_.size() || pinned_[pageIndex] != 0u) {
        return;
    }
    if (resident_[pageIndex] != 0u) {
        resident_[pageIndex] = 0u;
        residentBytes_ = (residentBytes_ >= pageSizes_[pageIndex])
                             ? (residentBytes_ - pageSizes_[pageIndex])
                             : 0u;
    }
}

bool PageStreamer::isPageResident(u32 pageIndex) const noexcept {
    return pageIndex < resident_.size() && resident_[pageIndex] != 0u;
}

Status PageStreamer::applyPlanFromMemory(ByteSpan fileBytes, CyprismeAsset& asset,
                                         const StreamPlan& plan, u64 frameIndex,
                                         bool skipShadingAttributes) {
    CYI_SCOPE("Cyprisme.Streaming.ApplyPlan");
    // Single compaction pass for all evictions (instead of one erase/remove per evicted page).
    if (!plan.pagesToEvict.empty()) {
        if (mark_.size() != resident_.size()) {
            mark_.assign(resident_.size(), 0u);
        }
        bool any = false;
        for (u32 evictIdx : plan.pagesToEvict) {
            if (evictIdx < mark_.size() && pinned_[evictIdx] == 0u) {
                mark_[evictIdx] = 1u;
                any = true;
            }
        }
        if (any) {
            asset.pages.erase(std::remove_if(asset.pages.begin(), asset.pages.end(),
                                             [this](const MeshletPageData& p) {
                                                 return p.pageIndex < mark_.size() &&
                                                        mark_[p.pageIndex] != 0u;
                                             }),
                              asset.pages.end());
        }
        for (u32 evictIdx : plan.pagesToEvict) {
            if (evictIdx < mark_.size()) {
                mark_[evictIdx] = 0u;
            }
            markPageEvicted(evictIdx);
        }
    }

    for (u32 loadIdx : plan.pagesToLoad) {
        if (asset.findResidentPage(loadIdx) != nullptr) {
            markPageLoaded(loadIdx, 0u, frameIndex);
            continue;
        }
        auto pageRes =
            readCyprismePageFromMemory(fileBytes, asset, loadIdx, skipShadingAttributes);
        if (!pageRes) {
            return pageRes.status();
        }
        const StreamingPageDesc* desc = asset.findPageDesc(loadIdx);
        const u64 sz = desc ? desc->uncompressedSize : 0u;
        asset.pages.push_back(pageRes.takeValue());
        markPageLoaded(loadIdx, sz, frameIndex);
    }
    return Status::ok();
}

} // namespace cyprisme
