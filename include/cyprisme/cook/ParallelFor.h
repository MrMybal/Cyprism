#pragma once

#include "cyprisme/core/Types.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

/// Internal cook-side threading helpers (offline only, never used by the runtime).
namespace cyprisme::cookdetail {

/// Resolves a user-facing worker count: 0 means `std::thread::hardware_concurrency()`.
[[nodiscard]] inline u32 resolveWorkerCount(u32 requested) noexcept {
    if (requested != 0u) {
        return requested;
    }
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0u ? static_cast<u32>(hw) : 1u;
}

/// Number of distinct `workerIndex` values `parallelFor(count, workers, ..., minItemsPerWorker)`
/// may pass. Each started thread gets at least `minItemsPerWorker` items, so small inputs do not pay
/// for spawning threads that would have almost nothing to do.
[[nodiscard]] inline u32 parallelSlotCount(std::size_t count, u32 workers,
                                           std::size_t minItemsPerWorker = 1u) noexcept {
    const std::size_t w = std::max<std::size_t>(1u, workers);
    const std::size_t grain = std::max<std::size_t>(1u, minItemsPerWorker);
    const std::size_t byGrain = (count + grain - 1u) / grain;
    return static_cast<u32>(std::max<std::size_t>(1u, std::min(w, byGrain)));
}

/// Runs `fn(index, workerIndex)` for every index in [0, count) on up to `workers` threads.
/// Scheduling is dynamic and execution order is unspecified: callers stay deterministic by writing
/// results into per-index slots and using `workerIndex` only to select scratch memory.
/// The first exception thrown by a task is rethrown on the calling thread after all workers joined.
template <typename Fn>
void parallelFor(std::size_t count, u32 workers, Fn&& fn, std::size_t minItemsPerWorker = 1u) {
    if (count == 0u) {
        return;
    }
    const u32 slots = parallelSlotCount(count, workers, minItemsPerWorker);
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

    auto body = [&](u32 workerIndex) {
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

    std::vector<std::thread> threads;
    threads.reserve(slots - 1u);
    try {
        for (u32 w = 1u; w < slots; ++w) {
            threads.emplace_back(body, w);
        }
    } catch (...) {
        // Thread creation failed (resource exhaustion): the calling thread finishes the work.
    }
    body(0u);
    for (auto& t : threads) {
        t.join();
    }
    if (firstError) {
        std::rethrow_exception(firstError);
    }
}

} // namespace cyprisme::cookdetail
