#include "cyprisme/core/Hash.h"

#include <cstring>

namespace cyprisme {
namespace {

constexpr std::uint64_t kPrime1 = 11400714785074694791ull;
constexpr std::uint64_t kPrime2 = 14029467366897019727ull;
constexpr std::uint64_t kPrime3 = 1609587929392839161ull;
constexpr std::uint64_t kPrime4 = 9650029242287828579ull;
constexpr std::uint64_t kPrime5 = 2870177450012600261ull;

[[nodiscard]] constexpr std::uint64_t rotl64(std::uint64_t value, unsigned shift) noexcept {
    return (value << shift) | (value >> (64u - shift));
}

[[nodiscard]] inline std::uint64_t readLe64(const std::uint8_t* ptr) noexcept {
    return static_cast<std::uint64_t>(ptr[0]) | (static_cast<std::uint64_t>(ptr[1]) << 8u) |
           (static_cast<std::uint64_t>(ptr[2]) << 16u) |
           (static_cast<std::uint64_t>(ptr[3]) << 24u) |
           (static_cast<std::uint64_t>(ptr[4]) << 32u) |
           (static_cast<std::uint64_t>(ptr[5]) << 40u) |
           (static_cast<std::uint64_t>(ptr[6]) << 48u) |
           (static_cast<std::uint64_t>(ptr[7]) << 56u);
}

[[nodiscard]] inline std::uint32_t readLe32(const std::uint8_t* ptr) noexcept {
    return static_cast<std::uint32_t>(ptr[0]) | (static_cast<std::uint32_t>(ptr[1]) << 8u) |
           (static_cast<std::uint32_t>(ptr[2]) << 16u) |
           (static_cast<std::uint32_t>(ptr[3]) << 24u);
}

[[nodiscard]] constexpr std::uint64_t xxhRound(std::uint64_t acc, std::uint64_t input) noexcept {
    acc += input * kPrime2;
    acc = rotl64(acc, 31u);
    acc *= kPrime1;
    return acc;
}

[[nodiscard]] constexpr std::uint64_t xxhMergeRound(std::uint64_t acc,
                                                    std::uint64_t val) noexcept {
    val = xxhRound(0, val);
    acc ^= val;
    acc = acc * kPrime1 + kPrime4;
    return acc;
}

[[nodiscard]] constexpr std::uint64_t xxhAvalanche(std::uint64_t h) noexcept {
    h ^= h >> 33u;
    h *= kPrime2;
    h ^= h >> 29u;
    h *= kPrime3;
    h ^= h >> 32u;
    return h;
}

} // namespace

Hasher64::Hasher64(std::uint64_t seed) noexcept {
    reset(seed);
}

void Hasher64::reset(std::uint64_t seed) noexcept {
    seed_ = seed;
    totalLen_ = 0;
    memSize_ = 0;
    v1_ = seed + kPrime1 + kPrime2;
    v2_ = seed + kPrime2;
    v3_ = seed;
    v4_ = seed - kPrime1;
}

void Hasher64::update(const void* data, std::size_t size) noexcept {
    if (!data || size == 0) {
        return;
    }
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    const std::uint8_t* const end = ptr + size;
    totalLen_ += static_cast<std::uint64_t>(size);

    if (memSize_ + size < 32u) {
        std::memcpy(mem_ + memSize_, ptr, size);
        memSize_ += static_cast<std::uint32_t>(size);
        return;
    }

    if (memSize_ > 0) {
        const std::size_t fill = 32u - memSize_;
        std::memcpy(mem_ + memSize_, ptr, fill);
        v1_ = xxhRound(v1_, readLe64(mem_ + 0));
        v2_ = xxhRound(v2_, readLe64(mem_ + 8));
        v3_ = xxhRound(v3_, readLe64(mem_ + 16));
        v4_ = xxhRound(v4_, readLe64(mem_ + 24));
        ptr += fill;
        memSize_ = 0;
    }

    if (ptr + 32u <= end) {
        const std::uint8_t* const limit = end - 32u;
        std::uint64_t v1 = v1_;
        std::uint64_t v2 = v2_;
        std::uint64_t v3 = v3_;
        std::uint64_t v4 = v4_;
        do {
            v1 = xxhRound(v1, readLe64(ptr + 0));
            v2 = xxhRound(v2, readLe64(ptr + 8));
            v3 = xxhRound(v3, readLe64(ptr + 16));
            v4 = xxhRound(v4, readLe64(ptr + 24));
            ptr += 32u;
        } while (ptr <= limit);
        v1_ = v1;
        v2_ = v2;
        v3_ = v3;
        v4_ = v4;
    }

    if (ptr < end) {
        memSize_ = static_cast<std::uint32_t>(end - ptr);
        std::memcpy(mem_, ptr, memSize_);
    }
}

void Hasher64::update(std::span<const std::uint8_t> bytes) noexcept {
    update(bytes.data(), bytes.size());
}

void Hasher64::update(std::string_view text) noexcept {
    update(text.data(), text.size());
}

std::uint64_t Hasher64::finalize() const noexcept {
    std::uint64_t h64 = 0;
    if (totalLen_ >= 32u) {
        h64 = rotl64(v1_, 1u) + rotl64(v2_, 7u) + rotl64(v3_, 12u) + rotl64(v4_, 18u);
        h64 = xxhMergeRound(h64, v1_);
        h64 = xxhMergeRound(h64, v2_);
        h64 = xxhMergeRound(h64, v3_);
        h64 = xxhMergeRound(h64, v4_);
    } else {
        h64 = seed_ + kPrime5;
    }

    h64 += totalLen_;

    const std::uint8_t* ptr = mem_;
    const std::uint8_t* const end = mem_ + memSize_;
    while (ptr + 8u <= end) {
        const std::uint64_t k1 = xxhRound(0, readLe64(ptr));
        h64 ^= k1;
        h64 = rotl64(h64, 27u) * kPrime1 + kPrime4;
        ptr += 8u;
    }
    if (ptr + 4u <= end) {
        h64 ^= static_cast<std::uint64_t>(readLe32(ptr)) * kPrime1;
        h64 = rotl64(h64, 23u) * kPrime2 + kPrime3;
        ptr += 4u;
    }
    while (ptr < end) {
        h64 ^= static_cast<std::uint64_t>(*ptr) * kPrime5;
        h64 = rotl64(h64, 11u) * kPrime1;
        ++ptr;
    }

    return xxhAvalanche(h64);
}

std::uint64_t hash64(const void* data, std::size_t size, std::uint64_t seed) noexcept {
    Hasher64 hasher(seed);
    hasher.update(data, size);
    return hasher.finalize();
}

std::uint64_t hash64(std::span<const std::uint8_t> bytes, std::uint64_t seed) noexcept {
    return hash64(bytes.data(), bytes.size(), seed);
}

std::uint64_t hash64(std::string_view text, std::uint64_t seed) noexcept {
    return hash64(text.data(), text.size(), seed);
}

} // namespace cyprisme
