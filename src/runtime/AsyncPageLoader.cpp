#include "detail/Trace.h"
#include "cyprisme/runtime/AsyncPageLoader.h"
#include "cyprisme/runtime/Reader.h"
#include "detail/FilePath.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cyprisme {

#if defined(_WIN32)
namespace {

/// The path, which is UTF-8, as the system takes it. CreateFileA reads it in the code page of the
/// machine: a folder with an accent or any non-Latin name was not found.
[[nodiscard]] std::wstring widePath(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(length > 0 ? static_cast<std::size_t>(length) : 0u, L'\0');
    if (length > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
    }
    return wide;
}

} // namespace
#endif

Result<std::shared_ptr<MemoryPageIoBackend>> MemoryPageIoBackend::create(ByteSpan fileBytes) {
    auto hdrRes = inspectCyprismeHeader(fileBytes);
    if (!hdrRes) {
        return hdrRes.status();
    }
    for (const auto& s : hdrRes.value().sections) {
        if (s.type == SectionType::StreamingPagesBlob) {
            return std::shared_ptr<MemoryPageIoBackend>(
                new MemoryPageIoBackend(fileBytes, s.offset));
        }
    }
    return Result<std::shared_ptr<MemoryPageIoBackend>>::error(
        StatusCode::NotFound, "Missing StreamingPagesBlob section");
}

Status MemoryPageIoBackend::readRange(u64 offset, std::size_t size, MutableByteSpan dst) const {
    if (dst.size() < size) {
        return Status::error(StatusCode::BufferTooSmall, "Destination buffer too small");
    }
    if (offset > bytes_.size() || size > bytes_.size() - static_cast<std::size_t>(offset)) {
        return Status::error(StatusCode::OutOfBounds, "Read range out of bounds");
    }
    if (size > 0u) {
        std::memcpy(dst.data(), bytes_.data() + static_cast<std::size_t>(offset), size);
    }
    return Status::ok();
}

ByteSpan MemoryPageIoBackend::viewRange(u64 offset, std::size_t size) const noexcept {
    if (offset > bytes_.size() || size > bytes_.size() - static_cast<std::size_t>(offset)) {
        return {};
    }
    return bytes_.subspan(static_cast<std::size_t>(offset), size);
}

struct FilePageIoBackend::Impl {
#if defined(_WIN32)
    HANDLE fileHandle = INVALID_HANDLE_VALUE;
    ~Impl() noexcept {
        if (fileHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(fileHandle);
        }
    }
#else
    int fd = -1;
    ~Impl() noexcept {
        if (fd >= 0) {
            close(fd);
        }
    }
#endif
};

FilePageIoBackend::FilePageIoBackend(std::unique_ptr<Impl> impl, u64 blobBase) noexcept
    : impl_(std::move(impl)), blobBaseOffset_(blobBase) {}

FilePageIoBackend::~FilePageIoBackend() = default;

Result<std::shared_ptr<FilePageIoBackend>> FilePageIoBackend::create(std::string_view filePath) {
    std::ifstream file(detail::utf8Path(filePath), std::ios::binary); // UTF-8 name: see utf8Path()
    if (!file) {
        return Result<std::shared_ptr<FilePageIoBackend>>::error(StatusCode::IoError,
                                                                 "Failed to open .cyprisme file");
    }
    std::vector<u8> head(kCyprismeHeaderSize);
    if (!file.read(reinterpret_cast<char*>(head.data()), kCyprismeHeaderSize)) {
        return Result<std::shared_ptr<FilePageIoBackend>>::error(StatusCode::IoError,
                                                                 "Failed to read header");
    }
    if (std::memcmp(head.data(), kCyprismeMagic, sizeof(kCyprismeMagic)) != 0) {
        return Result<std::shared_ptr<FilePageIoBackend>>::error(StatusCode::CorruptData,
                                                                 "Invalid Cyprisme magic");
    }
    const auto readU32Le = [](const u8* p) noexcept -> u32 {
        return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8u) |
               (static_cast<u32>(p[2]) << 16u) | (static_cast<u32>(p[3]) << 24u);
    };
    const auto readU64Le = [](const u8* p) noexcept -> u64 {
        u64 v = 0;
        for (unsigned i = 0; i < 8u; ++i) {
            v |= static_cast<u64>(p[i]) << (i * 8u);
        }
        return v;
    };

    const u32 sectionCount = readU32Le(head.data() + 24);
    const u32 dirOffset = readU32Le(head.data() + 28);
    const std::size_t dirBytes = static_cast<std::size_t>(sectionCount) * 24u;
    std::vector<u8> dir(dirBytes);
    file.seekg(static_cast<std::streamoff>(dirOffset), std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(dir.data()), static_cast<std::streamsize>(dirBytes))) {
        return Result<std::shared_ptr<FilePageIoBackend>>::error(StatusCode::IoError,
                                                                 "Failed to read directory");
    }

    for (u32 i = 0; i < sectionCount; ++i) {
        const u8* entry = dir.data() + static_cast<std::size_t>(i) * 24u;
        const auto type = static_cast<SectionType>(readU32Le(entry));
        if (type == SectionType::StreamingPagesBlob) {
            const u64 blobOffset = readU64Le(entry + 8);
            auto impl = std::make_unique<Impl>();
            const std::string pathStr(filePath);
#if defined(_WIN32)
            impl->fileHandle =
                CreateFileW(widePath(pathStr).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
            if (impl->fileHandle == INVALID_HANDLE_VALUE) {
                return Result<std::shared_ptr<FilePageIoBackend>>::error(
                    StatusCode::IoError, "CreateFileW failed for .cyprisme page reads");
            }
#else
            impl->fd = open(pathStr.c_str(), O_RDONLY | O_CLOEXEC);
            if (impl->fd < 0) {
                return Result<std::shared_ptr<FilePageIoBackend>>::error(
                    StatusCode::IoError, "open() failed for .cyprisme page reads");
            }
#endif
            return std::shared_ptr<FilePageIoBackend>(
                new FilePageIoBackend(std::move(impl), blobOffset));
        }
    }

    return Result<std::shared_ptr<FilePageIoBackend>>::error(
        StatusCode::NotFound, "Missing StreamingPagesBlob section");
}

Status FilePageIoBackend::readRange(u64 offset, std::size_t size, MutableByteSpan dst) const {
    if (dst.size() < size) {
        return Status::error(StatusCode::BufferTooSmall, "Destination buffer too small");
    }
    std::size_t done = 0;
    while (done < size) {
        const std::size_t chunk = std::min<std::size_t>(size - done, 1u << 30u);
        const u64 at = offset + done;
#if defined(_WIN32)
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(at >> 32u);
        DWORD got = 0;
        if (!ReadFile(impl_->fileHandle, dst.data() + done, static_cast<DWORD>(chunk), &got, &ov) ||
            got == 0u) {
            return Status::error(StatusCode::IoError, "Failed to read page byte range from disk");
        }
#else
        const ssize_t got = pread(impl_->fd, dst.data() + done, chunk, static_cast<off_t>(at));
        if (got <= 0) {
            return Status::error(StatusCode::IoError, "Failed to read page byte range from disk");
        }
#endif
        done += static_cast<std::size_t>(got);
    }
    return Status::ok();
}

struct MappedFilePageIoBackend::Impl {
#if defined(_WIN32)
    HANDLE fileHandle = INVALID_HANDLE_VALUE;
    HANDLE mappingHandle = nullptr;
    const void* viewPtr = nullptr;
    ~Impl() noexcept {
        if (viewPtr) {
            UnmapViewOfFile(viewPtr);
        }
        if (mappingHandle) {
            CloseHandle(mappingHandle);
        }
        if (fileHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(fileHandle);
        }
    }
#else
    int fd = -1;
    void* mapPtr = MAP_FAILED;
    std::size_t mapSize = 0;
    ~Impl() noexcept {
        if (mapPtr != MAP_FAILED && mapSize > 0u) {
            munmap(mapPtr, mapSize);
        }
        if (fd >= 0) {
            close(fd);
        }
    }
#endif
};

MappedFilePageIoBackend::MappedFilePageIoBackend(std::unique_ptr<Impl> impl, const u8* data,
                                                 std::size_t size, u64 blobBase) noexcept
    : impl_(std::move(impl)), mappedData_(data), mappedSize_(size), blobBaseOffset_(blobBase) {}

MappedFilePageIoBackend::~MappedFilePageIoBackend() = default;

Result<std::shared_ptr<MappedFilePageIoBackend>> MappedFilePageIoBackend::create(
    std::string_view filePath) {
    auto impl = std::make_unique<Impl>();
    const u8* mappedPtr = nullptr;
    std::size_t fileSize = 0;

#if defined(_WIN32)
    const std::string pathStr(filePath);
    impl->fileHandle = CreateFileW(widePath(pathStr).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl->fileHandle == INVALID_HANDLE_VALUE) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "CreateFileW failed for memory-mapped .cyprisme file");
    }
    LARGE_INTEGER liSize{};
    if (!GetFileSizeEx(impl->fileHandle, &liSize) || liSize.QuadPart <= 0) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "Invalid or empty file size for memory mapping");
    }
    fileSize = static_cast<std::size_t>(liSize.QuadPart);
    impl->mappingHandle =
        CreateFileMappingA(impl->fileHandle, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!impl->mappingHandle) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "CreateFileMappingA failed");
    }
    impl->viewPtr = MapViewOfFile(impl->mappingHandle, FILE_MAP_READ, 0, 0, 0);
    if (!impl->viewPtr) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "MapViewOfFile failed");
    }
    mappedPtr = static_cast<const u8*>(impl->viewPtr);
#else
    const std::string pathStr(filePath);
    impl->fd = open(pathStr.c_str(), O_RDONLY);
    if (impl->fd < 0) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "open() failed for memory-mapped .cyprisme file");
    }
    struct stat st{};
    if (fstat(impl->fd, &st) != 0 || st.st_size <= 0) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "Invalid or empty file size for mmap");
    }
    fileSize = static_cast<std::size_t>(st.st_size);
    impl->mapPtr = mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, impl->fd, 0);
    if (impl->mapPtr == MAP_FAILED) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(StatusCode::IoError,
                                                                       "mmap() failed");
    }
    impl->mapSize = fileSize;
    mappedPtr = static_cast<const u8*>(impl->mapPtr);
#endif

    auto hdrRes = inspectCyprismeHeader(ByteSpan(mappedPtr, fileSize));
    if (!hdrRes) {
        return hdrRes.status();
    }
    for (const auto& sec : hdrRes.value().sections) {
        if (sec.type == SectionType::StreamingPagesBlob) {
            return std::shared_ptr<MappedFilePageIoBackend>(
                new MappedFilePageIoBackend(std::move(impl), mappedPtr, fileSize, sec.offset));
        }
    }
    return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
        StatusCode::NotFound, "Missing StreamingPagesBlob section");
}

ByteSpan MappedFilePageIoBackend::viewRange(u64 offset, std::size_t size) const noexcept {
    if (offset > mappedSize_ || size > mappedSize_ - static_cast<std::size_t>(offset)) {
        return {};
    }
    return {mappedData_ + static_cast<std::size_t>(offset), size};
}

Status MappedFilePageIoBackend::readRange(u64 offset, std::size_t size,
                                          MutableByteSpan dst) const {
    if (dst.size() < size) {
        return Status::error(StatusCode::BufferTooSmall, "Destination buffer too small");
    }
    if (offset > mappedSize_ || size > mappedSize_ - static_cast<std::size_t>(offset)) {
        return Status::error(StatusCode::OutOfBounds, "Mapped read range out of bounds");
    }
    if (size > 0u) {
        std::memcpy(dst.data(), mappedData_ + static_cast<std::size_t>(offset), size);
    }
    return Status::ok();
}

// The executor behind `startWorkers(u32)`: threads of the loader's own, for standalone use. The host
// that gives its own executor (Cyngine) never creates one.
class AsyncPageLoader::OwnedThreads final : public IPageExecutor {
public:
    explicit OwnedThreads(u32 count) {
        threads_.reserve(count);
        try {
            for (u32 i = 0; i < count; ++i) {
                threads_.emplace_back([this]() { loop(); });
            }
        } catch (...) {
            if (threads_.empty()) {
                throw;
            }
            // Thread creation failed (resource exhaustion): fewer threads, same pages.
        }
    }
    ~OwnedThreads() override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_) {
            t.join();
        }
    }
    OwnedThreads(const OwnedThreads&) = delete;
    OwnedThreads& operator=(const OwnedThreads&) = delete;

    void post(std::function<void()> work) override {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            queue_.push_back(std::move(work));
        }
        cv_.notify_one();
    }

private:
    void loop() {
        CYI_THREAD_NAME("Cyprisme.Streaming.Worker");
        std::unique_lock<std::mutex> lock(mutex_);
        while (true) {
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                return;
            }
            std::function<void()> work = std::move(queue_.front());
            queue_.pop_front();
            lock.unlock();
            work();
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};

AsyncPageLoader::AsyncPageLoader() = default;

AsyncPageLoader::~AsyncPageLoader() {
    stopWorker();
}

void AsyncPageLoader::initialize(std::shared_ptr<const IPageIoBackend> backend,
                                 const CyprismeAsset& asset) {
    stopWorker();
    std::lock_guard<std::mutex> lock(mutex_);
    backend_ = std::move(backend);
    pageTable_ = asset.pageTable;
    posMode_ = asset.quantization.positionMode;
    pending_.clear();
    completed_.clear();
    inFlightMask_.assign(pageTable_.size(), 0u);
    ++generation_; // completions from a previous binding (e.g. pumpOne in flight) are dropped
}

void AsyncPageLoader::startWorker(IPageExecutor& executor) {
    startWorkers(executor, 1u);
}

void AsyncPageLoader::startWorkers(IPageExecutor& executor, u32 workerCount) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (executor_ != nullptr) {
        return;
    }
    startOn(executor, workerCount, lock);
}

void AsyncPageLoader::startWorker() {
    startWorkers(1u);
}

void AsyncPageLoader::startWorkers(u32 workerCount) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (executor_ != nullptr) {
        return;
    }
    if (workerCount == 0u) {
        workerCount = std::max(1u, std::thread::hardware_concurrency());
    }
    ownedThreads_ = std::make_unique<OwnedThreads>(workerCount);
    startOn(*ownedThreads_, workerCount, lock);
}

void AsyncPageLoader::startOn(IPageExecutor& executor, u32 workerCount,
                              std::unique_lock<std::mutex>& lock) {
    executor_ = &executor;
    maxRunners_ = std::max(1u, workerCount);
    startRunners(lock); // what was queued before now
}

void AsyncPageLoader::stopWorker() {
    std::unique_ptr<OwnedThreads> owned;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (executor_ == nullptr) {
            return;
        }
        executor_ = nullptr; // no runner hands itself over again from here on
        cv_.wait(lock, [this]() { return runners_ == 0u; });
        maxRunners_ = 0u;
        owned = std::move(ownedThreads_);
    }
    owned.reset(); // joins the loader's own threads, if any: every runner has ended
}

void AsyncPageLoader::startRunners(std::unique_lock<std::mutex>& lock) {
    u32 missing = 0u;
    IPageExecutor* const executor = executor_;
    if (executor != nullptr) {
        const std::size_t wanted = std::min<std::size_t>(maxRunners_, pending_.size());
        missing = wanted > runners_ ? static_cast<u32>(wanted - runners_) : 0u;
        runners_ += missing;
    }
    lock.unlock();
    for (u32 i = 0; i < missing; ++i) {
        executor->post([this]() { runOne(); });
    }
}

void AsyncPageLoader::runOne() {
    InternalJob job{};
    bool haveJob = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (executor_ != nullptr && !pending_.empty()) {
            job = std::move(pending_.front());
            pending_.pop_front();
            haveJob = true;
        }
    }
    if (haveJob) {
        finishJob(job, executeJob(job));
    }
    IPageExecutor* again = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (haveJob && executor_ != nullptr && !pending_.empty()) {
            again = executor_;
        } else {
            --runners_;
            // Notified under the lock: stopWorker() cannot return, and the loader cannot be
            // destroyed, before this runner has let go of it.
            cv_.notify_all();
        }
    }
    if (again != nullptr) {
        again->post([this]() { runOne(); });
    }
}

bool AsyncPageLoader::findSlot(u32 pageIndex, u32& slot) const noexcept {
    if (pageIndex < pageTable_.size() && pageTable_[pageIndex].pageIndex == pageIndex) {
        slot = pageIndex; // dense table (cooker layout): O(1)
        return true;
    }
    for (std::size_t i = 0; i < pageTable_.size(); ++i) {
        if (pageTable_[i].pageIndex == pageIndex) {
            slot = static_cast<u32>(i);
            return true;
        }
    }
    return false;
}

bool AsyncPageLoader::enqueue(const PageLoadRequest& request) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!backend_) {
        return false;
    }
    u32 slot = 0;
    if (!findSlot(request.pageIndex, slot)) {
        return false;
    }
    if (inFlightMask_[slot] != 0u) {
        return false; // Already pending or in-flight
    }
    inFlightMask_[slot] = 1u;

    InternalJob job{};
    job.req = request;
    job.desc = pageTable_[slot];
    job.slot = slot;
    job.generation = generation_;
    job.backend = backend_;
    job.posMode = posMode_;

    // Priority insert (higher priority first, FIFO among equal priorities): binary search.
    const auto it = std::partition_point(
        pending_.begin(), pending_.end(),
        [&request](const InternalJob& j) { return j.req.priority >= request.priority; });
    pending_.insert(it, std::move(job));
    startRunners(lock);
    return true;
}

bool AsyncPageLoader::cancelPending(u32 pageIndex) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(pending_.begin(), pending_.end(),
                           [pageIndex](const InternalJob& j) { return j.req.pageIndex == pageIndex; });
    if (it == pending_.end()) {
        return false;
    }
    const u32 slot = it->slot;
    pending_.erase(it);
    if (slot < inFlightMask_.size()) {
        inFlightMask_[slot] = 0u;
    }
    return true;
}

PageLoadCompletion AsyncPageLoader::executeJob(const InternalJob& job) {
    CYI_SCOPE("Cyprisme.Streaming.LoadPage");
    PageLoadCompletion comp{};
    comp.pageIndex = job.req.pageIndex;

    if (!job.backend) {
        comp.status = Status::error(StatusCode::InvalidArgument, "No I/O backend bound");
        return comp;
    }

    try {
        const u64 base = job.backend->pagesBlobBaseOffset();
        if (job.desc.blobOffset > ~0ull - base) {
            comp.status = Status::error(StatusCode::CorruptData, "Page offset overflows");
            return comp;
        }
        const u64 absOffset = base + job.desc.blobOffset;

        // Memory-resident backends: decode in place, no copy. Otherwise read into a staging buffer
        // that lives for this job only: nothing stays allocated on the thread once the job ended
        // (a thread_local buffer outlived the work, past a host's end-of-run leak count).
        ByteSpan pageBytes = job.backend->viewRange(absOffset, job.desc.compressedSize);
        std::vector<u8> staging;
        if (pageBytes.empty() && job.desc.compressedSize > 0u) {
            staging.resize(job.desc.compressedSize);
            const MutableByteSpan dst(staging.data(), job.desc.compressedSize);
            const Status ioStatus = job.backend->readRange(absOffset, dst.size(), dst);
            if (!ioStatus) {
                comp.status = ioStatus;
                return comp;
            }
            pageBytes = dst;
        }

        auto decRes =
            decodeCyprismePageBlob(pageBytes, job.desc, job.posMode, job.req.skipShadingAttributes);
        if (!decRes) {
            comp.status = decRes.status();
            return comp;
        }
        comp.status = Status::ok();
        comp.page = decRes.takeValue();
    } catch (const std::bad_alloc&) {
        comp.status = Status::error(StatusCode::AllocationFailed, "Out of memory decoding page");
    } catch (...) {
        comp.status = Status::error(StatusCode::InternalError, "Exception while loading page");
    }
    return comp;
}

void AsyncPageLoader::finishJob(const InternalJob& job, PageLoadCompletion&& comp) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (job.generation != generation_) {
        return; // stale: the loader was re-initialized while this job ran
    }
    if (job.slot < inFlightMask_.size()) {
        inFlightMask_[job.slot] = 0u;
    }
    if (comp.status) {
        CYI_COUNTER_ADD(trace::pageLoads, 1);
    } else {
        CYI_COUNTER_ADD(trace::pageFailures, 1);
        CYI_LOG(Warning, "Cyprisme.Streaming", comp.status.message.c_str());
    }
    completed_.push_back(std::move(comp));
}

bool AsyncPageLoader::pumpOne() {
    InternalJob job{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.empty()) {
            return false;
        }
        job = std::move(pending_.front());
        pending_.pop_front();
    }
    finishJob(job, executeJob(job));
    return true;
}

void AsyncPageLoader::pollCompletions(std::vector<PageLoadCompletion>& outCompletions) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_.empty()) {
        return;
    }
    outCompletions.reserve(outCompletions.size() + completed_.size());
    for (auto& c : completed_) {
        outCompletions.push_back(std::move(c));
    }
    completed_.clear();
}

u32 AsyncPageLoader::applyCompletions(PageStreamer& streamer, CyprismeAsset& asset,
                                      u64 frameIndex) {
    CYI_SCOPE("Cyprisme.Streaming.ApplyCompletions");
    std::vector<PageLoadCompletion> done;
    pollCompletions(done);
    u32 installed = 0;

    for (auto& comp : done) {
        if (!comp.status.isOk()) {
            continue;
        }
        const StreamingPageDesc* desc = asset.findPageDesc(comp.pageIndex);
        const u64 sz = desc ? desc->uncompressedSize : 0u;
        if (asset.findResidentPage(comp.pageIndex) == nullptr) {
            asset.pages.push_back(std::move(comp.page));
        }
        streamer.markPageLoaded(comp.pageIndex, sz, frameIndex);
        ++installed;
    }
    return installed;
}

std::size_t AsyncPageLoader::pendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_.size();
}

} // namespace cyprisme
