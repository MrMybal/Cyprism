#include "detail/Trace.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/ParallelFor.h"

#include <algorithm>
#include <exception>
#include <new>
#include <string>
#include <vector>

namespace cyprisme {
namespace {

void cookOne(const RawMesh& input, const CookSettings& settings, BatchCookItemResult& out) {
    CYI_SCOPE("Cyprisme.Cook.BatchItem");
    try {
        auto r = cookMesh(input, settings);
        if (r) {
            out.status = Status::ok();
            out.cooked = r.takeValue();
        } else {
            out.status = r.status();
        }
    } catch (const std::bad_alloc&) {
        out.status = Status::error(StatusCode::AllocationFailed, "Out of memory while cooking mesh");
    } catch (const std::exception& e) {
        out.status = Status::error(StatusCode::InternalError,
                                   std::string("Exception while cooking mesh: ") + e.what());
    } catch (...) {
        out.status = Status::error(StatusCode::InternalError, "Unknown exception while cooking mesh");
    }
}

} // namespace

std::vector<BatchCookItemResult> cookMeshBatch(std::span<const RawMesh> inputs,
                                               const CookSettings& settings,
                                               const BatchCookOptions& batchOptions) {
    CYI_SCOPE("Cyprisme.Cook.Batch");
    CYI_VALUE_SET(trace::batchSize, inputs.size());
    const std::size_t count = inputs.size();
    std::vector<BatchCookItemResult> results(count);
    for (std::size_t i = 0; i < count; ++i) {
        results[i].inputIndex = static_cast<u32>(i);
    }
    if (count == 0u) {
        return results;
    }

    const u32 hw = cookdetail::resolveWorkerCount(0u);
    u32 threads = cookdetail::resolveWorkerCount(batchOptions.workerThreads);
    threads = static_cast<u32>(std::min<std::size_t>(threads, count));

    // Split the machine between batch items and intra-cook parallelism to avoid oversubscription.
    // The cooked output does not depend on either thread count.
    CookSettings itemSettings = settings;
    if (itemSettings.workerThreadCount == 0u) {
        itemSettings.workerThreadCount = std::max(1u, hw / std::max(1u, threads));
    }

    cookdetail::parallelFor(count, threads, [&](std::size_t idx, u32) {
        cookOne(inputs[idx], itemSettings, results[idx]);
    });
    return results;
}

} // namespace cyprisme
