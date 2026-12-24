#pragma once

#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>
#include <array>
#include <cstdint>

namespace cyprisme {

enum class PositionQuantizationMode : std::uint8_t {
    Float32 = 0,
    Unorm16 = 1,
    Unorm21 = 2,
};

struct QuantizationConfig {
    PositionQuantizationMode positionMode = PositionQuantizationMode::Unorm16;
    std::uint8_t uvUseFloat16 = 1;
    std::uint8_t reserved[2]{};
    cyskalyr::Vec3 origin{0.0f, 0.0f, 0.0f};
    cyskalyr::Vec3 scale{1.0f, 1.0f, 1.0f};

    [[nodiscard]] static QuantizationConfig fromAabb(
        const cyskalyr::Aabb& box, PositionQuantizationMode mode = PositionQuantizationMode::Unorm16) noexcept;
};

struct QuantizedPos16 {
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    std::uint16_t z = 0;
    std::uint16_t pad = 0;
};

struct OctahedralNormal16 {
    std::int16_t x = 0;
    std::int16_t y = 0;
};

/// Quantize a position into 16-bit unsigned normalized coordinates relative to `cfg` (origin + scale).
[[nodiscard]] QuantizedPos16 quantizePosition16(const cyskalyr::Vec3& pos,
                                                const QuantizationConfig& cfg) noexcept;
[[nodiscard]] cyskalyr::Vec3 dequantizePosition16(const QuantizedPos16& q,
                                        const QuantizationConfig& cfg) noexcept;

/// Quantize a position into 21-bit per axis packed into a single uint64_t (bits [0..20]=x, [21..41]=y, [42..62]=z).
[[nodiscard]] std::uint64_t quantizePosition21(const cyskalyr::Vec3& pos,
                                               const QuantizationConfig& cfg) noexcept;
[[nodiscard]] cyskalyr::Vec3 dequantizePosition21(std::uint64_t packed,
                                        const QuantizationConfig& cfg) noexcept;

/// Octahedral unit-vector encoding/decoding in SNORM16x2 (deterministic, <= 0.0001 max angular error).
[[nodiscard]] OctahedralNormal16 encodeOctahedralNormal(const cyskalyr::Vec3& unitNormal) noexcept;
[[nodiscard]] cyskalyr::Vec3 decodeOctahedralNormal(const OctahedralNormal16& encoded) noexcept;

/// Octahedral tangent encoding with bitangent sign (+/-1) stored in bit 0 of signOut (or packed).
[[nodiscard]] OctahedralNormal16 encodeOctahedralTangent(const cyskalyr::Vec3& unitTangent, float sign,
                                                         std::uint16_t& outSignBit) noexcept;
[[nodiscard]] cyskalyr::Vec4 decodeOctahedralTangent(const OctahedralNormal16& encoded,
                                           std::uint16_t signBit) noexcept;

/// IEEE-754 binary16 (fp16) conversion helpers (deterministic, denormals flushed to zero).
[[nodiscard]] std::uint16_t floatToHalf(float value) noexcept;
[[nodiscard]] float halfToFloat(std::uint16_t half) noexcept;

/// UNORM16 conversion helpers for [0, 1] UVs.
[[nodiscard]] std::uint16_t floatToUnorm16(float value) noexcept;
[[nodiscard]] float unorm16ToFloat(std::uint16_t value) noexcept;

/// RGBA8 UNORM packing/unpacking.
[[nodiscard]] std::uint32_t packColorRgba8(const cyskalyr::Vec4& rgba) noexcept;
[[nodiscard]] cyskalyr::Vec4 unpackColorRgba8(std::uint32_t packed) noexcept;

/// Quantizes 4 bone weights to uint8_t such that their sum is EXACTLY 255 (largest-remainder method).
[[nodiscard]] std::array<std::uint8_t, 4> quantizeSkinWeights8(
    const std::array<float, 4>& weights) noexcept;

/// Quantizes 4 bone weights to uint16_t such that their sum is EXACTLY 65535 (largest-remainder method).
[[nodiscard]] std::array<std::uint16_t, 4> quantizeSkinWeights16(
    const std::array<float, 4>& weights) noexcept;
/// The same for 8 bones. With the last four at 0, the first four are those of the call above.
[[nodiscard]] std::array<std::uint16_t, 8> quantizeSkinWeights16(
    const std::array<float, 8>& weights) noexcept;

} // namespace cyprisme
