#include "TestMeshes.h"
#include "TraceSession.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/AsyncPageLoader.h"
#include "cyprisme/runtime/Reader.h"
#if CYPRISME_WITH_GLTF
#include "cyprisme/io/GltfDebugExporter.h"
#include "cyprisme/io/GltfImporter.h"
#endif

#include <CyInsightLib/Trace.hpp>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct Capture : cyi::TraceVisitor {
    std::vector<std::string> sites;
    std::size_t scopes = 0;
    std::size_t warnings = 0;
    void Site(const cyi::SiteInfo& site) override { sites.push_back(site.name); }
    void Event(const cyi::TraceEvent& event) override {
        if (event.kind == cyi::Kind::Scope) ++scopes;
        if (event.kind == cyi::Kind::Log && event.level == cyi::Level::Warning) ++warnings;
    }
    bool has(const char* name) const {
        return std::find(sites.begin(), sites.end(), name) != sites.end();
    }
};
} // namespace

int main() {
    try {
        cyi::Session session;
        cyi::Config config;
        config.file = "cyprisme-trace-regression.cytrace";
        config.background_thread = false;
        config.max_threads = 32;
        config.events_per_thread = 8192;
        std::string error;
        const bool started = session.Start(config, error);
        require(started, error.c_str());
        CYI_THREAD_NAME("Cyprisme.TraceRegression");
        {
            cyprisme::tools::TraceFrame frame(42);
            CYI_SCOPE("Cyprisme.TraceRegression");
            cyprisme::CookSettings settings;
            settings.workerThreadCount = 2;
            settings.buildClusterDag = true;
            const auto raw = cyprisme::testutil::makeUvSphere(8, 12);
            const std::vector<cyprisme::RawMesh> inputs{raw, raw};
            const auto batch = cyprisme::cookMeshBatch(inputs, settings, {2});
            require(batch.size() == 2 && batch[0].status && batch[1].status, "batch cook failed");
            auto bytes = cyprisme::writeCyprismeToMemory(batch[0].cooked.asset);
            require(static_cast<bool>(bytes), "serialization failed");
            auto read = cyprisme::readCyprismeFromMemory(bytes.value());
            require(static_cast<bool>(read), "round trip failed");
            auto again = cyprisme::writeCyprismeToMemory(read.value());
            require(again && bytes.value() == again.value(), "trace changed asset bytes");
#if CYPRISME_WITH_GLTF
            auto glb = cyprisme::exportDebugGlbToMemory(read.value());
            require(static_cast<bool>(glb), "GLB export failed");
            auto imported = cyprisme::importGltfFromMemory(glb.value());
            require(static_cast<bool>(imported), "GLB import failed");
#endif
            auto backend = cyprisme::MemoryPageIoBackend::create(bytes.value());
            require(static_cast<bool>(backend), "I/O backend failed");
            cyprisme::AsyncPageLoader loader;
            loader.initialize(backend.value(), read.value());
            loader.startWorkers(2);
            require(loader.enqueue({0, 1, false}), "page request failed");
            // stopWorker leaves pending requests queued: wait until a worker took this one.
            for (int spin = 0; spin < 100000 && loader.pendingCount() != 0u; ++spin) {
                std::this_thread::yield();
            }
            loader.stopWorker(); // Producers must be joined before stopping the session.
            cyprisme::PageStreamer streamer;
            streamer.configure(read.value(), {});
            loader.applyCompletions(streamer, read.value(), 42);
            const cyprisme::u32 rootPage = 0;
            (void)streamer.planFrame(read.value(), {}, {&rootPage, 1}, 42);
            require(!cyprisme::cookMesh({}, settings), "empty input unexpectedly accepted");
        }
        session.Stop();
        const auto snapshot = session.Read();
        require(snapshot.error.empty(), "collector reported an error");
        if (snapshot.dropped != 0 || snapshot.oversized != 0) {
            std::fprintf(stderr, "TraceRegression: %llu events dropped, %llu oversized\n",
                         static_cast<unsigned long long>(snapshot.dropped),
                         static_cast<unsigned long long>(snapshot.oversized));
        }
        require(snapshot.dropped == 0 && snapshot.oversized == 0, "capture lost events");
        require(!snapshot.latest_scopes.empty(), "application cannot read library timings");
        require(std::any_of(snapshot.frames.begin(), snapshot.frames.end(),
                            [](const auto& frame) { return frame.frame == 42 && frame.complete; }),
                "frame markers missing");
        require(std::any_of(snapshot.values.begin(), snapshot.values.end(), [](const auto& value) {
            return value.name == "Cyprisme.Streaming.PageLoads" && value.value.AsSigned() == 1;
        }), "worker metric missing from the application session");
        Capture capture;
        cyi::TraceSummary summary;
        const bool decoded = cyi::ReadTrace(config.file, capture, summary, error, false);
        require(decoded, error.c_str());
        require(summary.complete && summary.dropped == 0 && capture.scopes > 0, "invalid trace file");
        require(capture.has("Cyprisme.Cook.Mesh") && capture.has("Cyprisme.Runtime.ReadMemory") &&
                    capture.has("Cyprisme.Streaming.LoadPage"), "library scopes are not in the same capture");
#if CYPRISME_WITH_GLTF
        require(capture.has("Cyprisme.Gltf.ExportDebug") && capture.has("Cyprisme.Gltf.ImportMemory"),
                "Gltf module is absent from the capture");
#endif
        require(capture.warnings > 0, "failed operation did not emit a diagnostic");
        std::printf("TraceRegression: %llu events, %zu scopes; Runtime/Cook/Gltf and worker share one session\n",
                    static_cast<unsigned long long>(summary.events), capture.scopes);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "TraceRegression: %s\n", error.what());
        return 1;
    }
}
