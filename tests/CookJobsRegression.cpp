// The cooked bytes do not depend on who runs the cook loops (no jobs, Cyprisme's own pool, a host's
// jobs) nor on how many threads run them; the page loader decodes through a host executor without
// owning any thread.
#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/CookJobs.h"
#include "cyprisme/cook/Writer.h"

#include <cstdio>
#include <deque>
#include <functional>
#include <thread>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] CookJobsRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

/// A host's jobs that run every slot on the calling thread, last slot first: the order must not
/// matter, and nested `run` calls are plain recursion.
class ReverseSerialJobs final : public cyprisme::ICookJobs {
public:
    explicit ReverseSerialJobs(cyprisme::u32 lanes) : lanes_(lanes) {}
    [[nodiscard]] cyprisme::u32 laneCount() const noexcept override { return lanes_; }
    void run(cyprisme::u32 slots, const std::function<void(cyprisme::u32)>& body) override {
        ++runs;
        for (cyprisme::u32 s = slots; s > 0u; --s) {
            body(s - 1u);
        }
    }
    cyprisme::u32 runs = 0;

private:
    cyprisme::u32 lanes_;
};

std::vector<cyprisme::u8> cookAndWrite(const cyprisme::RawMesh& mesh, cyprisme::CookSettings settings,
                                       cyprisme::ICookJobs* jobs, cyprisme::u32 workers) {
    settings.jobs = jobs;
    settings.workerThreadCount = workers;
    auto cooked = cyprisme::cookMesh(mesh, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return {};
    }
    cyprisme::WriteOptions write{};
    write.jobs = jobs;
    write.workerThreadCount = workers;
    auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset, write);
    CYPRISME_CHECK(bytes.hasValue());
    return bytes ? bytes.takeValue() : std::vector<cyprisme::u8>{};
}

cyprisme::CookSettings fullSettings() {
    cyprisme::CookSettings s{};
    s.buildClusterDag = true;
    s.targetPageSizeBytes = 16u * 1024u;
    s.buildCollisionProxy = true;
    s.buildVisibilityProxy = true;
    return s;
}

void testSameBytesWhoeverRunsTheLoops() {
    // Large enough for every parallel path: chunked clusterization (> 131072 triangles) and the
    // parallel tangent accumulation; the second one exercises the DAG levels.
    const cyprisme::RawMesh meshes[] = {cyprisme::testutil::makeTorus(384, 192, 300.0f, 80.0f),
                                        cyprisme::testutil::makeUvSphere(96, 192, 150.0f)};
    for (const auto& mesh : meshes) {
        cyprisme::CookSettings settings = fullSettings();
        if (mesh.indices.size() > 300000u) {
            settings.buildClusterDag = false; // keeps the test short; the sphere covers the DAG
        }
        const auto reference = cookAndWrite(mesh, settings, nullptr, 1u);
        CYPRISME_CHECK(!reference.empty());

        CYPRISME_CHECK(cookAndWrite(mesh, settings, nullptr, 0u) == reference); // own pool, every lane
        {
            cyprisme::CookThreadPool two(2u);
            CYPRISME_CHECK(two.laneCount() == 2u);
            CYPRISME_CHECK(cookAndWrite(mesh, settings, &two, 0u) == reference);
        }
        {
            cyprisme::CookThreadPool seven(7u);
            CYPRISME_CHECK(cookAndWrite(mesh, settings, &seven, 3u) == reference);
            CYPRISME_CHECK(cookAndWrite(mesh, settings, &seven, 0u) == reference); // pool reused
        }
        {
            cyprisme::CookThreadPool one(1u);
            CYPRISME_CHECK(one.laneCount() == 1u);
            CYPRISME_CHECK(cookAndWrite(mesh, settings, &one, 0u) == reference);
        }
        {
            ReverseSerialJobs reverse(5u);
            CYPRISME_CHECK(cookAndWrite(mesh, settings, &reverse, 0u) == reference);
            CYPRISME_CHECK(reverse.runs > 0u); // the loops did go through the host's jobs
        }
    }
}

void testBatchOnHostJobs() {
    const std::vector<cyprisme::RawMesh> inputs = {cyprisme::testutil::makeTorus(96, 48),
                                                   cyprisme::testutil::makeUvSphere(48, 96),
                                                   cyprisme::testutil::makeGrid(64, 64)};
    const cyprisme::CookSettings settings = fullSettings();
    std::vector<std::vector<cyprisme::u8>> reference;
    for (const auto& mesh : inputs) {
        reference.push_back(cookAndWrite(mesh, settings, nullptr, 1u));
    }
    const auto compare = [&](const std::vector<cyprisme::BatchCookItemResult>& results) {
        CYPRISME_CHECK(results.size() == inputs.size());
        for (std::size_t i = 0; i < results.size() && i < reference.size(); ++i) {
            CYPRISME_CHECK(results[i].status.isOk());
            auto bytes = cyprisme::writeCyprismeToMemory(results[i].cooked.asset);
            CYPRISME_CHECK(bytes.hasValue() && bytes.value() == reference[i]);
        }
    };
    compare(cyprisme::cookMeshBatch(inputs, settings)); // one pool of its own for the whole batch
    {
        cyprisme::CookThreadPool pool(3u); // fewer lanes than meshes x loops: nested runs share it
        cyprisme::CookSettings onPool = settings;
        onPool.jobs = &pool;
        cyprisme::BatchCookOptions options{};
        options.workerThreads = 3u;
        compare(cyprisme::cookMeshBatch(inputs, onPool, options));
    }
    {
        ReverseSerialJobs reverse(4u);
        cyprisme::CookSettings onHost = settings;
        onHost.jobs = &reverse;
        compare(cyprisme::cookMeshBatch(inputs, onHost));
    }
}

/// A host executor that keeps the posted work until the test runs it, on the test's own thread.
class ManualExecutor final : public cyprisme::IPageExecutor {
public:
    void post(std::function<void()> work) override {
        queue.push_back(std::move(work));
        if (queue.size() > maxQueued) {
            maxQueued = queue.size();
        }
    }
    std::size_t runAll() {
        std::size_t ran = 0;
        while (!queue.empty()) {
            std::function<void()> work = std::move(queue.front());
            queue.pop_front();
            work();
            ++ran;
        }
        return ran;
    }
    std::deque<std::function<void()>> queue;
    std::size_t maxQueued = 0;
};

void testPageLoaderOnHostExecutor() {
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 8u * 1024u;
    auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeTorus(96, 48), settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    auto bytes = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(bytes.hasValue());
    if (!bytes) return;
    auto backend = cyprisme::MemoryPageIoBackend::create(bytes.value());
    CYPRISME_CHECK(backend.hasValue());
    if (!backend) return;
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto read = cyprisme::readCyprismeFromMemory(bytes.value(), rootOnly);
    CYPRISME_CHECK(read.hasValue());
    if (!read) return;
    cyprisme::CyprismeAsset asset = read.takeValue();
    CYPRISME_CHECK(asset.pageTable.size() >= 4u);

    ManualExecutor executor;
    cyprisme::AsyncPageLoader loader;
    loader.initialize(backend.value(), asset);
    loader.startWorkers(executor, 2u);
    for (const auto& d : asset.pageTable) {
        (void)loader.enqueue({d.pageIndex, 0u, false});
    }
    CYPRISME_CHECK(executor.queue.size() == 2u); // two runners at most, nothing ran yet
    const std::size_t ran = executor.runAll();     // each runner hands itself over again
    CYPRISME_CHECK(ran >= asset.pageTable.size());
    CYPRISME_CHECK(executor.maxQueued <= 2u);
    CYPRISME_CHECK(loader.pendingCount() == 0u);
    std::vector<cyprisme::PageLoadCompletion> done;
    loader.pollCompletions(done);
    std::size_t ok = 0;
    for (const auto& c : done) {
        ok += c.status.isOk() ? 1u : 0u;
    }
    CYPRISME_CHECK(ok == done.size());
    loader.stopWorker(); // nothing handed over is left: returns at once

    // After stopWorker nothing reaches the executor; pending requests stay queued for pumpOne.
    loader.initialize(backend.value(), asset);
    CYPRISME_CHECK(loader.enqueue({asset.pageTable.back().pageIndex, 0u, false}));
    CYPRISME_CHECK(executor.queue.empty());
    CYPRISME_CHECK(loader.pendingCount() == 1u);
    CYPRISME_CHECK(loader.pumpOne());

    // stopWorker waits for a runner handed over and not run yet; that runner ends the wait.
    loader.startWorker(executor);
    CYPRISME_CHECK(loader.enqueue({asset.pageTable.front().pageIndex, 0u, false}));
    CYPRISME_CHECK(executor.queue.size() == 1u);
    std::function<void()> late = std::move(executor.queue.front());
    executor.queue.clear();
    std::thread stopper([&loader]() { loader.stopWorker(); });
    late(); // takes the page or not, depending on when stopWorker got the lock; never posts again
    stopper.join();
    CYPRISME_CHECK(executor.queue.empty());

    // Standalone use: the loader's own threads, joined by stopWorker.
    loader.startWorkers(3u);
    for (int spin = 0; spin < 1000000 && loader.pendingCount() != 0u; ++spin) {
        std::this_thread::yield();
    }
    loader.stopWorker();
    CYPRISME_CHECK(loader.pendingCount() == 0u);
}

} // namespace

int main() {
    testSameBytesWhoeverRunsTheLoops();
    testBatchOnHostJobs();
    testPageLoaderOnHostExecutor();
    if (gFailures != 0) {
        std::fprintf(stderr, "CookJobsRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("CookJobsRegression passed\n");
    return 0;
}
