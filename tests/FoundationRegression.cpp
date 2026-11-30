#include "cyprisme/Cyprisme.h"

#include <cmath>
#include <cstdio>
#include <numeric>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] FoundationRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testPositionQuantization() {
    cyskalyr::Aabb box{};
    box.expand({-10.0f, -20.0f, -5.0f});
    box.expand({30.0f, 60.0f, 15.0f});
    const auto cfg16 =
        cyprisme::QuantizationConfig::fromAabb(box, cyprisme::PositionQuantizationMode::Unorm16);
    const auto cfg21 =
        cyprisme::QuantizationConfig::fromAabb(box, cyprisme::PositionQuantizationMode::Unorm21);

    const float maxStep16X = cfg16.scale.x / 65535.0f;
    const float maxStep16Y = cfg16.scale.y / 65535.0f;
    const float maxStep16Z = cfg16.scale.z / 65535.0f;
    const float maxStep21X = cfg21.scale.x / static_cast<float>((1u << 21u) - 1u);
    const float maxStep21Y = cfg21.scale.y / static_cast<float>((1u << 21u) - 1u);
    const float maxStep21Z = cfg21.scale.z / static_cast<float>((1u << 21u) - 1u);

    for (int i = 0; i <= 50; ++i) {
        const float t = static_cast<float>(i) / 50.0f;
        const cyskalyr::Vec3 p{
            box.lower.x + t * (box.upper.x - box.lower.x),
            box.lower.y + std::fmod(t * 3.7f, 1.0f) * (box.upper.y - box.lower.y),
            box.lower.z + (1.0f - t) * (box.upper.z - box.lower.z),
        };
        const auto q16 = cyprisme::quantizePosition16(p, cfg16);
        const auto d16 = cyprisme::dequantizePosition16(q16, cfg16);
        CYPRISME_CHECK(std::fabs(d16.x - p.x) <= maxStep16X * 0.55f);
        CYPRISME_CHECK(std::fabs(d16.y - p.y) <= maxStep16Y * 0.55f);
        CYPRISME_CHECK(std::fabs(d16.z - p.z) <= maxStep16Z * 0.55f);

        const auto q21 = cyprisme::quantizePosition21(p, cfg21);
        const auto d21 = cyprisme::dequantizePosition21(q21, cfg21);
        CYPRISME_CHECK(std::fabs(d21.x - p.x) <= maxStep21X * 1.1f + 1e-5f);
        CYPRISME_CHECK(std::fabs(d21.y - p.y) <= maxStep21Y * 1.1f + 1e-5f);
        CYPRISME_CHECK(std::fabs(d21.z - p.z) <= maxStep21Z * 1.1f + 1e-5f);
    }
}

void testOctahedralNormalsAndTangents() {
    constexpr int kSamples = 128;
    constexpr float kGoldenAngle = 2.399963229728653f;
    float maxErr = 0.0f;
    for (int i = 0; i < kSamples; ++i) {
        const float y = 1.0f - (2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kSamples));
        const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float theta = kGoldenAngle * static_cast<float>(i);
        const cyskalyr::Vec3 n{std::cos(theta) * r, y, std::sin(theta) * r};

        const auto enc = cyprisme::encodeOctahedralNormal(n);
        const auto dec = cyprisme::decodeOctahedralNormal(enc);
        const float err = cyskalyr::length(dec - n);
        if (err > maxErr) {
            maxErr = err;
        }
        CYPRISME_CHECK(std::fabs(cyskalyr::length(dec) - 1.0f) < 1e-5f);

        std::uint16_t signBit = 0;
        const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
        const auto encT = cyprisme::encodeOctahedralTangent(n, sign, signBit);
        const auto decT = cyprisme::decodeOctahedralTangent(encT, signBit);
        CYPRISME_CHECK(decT.w == sign);
    }
    CYPRISME_CHECK(maxErr < 2e-4f);
}

void testUvColorAndSkinWeights() {
    const float uvSamples[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, -1.5f, 3.25f};
    for (float u : uvSamples) {
        const auto h = cyprisme::floatToHalf(u);
        const float d = cyprisme::halfToFloat(h);
        CYPRISME_CHECK(std::fabs(d - u) < 1e-3f);
    }

    const cyskalyr::Vec4 col{0.1f, 0.5f, 0.9f, 1.0f};
    const auto packed = cyprisme::packColorRgba8(col);
    const auto unpacked = cyprisme::unpackColorRgba8(packed);
    CYPRISME_CHECK(std::fabs(unpacked.x - col.x) < 0.005f);
    CYPRISME_CHECK(std::fabs(unpacked.y - col.y) < 0.005f);
    CYPRISME_CHECK(std::fabs(unpacked.z - col.z) < 0.005f);
    CYPRISME_CHECK(std::fabs(unpacked.w - col.w) < 0.005f);

    const std::array<std::array<float, 4>, 4> weightSets{{
        {0.333333f, 0.333333f, 0.333333f, 0.0f},
        {0.1f, 0.2f, 0.3f, 0.4f},
        {0.0f, 0.0f, 0.0f, 0.0f},
        {0.71f, 0.19f, 0.07f, 0.03f},
    }};
    for (const auto& ws : weightSets) {
        const auto q8 = cyprisme::quantizeSkinWeights8(ws);
        const int sum8 = q8[0] + q8[1] + q8[2] + q8[3];
        CYPRISME_CHECK(sum8 == 255);

        const auto q16 = cyprisme::quantizeSkinWeights16(ws);
        const int sum16 = q16[0] + q16[1] + q16[2] + q16[3];
        CYPRISME_CHECK(sum16 == 65535);
    }
}

} // namespace

int main() {
    testPositionQuantization();
    testOctahedralNormalsAndTangents();
    testUvColorAndSkinWeights();

    if (gFailures != 0) {
        std::fprintf(stderr, "FoundationRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("FoundationRegression PASSED\n");
    return 0;
}
