#pragma once

#include "cyprisme/core/Types.h"
#include "cyprisme/cook/CookJobs.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>

/// Internal cook-side helpers (offline only, never used by the runtime). The loops run on an
/// `ICookJobs`: the host's, or a `CookThreadPool` the cook creates once for its own duration.
/// Nothing here creates a thread per loop.
namespace cyprisme::cookdetail {

using cyprisme::ICookJobs; // the Cyngine copy of 0.5.0 declared it in this namespace

/// Resolves a user-facing worker count. With `jobs`: 0 means every lane, and no count is larger
/// than the lane count. Without: 0 means the hardware concurrency.
[[nodiscard]] inline u32 resolveWorkerCount(const ICookJobs* jobs, u32 requested) noexcept {
    if (jobs != nullptr) {
        const u32 lanes = std::max(1u, jobs->laneCount());
        return requested == 0u ? lanes : std::min(requested, lanes);
    }
    return requested == 0u ? hardwareLaneCount() : requested;
}

/// The jobs one cook call runs its loops on: the given ones, or a `CookThreadPool` created here
/// when more than one worker is wanted and none was given (and destroyed with the scope).
class JobsScope {
public:
    JobsScope(ICookJobs* given, u32 requestedWorkers)
        : workers_(resolveWorkerCount(given, requestedWorkers)), jobs_(given) {
        if (jobs_ == nullptr && workers_ > 1u) {
            jobs_ = &owned_.emplace(workers_);
        }
    }
    JobsScope(const JobsScope&) = delete;
    JobsScope& operator=(const JobsScope&) = delete;

    /// Null when the loops run on the calling thread alone.
    [[nodiscard]] ICookJobs* jobs() const noexcept { return jobs_; }
    [[nodiscard]] u32 workers() const noexcept { return workers_; }

private:
    std::optional<CookThreadPool> owned_;
    u32 workers_ = 1;
    ICookJobs* jobs_ = nullptr;
};

/// Number of distinct `workerIndex` values `parallelFor(jobs, count, workers, ..., minItemsPerWorker)`
/// may pass. Each slot gets at least `minItemsPerWorker` items, so small inputs do not pay for waking
/// threads that would have almost nothing to do.
[[nodiscard]] inline u32 parallelSlotCount(std::size_t count, u32 workers,
                                           std::size_t minItemsPerWorker = 1u) noexcept {
    const std::size_t w = std::max<std::size_t>(1u, workers);
    const std::size_t grain = std::max<std::size_t>(1u, minItemsPerWorker);
    const std::size_t byGrain = (count + grain - 1u) / grain;
    return static_cast<u32>(std::max<std::size_t>(1u, std::min(w, byGrain)));
}

/// Runs `fn(index, workerIndex)` for every index in [0, count) on up to `workers` slots of `jobs`
/// (on the calling thread alone when `jobs` is null). Scheduling is dynamic and execution order is
/// unspecified: callers stay deterministic by writing results into per-index slots and using
/// `workerIndex` only to select scratch memory. The first exception thrown by a task is rethrown on
/// the calling thread after every slot ended.
template <typename Fn>
void parallelFor(ICookJobs* jobs, std::size_t count, u32 workers, Fn&& fn,
                 std::size_t minItemsPerWorker = 1u) {
    if (count == 0u) {
        return;
    }
    const u32 slots = jobs != nullptr ? parallelSlotCount(count, workers, minItemsPerWorker) : 1u;
    if (slots <= 1u) {
        for (std::size_t i = 0; i < count; ++i) {
            fn(i, 0u);
        }
        return;
    }

    std::atomic<std::size_t> next{0u};
    std::atomic<bool> failed{false};
    std::exception_ptr firstError;
    std::mutex errorMutex;

    const std::function<void(u32)> body = [&](u32 workerIndex) {
        try {
            while (!failed.load(std::memory_order_relaxed)) {
                const std::size_t i = next.fetch_add(1u, std::memory_order_relaxed);
                if (i >= count) {
                    break;
                }
                fn(i, workerIndex);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(errorMutex);
            if (!firstError) {
                firstError = std::current_exception();
            }
            failed.store(true, std::memory_order_relaxed);
        }
    };
    jobs->run(slots, body);
    if (firstError) {
        std::rethrow_exception(firstError);
    }
}

} // namespace cyprisme::cookdetail
