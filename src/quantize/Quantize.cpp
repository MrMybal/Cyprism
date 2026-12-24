#include "cyprisme/quantize/Quantize.h"
#include "detail/Directions.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <numeric>

namespace cyprisme {
namespace sk = cyskalyr;

namespace {

using detail::kMinDirectionLength;

/// An axis of the bounds shorter than this (cm) is not scaled.
constexpr float kMinQuantizationExtent = 1.0e-10f;

/// Unit vectors that cannot be normalised (zero, NaN, infinite) are stored as +Z.
[[nodiscard]] inline sk::Vec3 unitOrUp(const cyskalyr::Vec3& v) noexcept {
    return sk::normalizeOr(v, sk::Vec3{0.0f, 0.0f, 1.0f}, kMinDirectionLength);
}

/// [0, 1], every non-finite value (NaN and the infinities) mapped to 0 as before.
[[nodiscard]] inline float finiteSaturate(float v) noexcept {
    return sk::isFinite(v) ? sk::saturate(v) : 0.0f;
}

[[nodiscard]] inline std::uint32_t quantizeAxis(float value, float origin, float scale,
                                                std::uint32_t maxCode) noexcept {
    if (scale <= 0.0f || !sk::isFinite(scale)) {
        return 0u;
    }
    const double t = sk::clamp((static_cast<double>(value) - static_cast<double>(origin)) /
                                   static_cast<double>(scale),
                               0.0, 1.0);
    return static_cast<std::uint32_t>(sk::floor(t * static_cast<double>(maxCode) + 0.5));
}

[[nodiscard]] inline float dequantizeAxis(std::uint32_t code, float origin, float scale,
                                          std::uint32_t maxCode) noexcept {
    const double t = static_cast<double>(code) / static_cast<double>(maxCode);
    return static_cast<float>(static_cast<double>(origin) + t * static_cast<double>(scale));
}

template <typename UInt, std::uint32_t MaxSum, std::size_t N>
[[nodiscard]] std::array<UInt, N> quantizeWeightsLargestRemainder(
    const std::array<float, N>& weights) noexcept {
    std::array<double, N> clean{};
    double sum = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        const double w = (sk::isFinite(weights[i]) && weights[i] > 0.0f)
                             ? static_cast<double>(weights[i])
                             : 0.0;
        clean[i] = w;
        sum += w;
    }

    std::array<UInt, N> result{};
    if (sum <= 0.0) {
        result[0] = static_cast<UInt>(MaxSum);
        return result;
    }

    std::array<double, N> remainders{};
    std::uint32_t intSum = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const double scaled = (clean[i] / sum) * static_cast<double>(MaxSum);
        const auto floored = static_cast<std::uint32_t>(sk::floor(scaled));
        result[i] = static_cast<UInt>(floored);
        remainders[i] = scaled - static_cast<double>(floored);
        intSum += floored;
    }

    std::array<std::size_t, N> order{};
    for (std::size_t i = 0; i < N; ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&remainders](std::size_t a, std::size_t b) {
        return remainders[a] > remainders[b];
    });

    std::uint32_t remaining = (MaxSum > intSum) ? (MaxSum - intSum) : 0u;
    for (std::size_t k = 0; k < remaining; ++k) {
        result[order[k % N]] = static_cast<UInt>(result[order[k % N]] + 1u);
    }
    return result;
}

} // namespace

QuantizationConfig QuantizationConfig::fromAabb(const cyskalyr::Aabb& box,
                                                PositionQuantizationMode mode) noexcept {
    QuantizationConfig cfg{};
    cfg.positionMode = mode;
    if (box.isEmpty()) {
        cfg.origin = {0.0f, 0.0f, 0.0f};
        cfg.scale = {1.0f, 1.0f, 1.0f};
        return cfg;
    }
    cfg.origin = box.lower;
    const cyskalyr::Vec3 ext = box.size();
    cfg.scale = {
        ext.x > kMinQuantizationExtent ? ext.x : 1.0f,
        ext.y > kMinQuantizationExtent ? ext.y : 1.0f,
        ext.z > kMinQuantizationExtent ? ext.z : 1.0f,
    };
    return cfg;
}

QuantizedPos16 quantizePosition16(const cyskalyr::Vec3& pos, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax16 = 65535u;
    QuantizedPos16 q{};
    q.x = static_cast<std::uint16_t>(quantizeAxis(pos.x, cfg.origin.x, cfg.scale.x, kMax16));
    q.y = static_cast<std::uint16_t>(quantizeAxis(pos.y, cfg.origin.y, cfg.scale.y, kMax16));
    q.z = static_cast<std::uint16_t>(quantizeAxis(pos.z, cfg.origin.z, cfg.scale.z, kMax16));
    q.pad = 0u;
    return q;
}

cyskalyr::Vec3 dequantizePosition16(const QuantizedPos16& q, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax16 = 65535u;
    return {
        dequantizeAxis(q.x, cfg.origin.x, cfg.scale.x, kMax16),
        dequantizeAxis(q.y, cfg.origin.y, cfg.scale.y, kMax16),
        dequantizeAxis(q.z, cfg.origin.z, cfg.scale.z, kMax16),
    };
}

std::uint64_t quantizePosition21(const cyskalyr::Vec3& pos, const QuantizationConfig& cfg) noexcept {
    constexpr std::uint32_t kMax21 = (1u << 21u) - 1u;
    const std::uint64_t qx = quantizeAxis(pos.x, cfg.origin.x, cfg.scale.x, kMax21);
    const std::uint64_t qy = quantizeAxis(pos.y, cfg.origin.y, cfg.scale.y, kMax21);
    const std::uint64_t qz = quantizeAxis(pos.z, cfg.origin.z, cfg.scale.z, kMax21);
    return (qx & 0x1FFFFFull) | ((qy & 0x1FFFFFull) << 21u) | ((qz & 0x1FFFFFull) << 42u);
}

cyskalyr::Vec3 dequantizePosition21(std::uint64_t packed, const QuantizationConfig& cfg) noexcept {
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

OctahedralNormal16 encodeOctahedralNormal(const cyskalyr::Vec3& unitNormal) noexcept {
    // CySkalyr's octahedral SNORM16 pair, x in the low 16 bits: OctahedralNormal16's layout.
    const std::uint32_t packed = sk::packOctSnorm16(unitOrUp(unitNormal));
    return {static_cast<std::int16_t>(packed & 0xFFFFu), static_cast<std::int16_t>(packed >> 16u)};
}

cyskalyr::Vec3 decodeOctahedralNormal(const OctahedralNormal16& encoded) noexcept {
    const std::uint32_t packed =
        static_cast<std::uint32_t>(static_cast<std::uint16_t>(encoded.x)) |
        (static_cast<std::uint32_t>(static_cast<std::uint16_t>(encoded.y)) << 16u);
    return sk::unpackOctSnorm16(packed);
}

OctahedralNormal16 encodeOctahedralTangent(const cyskalyr::Vec3& unitTangent, float sign,
                                           std::uint16_t& outSignBit) noexcept {
    outSignBit = (sign < 0.0f) ? 1u : 0u;
    return encodeOctahedralNormal(unitTangent);
}

cyskalyr::Vec4 decodeOctahedralTangent(const OctahedralNormal16& encoded, std::uint16_t signBit) noexcept {
    const cyskalyr::Vec3 t = decodeOctahedralNormal(encoded);
    return {t.x, t.y, t.z, (signBit & 1u) ? -1.0f : 1.0f};
}

std::uint16_t floatToHalf(float value) noexcept {
    return sk::floatToHalfBits(value); // IEEE binary16, ties to even, subnormals kept (as a GPU)
}

float halfToFloat(std::uint16_t half) noexcept {
    return sk::halfBitsToFloat(half);
}

std::uint16_t floatToUnorm16(float value) noexcept {
    return sk::packUnorm16(finiteSaturate(value));
}

float unorm16ToFloat(std::uint16_t value) noexcept {
    return sk::unpackUnorm16(value);
}

std::uint32_t packColorRgba8(const cyskalyr::Vec4& rgba) noexcept {
    const std::uint32_t r = sk::packUnorm8(finiteSaturate(rgba.x));
    const std::uint32_t g = sk::packUnorm8(finiteSaturate(rgba.y));
    const std::uint32_t b = sk::packUnorm8(finiteSaturate(rgba.z));
    const std::uint32_t a = sk::packUnorm8(finiteSaturate(rgba.w));
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

cyskalyr::Vec4 unpackColorRgba8(std::uint32_t packed) noexcept {
    return {
        sk::unpackUnorm8(static_cast<std::uint8_t>(packed & 0xFFu)),
        sk::unpackUnorm8(static_cast<std::uint8_t>((packed >> 8u) & 0xFFu)),
        sk::unpackUnorm8(static_cast<std::uint8_t>((packed >> 16u) & 0xFFu)),
        sk::unpackUnorm8(static_cast<std::uint8_t>((packed >> 24u) & 0xFFu)),
    };
}

std::array<std::uint8_t, 4> quantizeSkinWeights8(const std::array<float, 4>& weights) noexcept {
    return quantizeWeightsLargestRemainder<std::uint8_t, 255u>(weights);
}

std::array<std::uint16_t, 4> quantizeSkinWeights16(const std::array<float, 4>& weights) noexcept {
    return quantizeWeightsLargestRemainder<std::uint16_t, 65535u>(weights);
}

std::array<std::uint16_t, 8> quantizeSkinWeights16(const std::array<float, 8>& weights) noexcept {
    return quantizeWeightsLargestRemainder<std::uint16_t, 65535u>(weights);
}

} // namespace cyprisme
