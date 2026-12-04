#include "detail/Trace.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/ParallelFor.h"

#include <algorithm>
#include <exception>
#include <new>
#include <optional>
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

    ICookJobs* const given = settings.jobs;
    const u32 lanes = cookdetail::resolveWorkerCount(given, 0u);
    u32 threads = cookdetail::resolveWorkerCount(given, batchOptions.workerThreads);
    threads = static_cast<u32>(std::min<std::size_t>(threads, count));

    // Split the lanes between batch items and intra-cook parallelism to avoid oversubscription.
    // The cooked output does not depend on either count.
    CookSettings itemSettings = settings;
    if (itemSettings.workerThreadCount == 0u) {
        itemSettings.workerThreadCount = std::max(1u, lanes / std::max(1u, threads));
    }

    // Without jobs from the host, one pool for the whole batch: every mesh, and every loop inside
    // each of them, runs on it (nested runs), so no thread is created per mesh or per loop.
    std::optional<CookThreadPool> owned;
    ICookJobs* jobs = given;
    const u32 poolLanes = std::min(threads * itemSettings.workerThreadCount,
                                   std::max({hardwareLaneCount(), threads, itemSettings.workerThreadCount}));
    if (jobs == nullptr && poolLanes > 1u) {
        jobs = &owned.emplace(poolLanes);
    }
    itemSettings.jobs = jobs;

    cookdetail::parallelFor(jobs, count, threads, [&](std::size_t idx, u32) {
        cookOne(inputs[idx], itemSettings, results[idx]);
    });
    return results;
}

} // namespace cyprisme
