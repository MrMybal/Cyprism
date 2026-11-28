#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/core/Types.h"
#include "cyprisme/runtime/Asset.h"
#include "cyprisme/runtime/PageStreamer.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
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

/// Non-blocking streaming page loader supporting both background worker execution and deterministic
/// synchronous `pumpOne()` execution for single-threaded engines or unit tests.
class AsyncPageLoader {
public:
    AsyncPageLoader();
    ~AsyncPageLoader();

    AsyncPageLoader(const AsyncPageLoader&) = delete;
    AsyncPageLoader& operator=(const AsyncPageLoader&) = delete;

    /// Binds an I/O backend and asset page table metadata. Stops any running worker before rebinding.
    void initialize(std::shared_ptr<const IPageIoBackend> backend, const CyprismeAsset& asset);

    /// Starts one background decode worker thread (idempotent). Same as `startWorkers(1)`.
    void startWorker();

    /// Starts `workerCount` background decode threads (0 = hardware concurrency). Decoding is
    /// CPU-bound, so several workers raise streaming throughput. Idempotent while running.
    void startWorkers(u32 workerCount);

    /// Cleanly drains/stops the background worker threads.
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
    void workerLoop();

    std::shared_ptr<const IPageIoBackend> backend_;
    std::vector<StreamingPageDesc> pageTable_;
    PositionQuantizationMode posMode_ = PositionQuantizationMode::Unorm16;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<InternalJob> pending_;
    std::vector<u8> inFlightMask_;
    std::vector<PageLoadCompletion> completed_;
    bool stopRequested_ = false;
    u64 generation_ = 0;
    std::vector<std::thread> workers_;
};

} // namespace cyprisme
