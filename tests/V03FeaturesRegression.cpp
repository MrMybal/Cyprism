#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/BatchCooker.h"
#include "cyprisme/cook/MeshCleaner.h"
#include "cyprisme/cook/OmmBuilder.h"
#include "cyprisme/cook/Writer.h"
#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
#include "cyprisme/io/GltfDebugExporter.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static std::atomic<std::size_t> gLargestAllocation{0u};

// Every allocation of this test: what a damaged file makes the library ask for. Never more than 1 GB, so
// that a count that is not checked fails here instead of filling the memory of the machine.
void* operator new(std::size_t size) {
    std::size_t largest = gLargestAllocation.load();
    while (size > largest && !gLargestAllocation.compare_exchange_weak(largest, size)) {
    }
    if (size <= (std::size_t{1} << 30u)) {
        if (void* p = std::malloc(size != 0u ? size : 1u)) {
            return p;
        }
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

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
    const auto torus = cyprisme::testutil::makeTorus(48, 24, 300.0f, 80.0f);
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
    batch.push_back(cyprisme::testutil::makeUvSphere(16, 20, 150.0f));
    batch.push_back(cyprisme::testutil::makeTorus(24, 16, 200.0f, 50.0f));
    batch.push_back(cyprisme::testutil::makeGrid(12, 12, 500.0f, 500.0f));
    batch.push_back(cyprisme::testutil::makeTorus(32, 16, 300.0f, 70.0f));
    batch.push_back(cyprisme::testutil::makeUvSphere(20, 24, 250.0f));
    batch.push_back(cyprisme::testutil::makeGrid(16, 10, 800.0f, 600.0f));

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


void testZeroCopyPageDecodeAndStreaming() {
    const auto torus = cyprisme::testutil::makeTorus(96, 48, 300.0f, 80.0f);
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 8u * 1024u;
    auto cookRes = cyprisme::cookMesh(torus, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;
    auto bin = cyprisme::writeCyprismeToMemory(cookRes.value().asset);
    CYPRISME_CHECK(bin.hasValue());
    if (!bin) return;
    const auto& bytes = bin.value();
    auto readRes = cyprisme::readCyprismeFromMemory(bytes);
    CYPRISME_CHECK(readRes.hasValue());
    if (!readRes) return;
    const auto& asset = readRes.value();
    CYPRISME_CHECK(asset.pageTable.size() > 4u);

    auto hdr = cyprisme::inspectCyprismeHeader(bytes);
    CYPRISME_CHECK(hdr.hasValue());
    if (!hdr) return;
    const cyprisme::SectionDirectoryEntry* blob = nullptr;
    for (const auto& sec : hdr.value().sections) {
        if (sec.type == cyprisme::SectionType::StreamingPagesBlob) blob = &sec;
    }
    CYPRISME_CHECK(blob != nullptr);
    if (!blob) return;

    for (const auto& desc : asset.pageTable) {
        const cyprisme::ByteSpan pageBytes(bytes.data() + blob->offset + desc.blobOffset,
                                           desc.compressedSize);
        auto layoutRes = cyprisme::inspectCyprismePageBlob(pageBytes);
        CYPRISME_CHECK(layoutRes.hasValue());
        if (!layoutRes) continue;
        const auto& L = layoutRes.value();
        const auto* ref = asset.findResidentPage(desc.pageIndex);
        CYPRISME_CHECK(ref != nullptr);
        if (!ref) continue;

        std::vector<cyprisme::gpu::GpuMeshlet> meshlets(L.meshletCount);
        std::vector<cyprisme::u32> mv(L.meshletVertexCount);
        std::vector<cyprisme::u8> mt(L.meshletTriangleByteCount);
        std::vector<cyprisme::gpu::GpuPositionQuantized> pos(L.vertexCount);
        std::vector<cyprisme::gpu::GpuVertexAttribQuantized> attr(L.hasAttributes ? L.vertexCount : 0u);
        cyprisme::PageDecodeTargets t{};
        t.meshlets = meshlets;
        t.meshletVertices = mv;
        t.meshletTriangles = mt;
        t.positions = {reinterpret_cast<cyprisme::u8*>(pos.data()), pos.size() * sizeof(pos[0])};
        t.attributes = attr;
        const auto st = cyprisme::decodeCyprismePageBlobInto(pageBytes, desc,
                                                             asset.quantization.positionMode, t);
        CYPRISME_CHECK(st.isOk());
        CYPRISME_CHECK(std::memcmp(meshlets.data(), ref->meshlets.data(),
                                   meshlets.size() * sizeof(meshlets[0])) == 0);
        CYPRISME_CHECK(mv == ref->meshletVertices);
        CYPRISME_CHECK(mt == ref->meshletTriangles);
        CYPRISME_CHECK(std::memcmp(pos.data(), ref->positionsQ16.data(), pos.size() * sizeof(pos[0])) == 0);
        CYPRISME_CHECK(std::memcmp(attr.data(), ref->attributes.data(), attr.size() * sizeof(attr[0])) == 0);

        // Too-small target is rejected instead of overflowing.
        if (L.meshletCount > 1u) { // an empty span means "skip this stream"
            cyprisme::PageDecodeTargets small{};
            small.meshlets = {meshlets.data(), L.meshletCount - 1u};
            CYPRISME_CHECK(!cyprisme::decodeCyprismePageBlobInto(pageBytes, desc,
                                                                 asset.quantization.positionMode, small)
                                .isOk());
        }

        // Batch position decode is bit-identical to the per-vertex path.
        std::vector<cyskalyr::Vec3> batch(ref->vertexCount);
        asset.decodePositions(*ref, batch);
        for (cyprisme::u32 v = 0; v < ref->vertexCount; ++v) {
            const cyskalyr::Vec3 one = asset.decodePosition(*ref, v);
            CYPRISME_CHECK(std::memcmp(&one, &batch[v], sizeof(one)) == 0);
        }
    }

    // Streaming planner never evicts pages for a load that cannot fit the budget.
    {
        cyprisme::CyprismeAsset empty{};
        empty.pageTable = asset.pageTable;
        cyprisme::u64 total = 0;
        cyprisme::u64 largest = 0;
        cyprisme::u32 largestIdx = 0;
        for (const auto& d : asset.pageTable) {
            total += d.uncompressedSize;
            if (d.uncompressedSize > largest && !d.isRootPage() && d.pageIndex != 0u) {
                largest = d.uncompressedSize;
                largestIdx = d.pageIndex;
            }
        }
        cyprisme::PageStreamerConfig pc{};
        pc.budgetBytes = total / 3u;
        pc.maxLoadsPerFrame = 1000u;
        cyprisme::PageStreamer ps;
        ps.configure(empty, pc);
        std::vector<cyprisme::u32> all;
        for (const auto& d : asset.pageTable) all.push_back(d.pageIndex);
        for (cyprisme::u64 frame = 1; frame <= 6; ++frame) {
            const auto plan = ps.planFrame(empty, all, {}, frame);
            for (auto e : plan.pagesToEvict) ps.markPageEvicted(e);
            for (auto l : plan.pagesToLoad) ps.markPageLoaded(l, 0u, frame);
            CYPRISME_CHECK(ps.residentBytes() <= pc.budgetBytes + largest);
            std::vector<cyprisme::u8> seen(asset.pageTable.size(), 0u);
            for (auto l : plan.pagesToLoad) {
                CYPRISME_CHECK(seen[l] == 0u);
                seen[l] = 1u;
            }
        }
        // A tiny budget that cannot hold `largestIdx`: requesting it alone must not evict anything.
        cyprisme::PageStreamerConfig tiny{};
        tiny.budgetBytes = largest / 2u;
        cyprisme::PageStreamer ps2;
        ps2.configure(empty, tiny);
        const auto plan = ps2.planFrame(empty, {&largestIdx, 1u}, {}, 1u);
        CYPRISME_CHECK(plan.pagesToEvict.empty());
        for (auto l : plan.pagesToLoad) {
            CYPRISME_CHECK(l != largestIdx); // only pinned root pages may load
        }
    }

    // Multi-worker async loading with the zero-copy memory backend installs every page once.
    {
        auto backendRes = cyprisme::MemoryPageIoBackend::create(bytes);
        CYPRISME_CHECK(backendRes.hasValue());
        if (!backendRes) return;
        cyprisme::CyprismeAsset target = asset;
        target.pages.clear();
        cyprisme::AsyncPageLoader loader;
        loader.initialize(backendRes.value(), target);
        cyprisme::PageStreamer streamer;
        streamer.configure(target, {});
        loader.startWorkers(4u);
        for (const auto& d : target.pageTable) {
            CYPRISME_CHECK(loader.enqueue({d.pageIndex, d.pageIndex % 3u, false}));
        }
        std::size_t installed = 0;
        for (int spin = 0; spin < 2000 && installed < target.pageTable.size(); ++spin) {
            installed += loader.applyCompletions(streamer, target, 1u);
            if (installed < target.pageTable.size()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        loader.stopWorker();
        CYPRISME_CHECK(installed == target.pageTable.size());
        CYPRISME_CHECK(target.pages.size() == target.pageTable.size());
        for (const auto& p : target.pages) {
            const auto* ref = asset.findResidentPage(p.pageIndex);
            CYPRISME_CHECK(ref != nullptr && ref->meshletVertices == p.meshletVertices);
        }
    }
}

} // namespace

// Parallel tangent generation (per independent component) must be bit-identical to one call.
void testParallelTangentsAreBitIdentical() {
    // Many UV islands: 48 separate tori merged into one mesh, plus a shared-vertex case where two
    // islands touch (equal position/normal/uv on different vertex indices).
    cyprisme::RawMesh merged{};
    merged.materials.push_back(cyprisme::MaterialSlot{"m", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    for (cyprisme::u32 k = 0; k < 48u; ++k) {
        auto t = cyprisme::testutil::makeTorus(32u + (k % 5u) * 4u, 16u, 100.0f, 30.0f);
        const auto base = static_cast<cyprisme::u32>(merged.positions.size());
        const float off = static_cast<float>(k % 8u) * 2.0f;
        for (auto& p : t.positions) {
            p.x += off;
            p.z += static_cast<float>(k / 8u) * 2.0f;
        }
        merged.positions.insert(merged.positions.end(), t.positions.begin(), t.positions.end());
        merged.normals.insert(merged.normals.end(), t.normals.begin(), t.normals.end());
        merged.uv0.insert(merged.uv0.end(), t.uv0.begin(), t.uv0.end());
        for (auto i : t.indices) {
            merged.indices.push_back(base + i);
        }
    }
    // Duplicate the first torus's first vertex at the end and use it in a triangle of torus 1, so
    // two "index islands" are linked only through attribute equality.
    merged.positions.push_back(merged.positions[0]);
    merged.normals.push_back(merged.normals[0]);
    merged.uv0.push_back(merged.uv0[0]);
    merged.indices[merged.indices.size() / 48u + 1u] =
        static_cast<cyprisme::u32>(merged.positions.size() - 1u);
    merged.submeshes.push_back(cyprisme::RawSubmesh{0u, 0u, static_cast<cyprisme::u32>(merged.indices.size())});

    const cyprisme::RawMesh singles[] = {merged, cyprisme::testutil::makeTorus(256, 128, 200.0f, 50.0f)};
    for (const auto& mesh : singles) {
        cyprisme::CleanSettings a{};
        a.workerThreadCount = 1;
        cyprisme::CleanSettings b = a;
        b.workerThreadCount = 8;
        auto ra = cyprisme::cleanMesh(mesh, a);
        auto rb = cyprisme::cleanMesh(mesh, b);
        CYPRISME_CHECK(ra.hasValue() && rb.hasValue());
        if (!ra || !rb) {
            continue;
        }
        const auto& ta = ra.value().mesh.tangents;
        const auto& tb = rb.value().mesh.tangents;
        CYPRISME_CHECK(!ta.empty() && ta.size() == tb.size());
        CYPRISME_CHECK(ta.size() == tb.size() &&
                       std::memcmp(ta.data(), tb.data(), ta.size() * sizeof(ta[0])) == 0);
        CYPRISME_CHECK(ra.value().mesh.indices == rb.value().mesh.indices);
    }
}

// file names are UTF-8. Under Windows the streams and CreateFileA read them in the code
// page of the machine, and a file under a name with an accent or a non-Latin letter was not found.
void testFileNamesAreUtf8() {
    const auto sphere = cyprisme::testutil::makeUvSphere(16, 20, 150.0f);
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 4u * 1024u;
    auto cookRes = cyprisme::cookMesh(sphere, settings);
    CYPRISME_CHECK(cookRes.hasValue());
    if (!cookRes) return;

    // "cyprisme_été_日本.cyprisme"
    const std::filesystem::path tmpPath = std::filesystem::temp_directory_path() /
                                          std::filesystem::path(u8"cyprisme_\u00e9t\u00e9_\u65e5\u672c.cyprisme");
    const std::u8string u8 = tmpPath.u8string();
    const std::string name(reinterpret_cast<const char*>(u8.data()), u8.size());
    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);

    const auto writeSt = cyprisme::writeCyprismeToFile(cookRes.value().asset, name);
    CYPRISME_CHECK(writeSt.isOk());
    // Under the name that was asked for, not under its bytes read in another code page.
    CYPRISME_CHECK(std::filesystem::exists(tmpPath));

    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto assetRes = cyprisme::readCyprismeFromFile(name, rootOnly);
    CYPRISME_CHECK(assetRes.hasValue());
    if (assetRes) {
        auto asset = assetRes.takeValue();
        CYPRISME_CHECK(asset.pageTable.size() >= 2u);
        const auto pageRes = cyprisme::readCyprismePageFromFile(name, asset, 1u);
        CYPRISME_CHECK(pageRes.hasValue());
        CYPRISME_CHECK(pageRes && !pageRes.value().meshlets.empty());

        // Both file backends, one page each, pumped on this thread.
        auto fileBackend = cyprisme::FilePageIoBackend::create(name);
        CYPRISME_CHECK(fileBackend.hasValue());
        if (fileBackend) {
            cyprisme::PageStreamer streamer;
            streamer.configure(asset, {16ull * 1024ull * 1024ull, 8u});
            cyprisme::AsyncPageLoader loader;
            loader.initialize(fileBackend.value(), asset);
            CYPRISME_CHECK(loader.enqueue({1u, 10u, false}));
            CYPRISME_CHECK(loader.pumpOne());
            CYPRISME_CHECK(loader.applyCompletions(streamer, asset, 1u) == 1u);
            CYPRISME_CHECK(streamer.isPageResident(1u));
        }
        auto mapped = cyprisme::MappedFilePageIoBackend::create(name);
        CYPRISME_CHECK(mapped.hasValue());
        if (mapped) {
            CYPRISME_CHECK(!mapped.value()->mappedBytes().empty());
        }
    }
    std::filesystem::remove(tmpPath, ec);
}

/// The largest block asked to the allocator while `f` runs. What it throws counts as a crash.
template <typename F>
std::size_t largestAllocation(F&& f, bool& threw) {
    gLargestAllocation = 0u;
    threw = false;
    try {
        f();
    } catch (...) {
        threw = true;
    }
    return gLargestAllocation;
}

std::string writeTemporaryFile(const char* name, const std::vector<cyprisme::u8>& bytes) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path.string();
}

// B10 (audit of 2026-12-22): the functions that open a file to read pages took the section count and the
// version of its header as they came: 192 MB for a file of a few KB, or std::bad_alloc.
void testDamagedFilesAreRefused() {
    const auto sphere = cyprisme::testutil::makeUvSphere(16, 20, 150.0f);
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 4u * 1024u;
    const auto cooked = cyprisme::cookMesh(sphere, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    const auto written = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(written.hasValue());
    if (!written) return;
    const auto& bytes = written.value();
    const auto head = cyprisme::inspectCyprismeHeader(bytes);
    const auto read = cyprisme::readCyprismeFromMemory(bytes);
    CYPRISME_CHECK(head.hasValue() && read.hasValue());
    if (!head || !read) return;
    cyprisme::u64 tableOffset = 0;
    for (const auto& s : head.value().sections) {
        if (s.type == cyprisme::SectionType::StreamingPageTable) tableOffset = s.offset;
    }

    const auto put = [&bytes](std::size_t at, auto value) {
        std::vector<cyprisme::u8> damaged = bytes;
        std::memcpy(damaged.data() + at, &value, sizeof(value));
        return damaged;
    };
    struct Case {
        const char* what;
        std::vector<cyprisme::u8> file;
        cyprisme::StatusCode expected;
    };
    std::vector<Case> cases;
    cases.push_back({"8 million sections", put(24u, cyprisme::u32{0x00800000u}), cyprisme::StatusCode::CorruptData});
    cases.push_back({"4 billion sections", put(24u, cyprisme::u32{0xFFFFFFFFu}), cyprisme::StatusCode::CorruptData});
    cases.push_back({"directory past the end", put(28u, cyprisme::u32{0xFFFFFFF0u}), cyprisme::StatusCode::CorruptData});
    cases.push_back({"version 65535", put(8u, cyprisme::u16{65535u}), cyprisme::StatusCode::UnsupportedVersion});
    cases.push_back({"version 1", put(8u, cyprisme::u16{1u}), cyprisme::StatusCode::UnsupportedVersion});
    cases.push_back({"size past the end", put(32u, static_cast<cyprisme::u64>(bytes.size() + 16u)), cyprisme::StatusCode::CorruptData});
    cases.push_back({"section past the end", put(64u + 24u * 4u + 8u, cyprisme::u64{1ull << 40u}), cyprisme::StatusCode::CorruptData});
    cases.push_back({"magic", put(0u, 'X'), cyprisme::StatusCode::CorruptData});
    cases.push_back({"cut in the directory", {bytes.begin(), bytes.begin() + 100}, cyprisme::StatusCode::CorruptData});
    cases.push_back({"cut in the header", {bytes.begin(), bytes.begin() + 40}, cyprisme::StatusCode::CorruptData});
    cases.push_back({"empty", {}, cyprisme::StatusCode::CorruptData});

    const auto& asset = read.value();
    cyprisme::ReadOptions noHash{};
    noHash.verifyContentHash = false;
    for (const Case& c : cases) {
        const std::string name = writeTemporaryFile("cyprisme_damaged.cyprisme", c.file);
        cyprisme::StatusCode codes[4] = {};
        bool threw = false;
        const std::size_t largest = largestAllocation(
            [&] {
                codes[0] = cyprisme::readCyprismePageFromFile(name, asset, 1u).code();
                codes[1] = cyprisme::FilePageIoBackend::create(name).code();
                codes[2] = cyprisme::readCyprismeFromFile(name, noHash).code();
                codes[3] = c.file.empty() ? c.expected : cyprisme::MappedFilePageIoBackend::create(name).code();
            },
            threw);
        for (const auto code : codes) {
            if (threw || code != c.expected) {
                std::fprintf(stderr, "damaged file: %s: code %u\n", c.what, static_cast<unsigned>(code));
            }
            CYPRISME_CHECK(!threw && code == c.expected);
        }
        CYPRISME_CHECK(largest <= bytes.size() + 4096u);
    }

    // A page of 4 GB in the page table: the loader allocated it before it read.
    const std::size_t compressedSize = static_cast<std::size_t>(tableOffset) + 4u + 1u * 56u + 24u;
    cyprisme::u32 stored = 0;
    std::memcpy(&stored, bytes.data() + compressedSize, sizeof(stored));
    if (stored != asset.pageTable[1].compressedSize) {
        CYPRISME_CHECK(stored == asset.pageTable[1].compressedSize);
        return;
    }
    const std::string name =
        writeTemporaryFile("cyprisme_damaged.cyprisme", put(compressedSize, cyprisme::u32{0xF0000000u}));
    for (const bool rootOnly : {false, true}) {
        cyprisme::ReadOptions options = noHash;
        options.loadAllPages = !rootOnly;
        options.loadRootPageOnly = rootOnly;
        CYPRISME_CHECK(cyprisme::readCyprismeFromFile(name, options).code() == cyprisme::StatusCode::CorruptData);
    }
    std::error_code ec;
    std::filesystem::remove(name, ec);
}

// B11 (audit of 2026-12-22): the writer made the page table again from the pages in memory. An asset opened
// in part, then saved, lost the rest of its file without a word: 54 pages became 1.
void testPartialAssetIsNotWritten() {
    auto mesh = cyprisme::testutil::makeTorus(48, 24, 300.0f, 80.0f);
    mesh.materials[0].flags = cyprisme::SurfaceFlags::AlphaTested;
    mesh.skeleton.push_back({"root"});
    mesh.skinBoneIndices.assign(mesh.positions.size(), {0, 0, 0, 0});
    mesh.skinBoneWeights.assign(mesh.positions.size(), {1.0f, 0.0f, 0.0f, 0.0f});
    mesh.morphTargets.push_back({"open", 0.0f, {{3u, {0.0f, 0.0f, 5.0f}, {}}}, {}});
    mesh.userChunks.push_back({0x41424344u, {1u, 2u, 3u}});
    const std::vector<cyprisme::u8> alpha(16u * 16u, 200u);
    const cyprisme::AlphaTextureView textures[1] = {{alpha.data(), 16u, 16u, 1u, 16u}};
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 10u * 1024u;
    auto cooked = cyprisme::cookMesh(mesh, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    auto omm = cyprisme::buildOpacityMicromapsForBlas(cooked.value().asset, 0u, textures);
    CYPRISME_CHECK(omm.hasValue());
    if (!omm) return;
    cooked.value().asset.ommData = omm.takeValue();
    const auto written = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    CYPRISME_CHECK(written.hasValue());
    if (!written) return;
    const auto& bytes = written.value();

    // Whole: the same bytes.
    const auto whole = cyprisme::readCyprismeFromMemory(bytes);
    CYPRISME_CHECK(whole.hasValue() && whole.value().pages.size() >= 3u);
    const auto again = cyprisme::writeCyprismeToMemory(whole.value());
    CYPRISME_CHECK(again.hasValue() && again.value() == bytes);

    const auto refuses = [&](auto&& change, const char* what) {
        cyprisme::ReadOptions options{};
        change(options);
        const auto part = cyprisme::readCyprismeFromMemory(bytes, options);
        const bool refused = part.hasValue() && cyprisme::writeCyprismeToMemory(part.value()).code() ==
                                                    cyprisme::StatusCode::InvalidArgument;
        if (!refused) {
            std::fprintf(stderr, "written without %s\n", what);
        }
        return refused;
    };
    using Options = cyprisme::ReadOptions;
    CYPRISME_CHECK(refuses([](Options& o) { o.loadAllPages = false; o.loadRootPageOnly = true; }, "its other pages"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadAllPages = false; }, "any page"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadProxiesOnly = true; }, "anything but its proxies"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadSkeletal = false; }, "its skeleton"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadMorphTargets = false; }, "its morph targets"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadRtMetadata = false; }, "its ray tracing data"));
    CYPRISME_CHECK(refuses([](Options& o) { o.loadUserChunks = false; }, "its user chunks"));
    CYPRISME_CHECK(refuses([](Options& o) { o.skipShadingAttributes = true; }, "its normals"));

    // The file it was read from is not touched by a refused save.
    const std::string name = writeTemporaryFile("cyprisme_partial.cyprisme", bytes);
    Options rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    auto part = cyprisme::readCyprismeFromFile(name, rootOnly);
    CYPRISME_CHECK(part.hasValue());
    CYPRISME_CHECK(!cyprisme::writeCyprismeToFile(part.value(), name));
    CYPRISME_CHECK(std::filesystem::file_size(name) == bytes.size());
    std::error_code ec;
    std::filesystem::remove(name, ec);

    // Once every page is there, it is whole again.
    auto& asset = part.value();
    for (const auto& desc : asset.pageTable) {
        if (asset.findResidentPage(desc.pageIndex) == nullptr) {
            CYPRISME_CHECK(!cyprisme::writeCyprismeToMemory(asset));
            auto page = cyprisme::readCyprismePageFromMemory(bytes, asset, desc.pageIndex);
            CYPRISME_CHECK(page.hasValue());
            if (page) asset.pages.push_back(page.takeValue());
        }
    }
    const auto completed = cyprisme::writeCyprismeToMemory(asset);
    CYPRISME_CHECK(completed.hasValue() && completed.value() == bytes);
}

// O1 (audit of 2026-12-22): a file was read whole, and hashed whole, even for one page of it.
void testPartialReadsReadAPart() {
    auto mesh = cyprisme::testutil::makeTorus(160, 80, 300.0f, 80.0f);
    mesh.userChunks.push_back({0x41424344u, std::vector<cyprisme::u8>(300000u, 7u)});
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.buildCollisionProxy = true;
    settings.targetPageSizeBytes = 16u * 1024u;
    const auto cooked = cyprisme::cookMesh(mesh, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    const auto written = cyprisme::writeCyprismeToMemory(cooked.value().asset);
    const auto head = cyprisme::inspectCyprismeHeader(written.value());
    const auto whole = cyprisme::readCyprismeFromMemory(written.value());
    CYPRISME_CHECK(written.hasValue() && head.hasValue() && whole.hasValue());
    const auto& bytes = written.value();
    const std::string name = writeTemporaryFile("cyprisme_partial_read.cyprisme", bytes);
    cyprisme::u64 blobOffset = 0;
    for (const auto& s : head.value().sections) {
        if (s.type == cyprisme::SectionType::StreamingPagesBlob) blobOffset = s.offset;
    }

    // Same content from the file and from memory, whatever the options (on a small mesh).
    auto smallMesh = cyprisme::testutil::makeTorus(32, 16, 300.0f, 80.0f);
    smallMesh.userChunks.push_back({0x41424344u, {1u, 2u, 3u}});
    smallMesh.skeleton.push_back({"root"});
    smallMesh.skinBoneIndices.assign(smallMesh.positions.size(), {0, 0, 0, 0});
    smallMesh.skinBoneWeights.assign(smallMesh.positions.size(), {1.0f, 0.0f, 0.0f, 0.0f});
    smallMesh.morphTargets.push_back({"open", 0.0f, {{3u, {0.0f, 0.0f, 5.0f}, {}}}, {}});
    settings.targetPageSizeBytes = 8u * 1024u;
    const auto smallCooked = cyprisme::cookMesh(smallMesh, settings);
    const auto smallWritten = cyprisme::writeCyprismeToMemory(smallCooked.value().asset);
    CYPRISME_CHECK(smallWritten.hasValue());
    const std::string smallName = writeTemporaryFile("cyprisme_partial_small.cyprisme", smallWritten.value());
    const auto content = [](cyprisme::Result<cyprisme::CyprismeAsset> read) {
        CYPRISME_CHECK(read.hasValue());
        cyprisme::CyprismeAsset asset = read.takeValue();
        std::vector<cyprisme::u8> out;
        for (const auto& d : asset.pageTable) {
            out.push_back(static_cast<cyprisme::u8>(d.pageHash64));
        }
        out.push_back(asset.hasSkippedSections ? 1u : 0u);
        // Whole on purpose, for the writer to give the bytes of all there is.
        asset.pageTable.clear();
        asset.hasSkippedSections = false;
        for (auto& page : asset.pages) page.skippedAttributes = false;
        cyprisme::WriteOptions quick{};
        quick.vertexCompressionLevel = 0;
        quick.workerThreadCount = 1u;
        const auto again = cyprisme::writeCyprismeToMemory(asset, quick);
        CYPRISME_CHECK(again.hasValue());
        out.insert(out.end(), again.value().begin(), again.value().end());
        return out;
    };
    for (cyprisme::u32 bits = 0; bits < 256u; ++bits) {
        cyprisme::ReadOptions options{};
        options.verifyContentHash = (bits & 1u) == 0u;
        options.loadAllPages = (bits & 2u) == 0u;
        options.loadRootPageOnly = (bits & 4u) != 0u;
        options.loadProxiesOnly = (bits & 8u) != 0u;
        options.loadUserChunks = (bits & 16u) == 0u;
        options.loadRtMetadata = (bits & 32u) == 0u;
        options.skipShadingAttributes = (bits & 64u) != 0u;
        options.loadSkeletal = options.loadMorphTargets = (bits & 128u) == 0u;
        CYPRISME_CHECK(content(cyprisme::readCyprismeFromFile(smallName, options)) ==
                       content(cyprisme::readCyprismeFromMemory(smallWritten.value(), options)));
    }

    // The root page only: nothing as large as the file is allocated, nor its large user chunk when it is
    // not asked for.
    cyprisme::ReadOptions rootOnly{};
    rootOnly.loadAllPages = false;
    rootOnly.loadRootPageOnly = true;
    rootOnly.loadUserChunks = false;
    bool threw = false;
    std::size_t largest =
        largestAllocation([&] { CYPRISME_CHECK(cyprisme::readCyprismeFromFile(name, rootOnly).hasValue()); }, threw);
    CYPRISME_CHECK(!threw && largest < 200000u && bytes.size() > 1000000u);

    // Damage in a page that is not asked for is not seen; in one that is, its own hash tells.
    const auto& table = whole.value().pageTable;
    std::size_t root = 0;
    std::size_t other = 0;
    for (std::size_t p = 0; p < table.size(); ++p) {
        (table[p].isRootPage() || table[p].pageIndex == 0u ? root : other) = p;
    }
    for (const std::size_t p : {root, other}) {
        std::vector<cyprisme::u8> damaged = bytes;
        damaged[static_cast<std::size_t>(blobOffset + table[p].blobOffset) + table[p].compressedSize / 2u] ^= 0x40u;
        writeTemporaryFile("cyprisme_partial_read.cyprisme", damaged);
        const auto code = cyprisme::readCyprismeFromFile(name, rootOnly).code();
        CYPRISME_CHECK(code == (p == root ? cyprisme::StatusCode::ChecksumMismatch : cyprisme::StatusCode::Ok));
        // Every page: the hash of the file, as before.
        CYPRISME_CHECK(cyprisme::readCyprismeFromFile(name).code() == cyprisme::StatusCode::ChecksumMismatch);
    }
    std::error_code ec;
    std::filesystem::remove(name, ec);
    std::filesystem::remove(smallName, ec);
}

// B14 (audit of 2026-12-22): the file was emptied, then written: a full disk, or a cook that is stopped,
// lost the one that was there. At any time, the file is the old one or the new one, whole.
void testFilesAreReplacedWhole() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "cyprisme_replaced_files";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder);
    const auto fileCount = [&] {
        return std::distance(std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator{});
    };
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    auto cooked = cyprisme::cookMesh(cyprisme::testutil::makeTorus(64, 32, 300.0f, 80.0f), settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) return;
    auto& asset = cooked.value().asset;
    asset.userChunks.push_back({0x41424344u, std::vector<cyprisme::u8>(4000000u, 7u)}); // long to write

    using Write = std::function<cyprisme::Status(const std::string&)>;
    const std::pair<const char*, Write> writers[] = {
        {"asset.cyprisme", [&](const std::string& name) { return cyprisme::writeCyprismeToFile(asset, name); }},
#if defined(CYPRISME_WITH_GLTF) && CYPRISME_WITH_GLTF
        {"asset.glb", [&](const std::string& name) { return cyprisme::exportDebugGlbToFile(asset, name); }},
#endif
    };
    for (const auto& [fileName, write] : writers) {
        const std::filesystem::path path = folder / fileName;
        const std::string name = path.string();
        CYPRISME_CHECK(write(name).isOk());
        const auto size = std::filesystem::file_size(path);

        std::atomic<bool> stop{false};
        std::atomic<std::size_t> looks{0u};
        std::size_t incomplete = 0;
        std::thread observer([&] {
            while (!stop.load()) {
                std::error_code error;
                const auto now = std::filesystem::file_size(path, error);
                ++looks;
                incomplete += error || now != size ? 1u : 0u;
            }
        });
        // On a busy machine the observer may get little time: write until it has looked enough.
        int writes = 0;
        for (std::size_t before = 0; writes < 20 || (looks.load() < 200u && writes < 2000); ++writes) {
            CYPRISME_CHECK(write(name).isOk());
            for (int i = 0; i < 100 && looks.load() == before; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            before = looks.load();
        }
        stop = true;
        observer.join();
        std::printf("[INFO] %s written %d times: incomplete %zu times out of %zu looks\n", fileName, writes, incomplete,
                    looks.load());
        CYPRISME_CHECK(looks.load() >= 200u && incomplete == 0u);
    }
    const auto files = fileCount();
    CYPRISME_CHECK(files == static_cast<std::ptrdiff_t>(std::size(writers))); // nothing else is left

    // A file that cannot be replaced is left as it was, and the caller knows.
    const std::filesystem::path path = folder / "asset.cyprisme";
    const auto readOnly = std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
                          std::filesystem::perms::others_write;
    std::filesystem::permissions(path, readOnly, std::filesystem::perm_options::remove);
    asset.userChunks.clear();
    CYPRISME_CHECK(cyprisme::writeCyprismeToFile(asset, path.string()).code == cyprisme::StatusCode::IoError);
    std::filesystem::permissions(path, readOnly, std::filesystem::perm_options::add);
    const auto kept = cyprisme::readCyprismeFromFile(path.string());
    CYPRISME_CHECK(kept.hasValue() && kept.value().userChunks.size() == 1u);
    CYPRISME_CHECK(fileCount() == files);
    CYPRISME_CHECK(cyprisme::writeCyprismeToFile(asset, (folder / "missing" / "a.cyprisme").string()).code ==
                   cyprisme::StatusCode::IoError);
    CYPRISME_CHECK(cyprisme::writeCyprismeToFile(asset, folder.string()).code == cyprisme::StatusCode::IoError);
    CYPRISME_CHECK(cyprisme::writeCyprismeToFile(asset, "").code == cyprisme::StatusCode::IoError);
    {
        // Pages are being read from it: the backend keeps the old file, whole, whether the system lets
        // the name go to the new one or not.
        const auto backend = cyprisme::FilePageIoBackend::create(path.string());
        CYPRISME_CHECK(backend.hasValue());
        const auto before = std::filesystem::file_size(path);
        const bool replaced = cyprisme::writeCyprismeToFile(asset, path.string()).isOk();
        CYPRISME_CHECK((std::filesystem::file_size(path) != before) == replaced);
        std::vector<cyprisme::u8> last(16u);
        CYPRISME_CHECK(backend.value()->readRange(before - last.size(), last.size(), last).isOk());
    }
    CYPRISME_CHECK(fileCount() == files);
    std::filesystem::remove_all(folder, ec);
}

int main() {
    testParallelTangentsAreBitIdentical();
    testMappedFilePageIoBackend();
    testDeterministicParallelBatchCooking();
    testZeroCopyPageDecodeAndStreaming();
    testFileNamesAreUtf8();
    testDamagedFilesAreRefused();
    testPartialAssetIsNotWritten();
    testPartialReadsReadAPart();
    testFilesAreReplacedWhole();

    if (gFailures != 0) {
        std::fprintf(stderr, "V03FeaturesRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("V03FeaturesRegression PASSED\n");
    return 0;
}
