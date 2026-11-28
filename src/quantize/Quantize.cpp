#include "cyprisme/quantize/Quantize.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace cyprisme {
namespace {

[[nodiscard]] inline float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0f;
    }
    return std::clamp(v, 0.0f, 1.0f);
}

[[nodiscard]] inline float clampNeg1Pos1(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0f;
    }
    return std::clamp(v, -1.0f, 1.0f);
}

[[nodiscard]] inline std::uint32_t quantizeAxis(float value, float origin, float scale,
                                                std::uint32_t maxCode) noexcept {
    if (scale <= 0.0f || !std::isfinite(scale)) {
        return 0u;
    }
    const double t =
        std::clamp((static_cast<double>(value) - static_cast<double>(origin)) /
                       static_cast<double>(scale),
                   0.0, 1.0);
    return static_cast<std::uint32_t>(std::floor(t * static_cast<double>(maxCode) + 0.5));
}

[[nodiscard]] inline float dequantizeAxis(std::uint32_t code, float origin, float scale,
                                          std::uint32_t maxCode) noexcept {
    const double t = static_cast<double>(code) / static_cast<double>(maxCode);
    return static_cast<float>(static_cast<double>(origin) + t * static_cast<double>(scale));
}

template <typename UInt, std::uint32_t MaxSum>
[[nodiscard]] std::array<UInt, 4> quantizeWeightsLargestRemainder(
    const std::array<float, 4>& weights) noexcept {
    std::array<double, 4> clean{};
    double sum = 0.0;
    for (std::size_t i = 0; i < 4; ++i) {
        const double w = (std::isfinite(weights[i]) && weights[i] > 0.0f)
                             ? static_cast<double>(weights[i])
                             : 0.0;
        clean[i] = w;
        sum += w;
    }

    std::array<UInt, 4> result{};
    if (sum <= 0.0) {
        result[0] = static_cast<UInt>(MaxSum);
        return result;
    }

    std::array<double, 4> remainders{};
    std::uint32_t intSum = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const double scaled = (clean[i] / sum) * static_cast<double>(MaxSum);
        const auto floored = static_cast<std::uint32_t>(std::floor(scaled));
        result[i] = static_cast<UInt>(floored);
        remainders[i] = scaled - static_cast<double>(floored);
        intSum += floored;
    }

    std::array<std::size_t, 4> order{0, 1, 2, 3};
    std::stable_sort(order.begin(), order.end(), [&remainders](std::size_t a, std::size_t b) {
        return remainders[a] > remainders[b];
    });

    std::uint32_t remaining = (MaxSum > intSum) ? (MaxSum - intSum) : 0u;
    for (std::size_t k = 0; k < remaining; ++k) {
        result[order[k % 4]] = static_cast<UInt>(result[order[k % 4]] + 1u);
    }
    return result;
}

} // namespace

QuantizationConfig QuantizationConfig::fromAabb(const Aabb3f& box,
                                                PositionQuantizationMode mode) noexcept {
    QuantizationConfig cfg{};
    cfg.positionMode = mode;
    if (box.isEmpty()) {
        cfg.origin = {0.0f, 0.0f, 0.0f};
        cfg.scale = {1.0f, 1.0f, 1.0f};
        return cfg;
    }
    cfg.origin = box.min;
    const Vec3 ext = box.extent();
    cfg.scale = {
        ext.x > 1e-12f ? ext.x : 1.0f,
        ext.y > 1e-12f ? ext.y : 1.0f,
        ext.z > 1e-12f ? ext.z : 1.0f,
    };
    return cfg;
}

QuantizedPos16 quantizePosition16(const Vec3& pos, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax16 = 65535u;
    QuantizedPos16 q{};
    q.x = static_cast<std::uint16_t>(quantizeAxis(pos.x, cfg.origin.x, cfg.scale.x, kMax16));
    q.y = static_cast<std::uint16_t>(quantizeAxis(pos.y, cfg.origin.y, cfg.scale.y, kMax16));
    q.z = static_cast<std::uint16_t>(quantizeAxis(pos.z, cfg.origin.z, cfg.scale.z, kMax16));
    q.pad = 0u;
    return q;
}

Vec3 dequantizePosition16(const QuantizedPos16& q, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax16 = 65535u;
    return {
        dequantizeAxis(q.x, cfg.origin.x, cfg.scale.x, kMax16),
        dequantizeAxis(q.y, cfg.origin.y, cfg.scale.y, kMax16),
        dequantizeAxis(q.z, cfg.origin.z, cfg.scale.z, kMax16),
    };
}

std::uint64_t quantizePosition21(const Vec3& pos, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax21 = (1u << 21u) - 1u;
    const std::uint64_t qx = quantizeAxis(pos.x, cfg.origin.x, cfg.scale.x, kMax21);
    const std::uint64_t qy = quantizeAxis(pos.y, cfg.origin.y, cfg.scale.y, kMax21);
    const std::uint64_t qz = quantizeAxis(pos.z, cfg.origin.z, cfg.scale.z, kMax21);
    return (qx & 0x1FFFFFull) | ((qy & 0x1FFFFFull) << 21u) | ((qz & 0x1FFFFFull) << 42u);
}

Vec3 dequantizePosition21(std::uint64_t packed, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax21 = (1u << 21u) - 1u;
    const auto qx = static_cast<std::uint32_t>(packed & 0x1FFFFFull);
    const auto qy = static_cast<std::uint32_t>((packed >> 21u) & 0x1FFFFFull);
    const auto qz = static_cast<std::uint32_t>((packed >> 42u) & 0x1FFFFFull);
    return {
        dequantizeAxis(qx, cfg.origin.x, cfg.scale.x, kMax21),
        dequantizeAxis(qy, cfg.origin.y, cfg.scale.y, kMax21),
        dequantizeAxis(qz, cfg.origin.z, cfg.scale.z, kMax21),
    };
}

OctahedralNormal16 encodeOctahedralNormal(const Vec3& unitNormal) noexcept {
    const Vec3 n = normalizeSafe(unitNormal, {0.0f, 0.0f, 1.0f});
    const float invL1 = 1.0f / (std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z));
    float ox = n.x * invL1;
    float oy = n.y * invL1;
    if (n.z < 0.0f) {
        const float foldX = (1.0f - std::fabs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
        const float foldY = (1.0f - std::fabs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
        ox = foldX;
        oy = foldY;
    }
    const auto sx = static_cast<std::int16_t>(
        std::lround(clampNeg1Pos1(ox) * 32767.0f));
    const auto sy = static_cast<std::int16_t>(
        std::lround(clampNeg1Pos1(oy) * 32767.0f));
    return {sx, sy};
}

Vec3 decodeOctahedralNormal(const OctahedralNormal16& encoded) noexcept {
    const float fx = std::clamp(static_cast<float>(encoded.x) / 32767.0f, -1.0f, 1.0f);
    const float fy = std::clamp(static_cast<float>(encoded.y) / 32767.0f, -1.0f, 1.0f);
    Vec3 n{fx, fy, 1.0f - std::fabs(fx) - std::fabs(fy)};
    const float t = std::max(-n.z, 0.0f);
    n.x += (n.x >= 0.0f) ? -t : t;
    n.y += (n.y >= 0.0f) ? -t : t;
    return normalizeSafe(n, {0.0f, 0.0f, 1.0f});
}

OctahedralNormal16 encodeOctahedralTangent(const Vec3& unitTangent, float sign,
                                           std::uint16_t& outSignBit) noexcept {
    outSignBit = (sign < 0.0f) ? 1u : 0u;
    return encodeOctahedralNormal(unitTangent);
}

Vec4 decodeOctahedralTangent(const OctahedralNormal16& encoded, std::uint16_t signBit) noexcept {
    const Vec3 t = decodeOctahedralNormal(encoded);
    return {t.x, t.y, t.z, (signBit & 1u) ? -1.0f : 1.0f};
}

std::uint16_t floatToHalf(float value) noexcept {
    return meshopt_quantizeHalf(value);
}

float halfToFloat(std::uint16_t half) noexcept {
    return meshopt_dequantizeHalf(half);
}

std::uint16_t floatToUnorm16(float value) noexcept {
    return static_cast<std::uint16_t>(std::floor(clamp01(value) * 65535.0f + 0.5f));
}

float unorm16ToFloat(std::uint16_t value) noexcept {
    return static_cast<float>(value) / 65535.0f;
}

std::uint32_t packColorRgba8(const Vec4& rgba) noexcept {
    const auto r = static_cast<std::uint32_t>(std::floor(clamp01(rgba.x) * 255.0f + 0.5f));
    const auto g = static_cast<std::uint32_t>(std::floor(clamp01(rgba.y) * 255.0f + 0.5f));
    const auto b = static_cast<std::uint32_t>(std::floor(clamp01(rgba.z) * 255.0f + 0.5f));
    const auto a = static_cast<std::uint32_t>(std::floor(clamp01(rgba.w) * 255.0f + 0.5f));
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

Vec4 unpackColorRgba8(std::uint32_t packed) noexcept {
    constexpr float kInv255 = 1.0f / 255.0f;
    return {
        static_cast<float>(packed & 0xFFu) * kInv255,
        static_cast<float>((packed >> 8u) & 0xFFu) * kInv255,
        static_cast<float>((packed >> 16u) & 0xFFu) * kInv255,
        static_cast<float>((packed >> 24u) & 0xFFu) * kInv255,
    };
}

std::array<std::uint8_t, 4> quantizeSkinWeights8(const std::array<float, 4>& weights) noexcept {
    return quantizeWeightsLargestRemainder<std::uint8_t, 255u>(weights);
}

std::array<std::uint16_t, 4> quantizeSkinWeights16(const std::array<float, 4>& weights) noexcept {
    return quantizeWeightsLargestRemainder<std::uint16_t, 65535u>(weights);
}

} // namespace cyprisme
