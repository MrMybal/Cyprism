#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"
#include "cyprisme/runtime/PageStreamer.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace cyprisme {

/// Engine-pluggable I/O range reader for streaming pages (DirectStorage, io_uring, mmap, file, memory).
class IPageIoBackend {
public:
    virtual ~IPageIoBackend() = default;

    /// Returns the absolute file/buffer byte offset of the `StreamingPagesBlob` section.
    [[nodiscard]] virtual u64 pagesBlobBaseOffset() const noexcept = 0;

    /// Reads `size` bytes starting at absolute byte offset `offset` into `dst`.
    /// Must be thread-safe if used with `AsyncPageLoader::startWorker()`.
    [[nodiscard]] virtual Status readRange(u64 offset, std::size_t size,
                                           MutableByteSpan dst) const = 0;

    /// Optional zero-copy access for memory-resident backends (memory buffer, mmap): returns the
    /// bytes of [offset, offset + size) if they stay valid for the backend lifetime, else empty.
    /// When non-empty, the loader decodes straight from it and skips `readRange`'s copy.
    [[nodiscard]] virtual ByteSpan viewRange(u64 offset, std::size_t size) const noexcept {
        (void)offset;
        (void)size;
        return {};
    }
};

/// Built-in zero-copy memory backend for in-memory `.cyprisme` buffers.
/// The backend does NOT own `fileBytes`: the buffer must outlive the backend and every loader
/// (and worker) using it.
class MemoryPageIoBackend final : public IPageIoBackend {
public:
    [[nodiscard]] static Result<std::shared_ptr<MemoryPageIoBackend>> create(ByteSpan fileBytes);

    [[nodiscard]] u64 pagesBlobBaseOffset() const noexcept override {
        return blobBaseOffset_;
    }

    [[nodiscard]] Status readRange(u64 offset, std::size_t size,
                                   MutableByteSpan dst) const override;
    [[nodiscard]] ByteSpan viewRange(u64 offset, std::size_t size) const noexcept override;

private:
    MemoryPageIoBackend(ByteSpan bytes, u64 blobBase) noexcept
        : bytes_(bytes), blobBaseOffset_(blobBase) {}

    ByteSpan bytes_;
    u64 blobBaseOffset_ = 0;
};

/// Built-in disk backend. Keeps one OS file handle open and issues positional reads
/// (`ReadFile` + OVERLAPPED offset on Windows, `pread` on POSIX): thread-safe, no per-read open.
class FilePageIoBackend final : public IPageIoBackend {
public:
    ~FilePageIoBackend() override;

    FilePageIoBackend(const FilePageIoBackend&) = delete;
    FilePageIoBackend& operator=(const FilePageIoBackend&) = delete;

    [[nodiscard]] static Result<std::shared_ptr<FilePageIoBackend>> create(
        std::string_view filePath);

    [[nodiscard]] u64 pagesBlobBaseOffset() const noexcept override {
        return blobBaseOffset_;
    }

    [[nodiscard]] Status readRange(u64 offset, std::size_t size,
                                   MutableByteSpan dst) const override;

private:
    struct Impl;
    FilePageIoBackend(std::unique_ptr<Impl> impl, u64 blobBase) noexcept;

    std::unique_ptr<Impl> impl_;
    u64 blobBaseOffset_ = 0;
};

/// Built-in OS memory-mapped file backend (`MapViewOfFile` on Windows, `mmap` on POSIX)
/// for zero-syscall, thread-safe streaming page reads directly from OS page cache.
class MappedFilePageIoBackend final : public IPageIoBackend {
public:
    ~MappedFilePageIoBackend() override;

    MappedFilePageIoBackend(const MappedFilePageIoBackend&) = delete;
    MappedFilePageIoBackend& operator=(const MappedFilePageIoBackend&) = delete;

    [[nodiscard]] static Result<std::shared_ptr<MappedFilePageIoBackend>> create(
        std::string_view filePath);

    [[nodiscard]] u64 pagesBlobBaseOffset() const noexcept override {
        return blobBaseOffset_;
    }

    [[nodiscard]] Status readRange(u64 offset, std::size_t size,
                                   MutableByteSpan dst) const override;
    [[nodiscard]] ByteSpan viewRange(u64 offset, std::size_t size) const noexcept override;

    /// Direct read-only view of the mapped `.cyprisme` file bytes.
    [[nodiscard]] ByteSpan mappedBytes() const noexcept {
        return {mappedData_, mappedSize_};
    }

private:
    struct Impl;
    MappedFilePageIoBackend(std::unique_ptr<Impl> impl, const u8* data, std::size_t size,
                            u64 blobBase) noexcept;

    std::unique_ptr<Impl> impl_;
    const u8* mappedData_ = nullptr;
    std::size_t mappedSize_ = 0;
    u64 blobBaseOffset_ = 0;
};

struct PageLoadRequest {
    u32 pageIndex = 0;
    u32 priority = 0; // higher value = loaded earlier
    bool skipShadingAttributes = false;
};

struct PageLoadCompletion {
    u32 pageIndex = 0;
    Status status = Status::ok();
    MeshletPageData page{};
};

/// Who decodes pages in the background. The loader hands it pieces of work; the executor runs each of
/// them once, later, on a thread of its own (Cyngine gives its pool's background threads). The
/// executor must outlive the loader's background work (see `AsyncPageLoader::stopWorker`).
class IPageExecutor {
public:
    virtual ~IPageExecutor() = default;
    virtual void post(std::function<void()> work) = 0;
};

/// Non-blocking streaming page loader supporting both background execution and deterministic
/// synchronous `pumpOne()` execution for single-threaded engines or unit tests.
///
/// In the background, a "runner" (one piece of work handed to the executor) decodes one page, then
/// hands itself over again while pages are pending, so the executor's other work gets its turn
/// between two pages. At most `workerCount` runners exist at a time. With an executor of the host
/// the loader owns no thread; `startWorker()` / `startWorkers(n)` create the loader's own.
class AsyncPageLoader {
public:
    AsyncPageLoader();
    ~AsyncPageLoader();

    AsyncPageLoader(const AsyncPageLoader&) = delete;
    AsyncPageLoader& operator=(const AsyncPageLoader&) = delete;

    /// Binds an I/O backend and asset page table metadata. Stops any running worker before rebinding.
    void initialize(std::shared_ptr<const IPageIoBackend> backend, const CyprismeAsset& asset);

    /// Decodes in the background on `executor`, one page at a time. Same as `startWorkers(executor, 1)`.
    void startWorker(IPageExecutor& executor);

    /// Decodes in the background on `executor`, up to `workerCount` pages at a time (0 counts as 1).
    /// Decoding is CPU-bound, so several raise streaming throughput. Idempotent while running.
    /// Starts no thread; pages queued from now on are handed to the executor.
    void startWorkers(IPageExecutor& executor, u32 workerCount);

    /// Standalone use: decodes on one thread the loader creates. Same as `startWorkers(1)`.
    void startWorker();

    /// Standalone use: decodes on `workerCount` threads the loader creates (0 = hardware
    /// concurrency) and joins in `stopWorker`. Idempotent while running.
    void startWorkers(u32 workerCount);

    /// Stops handing work to the executor and waits until what was handed has ended (and joins the
    /// loader's own threads). Pending requests stay queued: `pumpOne`, or the next start, serves
    /// them. Not from the executor's own work.
    void stopWorker();

    /// Enqueues a page load request (deduplicates already pending/in-flight requests).
    /// Returns true if newly queued, false if invalid or already pending.
    bool enqueue(const PageLoadRequest& request);

    /// Cancels a pending (not yet started) request for `pageIndex`.
    bool cancelPending(u32 pageIndex);

    /// Synchronously executes one pending load request on the calling thread (returns true if work was done).
    bool pumpOne();

    /// Drains all completed page loads into `outCompletions` (non-blocking).
    void pollCompletions(std::vector<PageLoadCompletion>& outCompletions);

    /// Drains completed pages, installs them into `asset.pages`, and updates `PageStreamer` residency.
    /// Those that failed go to `PageStreamer::failedPages`, with the reason, and are tried again later.
    /// Returns the number of pages installed.
    u32 applyCompletions(PageStreamer& streamer, CyprismeAsset& asset, u64 frameIndex);

    [[nodiscard]] std::size_t pendingCount() const;

private:
    struct InternalJob {
        PageLoadRequest req;
        StreamingPageDesc desc;
        /// Dense slot of the page in `pageTable_` (indexes `inFlightMask_`).
        u32 slot = 0;
        /// Binding generation, so completions of a previous `initialize()` are dropped.
        u64 generation = 0;
        std::shared_ptr<const IPageIoBackend> backend;
        PositionQuantizationMode posMode = PositionQuantizationMode::Unorm16;
    };

    [[nodiscard]] static PageLoadCompletion executeJob(const InternalJob& job);
    void finishJob(const InternalJob& job, PageLoadCompletion&& comp);
    [[nodiscard]] bool findSlot(u32 pageIndex, u32& slot) const noexcept;
    void startOn(IPageExecutor& executor, u32 workerCount, std::unique_lock<std::mutex>& lock);
    /// Hands the executor the runners that are missing. Unlocks `lock`.
    void startRunners(std::unique_lock<std::mutex>& lock);
    void runOne();

    class OwnedThreads; ///< the executor behind `startWorkers(u32)`

    std::shared_ptr<const IPageIoBackend> backend_;
    std::vector<StreamingPageDesc> pageTable_;
    PositionQuantizationMode posMode_ = PositionQuantizationMode::Unorm16;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<InternalJob> pending_;
    std::vector<u8> inFlightMask_;
    std::vector<PageLoadCompletion> completed_;
    u64 generation_ = 0;
    IPageExecutor* executor_ = nullptr; ///< null: nothing runs in the background
    u32 maxRunners_ = 0;
    u32 runners_ = 0; ///< pieces of work handed to the executor and not ended
    std::unique_ptr<OwnedThreads> ownedThreads_;
};

} // namespace cyprisme
