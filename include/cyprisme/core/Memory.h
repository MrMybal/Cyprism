#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace cyprisme {

using ByteSpan = std::span<const std::uint8_t>;
using MutableByteSpan = std::span<std::uint8_t>;

[[nodiscard]] constexpr bool isPowerOfTwo(std::size_t value) noexcept {
    return value != 0 && (value & (value - 1)) == 0;
}

[[nodiscard]] constexpr std::size_t alignUp(std::size_t value, std::size_t alignment) noexcept {
    assert(isPowerOfTwo(alignment));
    return (value + (alignment - 1)) & ~(alignment - 1);
}

[[nodiscard]] inline bool isAligned(const void* ptr, std::size_t alignment) noexcept {
    assert(isPowerOfTwo(alignment));
    return (reinterpret_cast<std::uintptr_t>(ptr) & (alignment - 1)) == 0;
}

[[nodiscard]] inline void* alignedAlloc(std::size_t size, std::size_t alignment) noexcept {
    if (size == 0) {
        return nullptr;
    }
    if (!isPowerOfTwo(alignment)) {
        return nullptr;
    }
    const std::size_t effectiveAlign = alignment < alignof(void*) ? alignof(void*) : alignment;
    const std::size_t paddedSize = alignUp(size, effectiveAlign);
#if defined(_MSC_VER) || defined(_WIN32)
    return _aligned_malloc(paddedSize, effectiveAlign);
#elif defined(__ANDROID__) && __ANDROID_API__ < 28
    // Bionic has aligned_alloc from API 28 only; posix_memalign is in every version and is
    // freed by std::free like aligned_alloc.
    void* block = nullptr;
    return posix_memalign(&block, effectiveAlign, paddedSize) == 0 ? block : nullptr;
#else
    return std::aligned_alloc(effectiveAlign, paddedSize);
#endif
}

inline void alignedFree(void* ptr) noexcept {
    if (!ptr) {
        return;
    }
#if defined(_MSC_VER) || defined(_WIN32)
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

/// Reusable linear scratch arena for zero-allocation hot paths.
class LinearArena {
public:
    LinearArena() noexcept = default;

    explicit LinearArena(std::size_t capacityBytes, std::size_t alignment = 64) noexcept {
        reserve(capacityBytes, alignment);
    }

    ~LinearArena() noexcept {
        alignedFree(data_);
    }

    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;

    LinearArena(LinearArena&& other) noexcept
        : data_(other.data_), capacity_(other.capacity_), offset_(other.offset_),
          alignment_(other.alignment_) {
        other.data_ = nullptr;
        other.capacity_ = 0;
        other.offset_ = 0;
    }

    LinearArena& operator=(LinearArena&& other) noexcept {
        if (this != &other) {
            alignedFree(data_);
            data_ = other.data_;
            capacity_ = other.capacity_;
            offset_ = other.offset_;
            alignment_ = other.alignment_;
            other.data_ = nullptr;
            other.capacity_ = 0;
            other.offset_ = 0;
        }
        return *this;
    }

    bool reserve(std::size_t capacityBytes, std::size_t alignment = 64) noexcept {
        if (!isPowerOfTwo(alignment)) {
            return false;
        }
        if (capacityBytes <= capacity_ && alignment <= alignment_) {
            return true;
        }
        void* next = alignedAlloc(capacityBytes, alignment);
        if (!next && capacityBytes > 0) {
            return false;
        }
        alignedFree(data_);
        data_ = static_cast<std::uint8_t*>(next);
        capacity_ = capacityBytes;
        offset_ = 0;
        alignment_ = alignment;
        return true;
    }

    void reset() noexcept {
        offset_ = 0;
    }

    [[nodiscard]] void* allocateBytes(std::size_t sizeBytes, std::size_t alignment = 16) noexcept {
        if (sizeBytes == 0 || !isPowerOfTwo(alignment)) {
            return nullptr;
        }
        const std::size_t alignedOffset = alignUp(offset_, alignment);
        if (alignedOffset > capacity_ || sizeBytes > capacity_ - alignedOffset) {
            return nullptr;
        }
        offset_ = alignedOffset + sizeBytes;
        return data_ + alignedOffset;
    }

    template <typename T>
    [[nodiscard]] std::span<T> allocate(std::size_t count,
                                        std::size_t alignment = alignof(T)) noexcept {
        static_assert(std::is_trivially_destructible_v<T>);
        if (count == 0) {
            return {};
        }
        if (count > (static_cast<std::size_t>(-1) / sizeof(T))) {
            return {};
        }
        void* ptr = allocateBytes(count * sizeof(T), alignment);
        if (!ptr) {
            return {};
        }
        return std::span<T>(static_cast<T*>(ptr), count);
    }

    [[nodiscard]] std::size_t usedBytes() const noexcept {
        return offset_;
    }

    [[nodiscard]] std::size_t capacityBytes() const noexcept {
        return capacity_;
    }

private:
    std::uint8_t* data_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t offset_ = 0;
    std::size_t alignment_ = 64;
};

} // namespace cyprisme
