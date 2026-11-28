#include "cyprisme/runtime/AsyncPageLoader.h"
#include "cyprisme/runtime/Reader.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cyprisme {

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

Result<std::shared_ptr<FilePageIoBackend>> FilePageIoBackend::create(std::string_view filePath) {
    std::ifstream file(std::string(filePath), std::ios::binary);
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
            return std::shared_ptr<FilePageIoBackend>(
                new FilePageIoBackend(std::string(filePath), blobOffset));
        }
    }

    return Result<std::shared_ptr<FilePageIoBackend>>::error(
        StatusCode::NotFound, "Missing StreamingPagesBlob section");
}

Status FilePageIoBackend::readRange(u64 offset, std::size_t size, MutableByteSpan dst) const {
    if (dst.size() < size) {
        return Status::error(StatusCode::BufferTooSmall, "Destination buffer too small");
    }
    std::ifstream file(filePath_, std::ios::binary);
    if (!file) {
        return Status::error(StatusCode::IoError, "Failed to open file for page read");
    }
    file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (size > 0u &&
        !file.read(reinterpret_cast<char*>(dst.data()), static_cast<std::streamsize>(size))) {
        return Status::error(StatusCode::IoError, "Failed to read page byte range from disk");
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
    impl->fileHandle = CreateFileA(pathStr.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl->fileHandle == INVALID_HANDLE_VALUE) {
        return Result<std::shared_ptr<MappedFilePageIoBackend>>::error(
            StatusCode::IoError, "CreateFileA failed for memory-mapped .cyprisme file");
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
    stopRequested_ = false;
}

void AsyncPageLoader::startWorker() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (worker_.joinable()) {
        return;
    }
    stopRequested_ = false;
    worker_ = std::thread([this]() { workerLoop(); });
}

void AsyncPageLoader::stopWorker() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!worker_.joinable()) {
            return;
        }
        stopRequested_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool AsyncPageLoader::enqueue(const PageLoadRequest& request) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backend_) {
        return false;
    }
    const StreamingPageDesc* desc = nullptr;
    for (const auto& d : pageTable_) {
        if (d.pageIndex == request.pageIndex) {
            desc = &d;
            break;
        }
    }
    if (!desc) {
        return false;
    }
    if (request.pageIndex >= inFlightMask_.size()) {
        inFlightMask_.resize(static_cast<std::size_t>(request.pageIndex) + 1u, 0u);
    }
    if (inFlightMask_[request.pageIndex] != 0u) {
        return false; // Already pending or in-flight
    }

    inFlightMask_[request.pageIndex] = 1u;
    InternalJob job{request, *desc};

    // Priority insert (higher priority closer to front)
    auto it = std::find_if(pending_.begin(), pending_.end(), [&request](const InternalJob& j) {
        return request.priority > j.req.priority;
    });
    pending_.insert(it, job);
    cv_.notify_one();
    return true;
}

bool AsyncPageLoader::cancelPending(u32 pageIndex) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(pending_.begin(), pending_.end(),
                           [pageIndex](const InternalJob& j) { return j.req.pageIndex == pageIndex; });
    if (it == pending_.end()) {
        return false;
    }
    pending_.erase(it);
    if (pageIndex < inFlightMask_.size()) {
        inFlightMask_[pageIndex] = 0u;
    }
    return true;
}

PageLoadCompletion AsyncPageLoader::executeJob(const InternalJob& job) const {
    PageLoadCompletion comp{};
    comp.pageIndex = job.req.pageIndex;

    if (!backend_) {
        comp.status = Status::error(StatusCode::InvalidArgument, "No I/O backend bound");
        return comp;
    }

    std::vector<u8> rawBytes(job.desc.compressedSize);
    const u64 absOffset = backend_->pagesBlobBaseOffset() + job.desc.blobOffset;
    const Status ioStatus = backend_->readRange(absOffset, rawBytes.size(), rawBytes);
    if (!ioStatus) {
        comp.status = ioStatus;
        return comp;
    }

    auto decRes =
        decodeCyprismePageBlob(rawBytes, job.desc, posMode_, job.req.skipShadingAttributes);
    if (!decRes) {
        comp.status = decRes.status();
        return comp;
    }

    comp.status = Status::ok();
    comp.page = decRes.takeValue();
    return comp;
}

bool AsyncPageLoader::pumpOne() {
    InternalJob job{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.empty()) {
            return false;
        }
        job = pending_.front();
        pending_.pop_front();
    }

    PageLoadCompletion comp = executeJob(job);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (comp.pageIndex < inFlightMask_.size()) {
            inFlightMask_[comp.pageIndex] = 0u;
        }
        completed_.push_back(std::move(comp));
    }
    return true;
}

void AsyncPageLoader::workerLoop() {
    while (true) {
        InternalJob job{};
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopRequested_ || !pending_.empty(); });
            if (stopRequested_ && pending_.empty()) {
                return;
            }
            job = pending_.front();
            pending_.pop_front();
        }

        PageLoadCompletion comp = executeJob(job);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (comp.pageIndex < inFlightMask_.size()) {
                inFlightMask_[comp.pageIndex] = 0u;
            }
            completed_.push_back(std::move(comp));
        }
    }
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
    std::vector<PageLoadCompletion> done;
    pollCompletions(done);
    u32 installed = 0;

    for (auto& comp : done) {
        if (!comp.status.isOk()) {
            continue;
        }
        u64 sz = 0;
        for (const auto& d : asset.pageTable) {
            if (d.pageIndex == comp.pageIndex) {
                sz = d.uncompressedSize;
                break;
            }
        }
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
