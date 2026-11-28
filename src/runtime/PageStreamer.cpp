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
        if (p.pageIndex < pageCount) {
            resident_[p.pageIndex] = 1u;
            residentBytes_ += pageSizes_[p.pageIndex];
        }
    }
}

StreamPlan PageStreamer::planFrame(const CyprismeAsset& asset,
                                   const std::vector<u32>& requestedPages, u64 frameIndex) {
    StreamPlan plan{};
    plan.budgetBytes = config_.budgetBytes;
    const std::size_t pageCount = resident_.size();

    // Touch all requested pages (and pinned pages) so LRU stays fresh
    for (u32 pi = 0; pi < static_cast<u32>(pageCount); ++pi) {
        if (pinned_[pi] != 0u) {
            lastUsedFrame_[pi] = frameIndex;
        }
    }

    std::vector<u32> missing;
    missing.reserve(requestedPages.size());
    for (u32 pi : requestedPages) {
        if (pi >= pageCount) {
            continue;
        }
        lastUsedFrame_[pi] = frameIndex;
        if (resident_[pi] == 0u) {
            if (std::find(missing.begin(), missing.end(), pi) == missing.end()) {
                missing.push_back(pi);
            }
        }
    }

    // Schedule root/pinned pages first if somehow not resident yet
    for (u32 pi = 0; pi < static_cast<u32>(pageCount); ++pi) {
        if (pinned_[pi] != 0u && resident_[pi] == 0u) {
            if (std::find(missing.begin(), missing.end(), pi) == missing.end()) {
                missing.insert(missing.begin(), pi);
            }
        }
    }

    // Compute projected resident bytes & evict LRU unpinned pages to fit new loads within budget
    u64 projectedBytes = residentBytes_;
    u32 scheduledLoads = 0;

    for (u32 pi : missing) {
        if (scheduledLoads >= config_.maxLoadsPerFrame) {
            break;
        }
        const u64 neededBytes = pageSizes_[pi];

        // Evict LRU unpinned pages while over budget (never evict Page 0 / pinned or pages used this frame)
        while (projectedBytes + neededBytes > config_.budgetBytes) {
            u32 victim = kInvalidId;
            u64 oldestFrame = frameIndex;
            for (u32 cand = 0; cand < static_cast<u32>(pageCount); ++cand) {
                if (resident_[cand] == 0u || pinned_[cand] != 0u) {
                    continue;
                }
                if (std::find(plan.pagesToEvict.begin(), plan.pagesToEvict.end(), cand) !=
                    plan.pagesToEvict.end()) {
                    continue;
                }
                if (lastUsedFrame_[cand] < oldestFrame) {
                    oldestFrame = lastUsedFrame_[cand];
                    victim = cand;
                }
            }
            if (victim == kInvalidId) {
                break;
            }
            plan.pagesToEvict.push_back(victim);
            projectedBytes =
                (projectedBytes >= pageSizes_[victim]) ? (projectedBytes - pageSizes_[victim]) : 0u;
        }

        if (pinned_[pi] != 0u || projectedBytes + neededBytes <= config_.budgetBytes) {
            plan.pagesToLoad.push_back(pi);
            projectedBytes += neededBytes;
            ++scheduledLoads;
        }
    }

    (void)asset;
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
    for (u32 evictIdx : plan.pagesToEvict) {
        if (evictIdx < pinned_.size() && pinned_[evictIdx] != 0u) {
            continue;
        }
        asset.pages.erase(std::remove_if(asset.pages.begin(), asset.pages.end(),
                                         [evictIdx](const MeshletPageData& p) {
                                             return p.pageIndex == evictIdx;
                                         }),
                          asset.pages.end());
        markPageEvicted(evictIdx);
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
        u64 sz = 0u;
        for (const auto& d : asset.pageTable) {
            if (d.pageIndex == loadIdx) {
                sz = d.uncompressedSize;
                break;
            }
        }
        asset.pages.push_back(pageRes.takeValue());
        markPageLoaded(loadIdx, sz, frameIndex);
    }
    return Status::ok();
}

} // namespace cyprisme
