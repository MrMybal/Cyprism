#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace cyprisme {

/// Deterministic streaming XXH64 hasher (endian-independent, portable C++20).
class Hasher64 {
public:
    explicit Hasher64(std::uint64_t seed = 0) noexcept;

    void reset(std::uint64_t seed = 0) noexcept;
    void update(const void* data, std::size_t size) noexcept;
    void update(std::span<const std::uint8_t> bytes) noexcept;
    void update(std::string_view text) noexcept;

    template <typename T>
    void updatePod(const T& value) noexcept {
        static_assert(std::is_trivially_copyable_v<T>);
        update(&value, sizeof(T));
    }

    [[nodiscard]] std::uint64_t finalize() const noexcept;

private:
    std::uint64_t totalLen_ = 0;
    std::uint64_t v1_ = 0;
    std::uint64_t v2_ = 0;
    std::uint64_t v3_ = 0;
    std::uint64_t v4_ = 0;
    std::uint8_t mem_[32]{};
    std::uint32_t memSize_ = 0;
    std::uint64_t seed_ = 0;
};

[[nodiscard]] std::uint64_t hash64(const void* data, std::size_t size,
                                   std::uint64_t seed = 0) noexcept;
[[nodiscard]] std::uint64_t hash64(std::span<const std::uint8_t> bytes,
                                   std::uint64_t seed = 0) noexcept;
[[nodiscard]] std::uint64_t hash64(std::string_view text, std::uint64_t seed = 0) noexcept;

[[nodiscard]] constexpr std::uint64_t hashCombine64(std::uint64_t lhs, std::uint64_t rhs) noexcept {
    std::uint64_t x = lhs ^ (rhs + 0x9E3779B97F4A7C15ull + (lhs << 6u) + (lhs >> 2u));
    x ^= x >> 33u;
    x *= 0xFF51AFD7ED558CCDull;
    x ^= x >> 33u;
    x *= 0xC4CEB9FE1A85EC53ull;
    x ^= x >> 33u;
    return x;
}

} // namespace cyprisme
