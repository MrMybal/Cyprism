#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/Writer.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] V03FeaturesRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testMappedFilePageIoBackend() {
    const auto torus = cyprisme::testutil::makeTorus(48, 24, 3.0f, 0.8f);
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 10u * 1024u;

    auto cookRes = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;

    const auto tmpPath =
        std::filesystem::temp_directory_path() / "cyprisme_v03_mmap_test.cyprisme";
    const auto writeSt = cyprisme::writeCyprismeToFile(cookRes.value().asset, tmpPath.string());
    CYPRISME_CHECK(writeSt.isOk());

    {
        auto mmapRes = cyprisme::MappedFilePageIoBackend::create(tmpPath.string());
        CYPRISME_CHECK(mmapRes.hasValue());
        if (!mmapRes) {
            std::error_code ec;
            std::filesystem::remove(tmpPath, ec);
            return;
        }
        auto backend = mmapRes.takeValue();
        CYPRISME_CHECK(!backend->mappedBytes().empty());

        cyprisme::ReadOptions rootOnly{};
        rootOnly.loadAllPages = false;
        rootOnly.loadRootPageOnly = true;
        auto assetRes = cyprisme::readCyprismeFromMemory(backend->mappedBytes(), rootOnly);
        CYPRISME_CHECK(assetRes.hasValue());
        if (!assetRes) return;
        auto asset = assetRes.takeValue();
        CYPRISME_CHECK(asset.pageTable.size() >= 3u);

        cyprisme::PageStreamer streamer;
        streamer.configure(asset, {16ull * 1024ull * 1024ull, 8u});

        cyprisme::AsyncPageLoader loader;
        loader.initialize(backend, asset);
        loader.startWorker();

        CYPRISME_CHECK(loader.enqueue({1u, 10u, false}));
        CYPRISME_CHECK(loader.enqueue({2u, 20u, false}));

        cyprisme::u32 totalInstalled = 0;
        for (int attempt = 0; attempt < 200 && totalInstalled < 2u; ++attempt) {
            totalInstalled += loader.applyCompletions(streamer, asset, 1u);
            if (totalInstalled < 2u) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        loader.stopWorker();

        CYPRISME_CHECK(totalInstalled == 2u);
        CYPRISME_CHECK(streamer.isPageResident(1u));
        CYPRISME_CHECK(streamer.isPageResident(2u));
        CYPRISME_CHECK(asset.findResidentPage(1u) != nullptr);
        CYPRISME_CHECK(asset.findResidentPage(2u) != nullptr);
    }

    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
}

void testDeterministicParallelBatchCooking() {
    std::vector<cyprisme::RawMesh> batch;
    batch.push_back(cyprisme::testutil::makeUvSphere(16, 20, 1.5f));
    batch.push_back(cyprisme::testutil::makeTorus(24, 16, 2.0f, 0.5f));
    batch.push_back(cyprisme::testutil::makeGrid(12, 12, 5.0f, 5.0f));
    batch.push_back(cyprisme::testutil::makeTorus(32, 16, 3.0f, 0.7f));
    batch.push_back(cyprisme::testutil::makeUvSphere(20, 24, 2.5f));
    batch.push_back(cyprisme::testutil::makeGrid(16, 10, 8.0f, 6.0f));

    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.buildCollisionProxy = true;
    settings.buildVisibilityProxy = true;
    settings.targetPageSizeBytes = 16u * 1024u;

    const auto singleThread = cyprisme::cookMeshBatch(batch, settings, {1u});
    const auto multiThread = cyprisme::cookMeshBatch(batch, settings, {4u});

    CYPRISME_CHECK(singleThread.size() == batch.size());
    CYPRISME_CHECK(multiThread.size() == batch.size());

    for (std::size_t i = 0; i < batch.size(); ++i) {
        CYPRISME_CHECK(singleThread[i].inputIndex == i);
        CYPRISME_CHECK(multiThread[i].inputIndex == i);
        CYPRISME_CHECK(singleThread[i].status.isOk());
        CYPRISME_CHECK(multiThread[i].status.isOk());

        auto bin1 = cyprisme::writeCyprismeToMemory(singleThread[i].cooked.asset);
        auto bin2 = cyprisme::writeCyprismeToMemory(multiThread[i].cooked.asset);
        CYPRISME_CHECK(bin1.hasValue());
        CYPRISME_CHECK(bin2.hasValue());
        // Strict bit-for-bit determinism between 1 thread and 4 threads!
        if (bin1 && bin2) {
            CYPRISME_CHECK(bin1.value() == bin2.value());
        }
    }
}

} // namespace

int main() {
    testMappedFilePageIoBackend();
    testDeterministicParallelBatchCooking();

    if (gFailures != 0) {
        std::fprintf(stderr, "V03FeaturesRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("V03FeaturesRegression PASSED\n");
    return 0;
}
