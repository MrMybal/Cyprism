#include "cyprisme/cook/BatchCooker.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace cyprisme {

std::vector<BatchCookItemResult> cookMeshBatch(std::span<const RawMesh> inputs,
                                               const CookSettings& settings,
                                               const BatchCookOptions& batchOptions) {
    const std::size_t count = inputs.size();
    std::vector<BatchCookItemResult> results(count);
    for (std::size_t i = 0; i < count; ++i) {
        results[i].inputIndex = static_cast<u32>(i);
    }
    if (count == 0u) {
        return results;
    }

    u32 threads = batchOptions.workerThreads;
    if (threads == 0u) {
        const unsigned hw = std::thread::hardware_concurrency();
        threads = hw > 0u ? hw : 1u;
    }
    threads = static_cast<u32>(std::min<std::size_t>(threads, count));

    if (threads <= 1u) {
        for (std::size_t i = 0; i < count; ++i) {
            auto r = cookMesh(inputs[i], settings);
            if (r) {
                results[i].status = Status::ok();
                results[i].cooked = r.takeValue();
            } else {
                results[i].status = r.status();
            }
        }
        return results;
    }

    std::atomic<std::size_t> nextIndex{0u};
    std::vector<std::thread> workers;
    workers.reserve(threads);

    for (u32 t = 0; t < threads; ++t) {
        workers.emplace_back([&]() {
            while (true) {
                const std::size_t idx = nextIndex.fetch_add(1u, std::memory_order_relaxed);
                if (idx >= count) {
                    break;
                }
                auto r = cookMesh(inputs[idx], settings);
                if (r) {
                    results[idx].status = Status::ok();
                    results[idx].cooked = r.takeValue();
                } else {
                    results[idx].status = r.status();
                }
            }
        });
    }

    for (auto& w : workers) {
        if (w.joinable()) {
            w.join();
        }
    }

    return results;
}

} // namespace cyprisme
