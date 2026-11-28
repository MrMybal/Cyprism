#include "cyprisme/runtime/Asset.h"

namespace cyprisme {

Vec3 CyprismeAsset::decodePosition(const MeshletPageData& page, u32 vertexIndex) const noexcept {
    switch (quantization.positionMode) {
    case PositionQuantizationMode::Float32:
        if (vertexIndex < page.positionsFloat.size()) {
            const auto& p = page.positionsFloat[vertexIndex];
            return {p.x, p.y, p.z};
        }
        return {};
    case PositionQuantizationMode::Unorm16:
        if (vertexIndex < page.positionsQ16.size()) {
            const auto& p = page.positionsQ16[vertexIndex];
            QuantizedPos16 q{};
            q.x = static_cast<u16>(p.xyPacked & 0xFFFFu);
            q.y = static_cast<u16>((p.xyPacked >> 16u) & 0xFFFFu);
            q.z = static_cast<u16>(p.zFlagsPacked & 0xFFFFu);
            return dequantizePosition16(q, quantization);
        }
        return {};
    case PositionQuantizationMode::Unorm21:
        if (vertexIndex < page.positionsQ21.size()) {
            const auto& p = page.positionsQ21[vertexIndex];
            const u64 packed = static_cast<u64>(p.lo) | (static_cast<u64>(p.hi) << 32u);
            return dequantizePosition21(packed, quantization);
        }
        return {};
    }
    return {};
}

Vec3 CyprismeAsset::decodeNormal(const MeshletPageData& page, u32 vertexIndex) const noexcept {
    if (vertexIndex >= page.attributes.size()) {
        return {0.0f, 1.0f, 0.0f};
    }
    const u32 packed = page.attributes[vertexIndex].normalOctPacked;
    OctahedralNormal16 oct{};
    oct.x = static_cast<i16>(packed & 0xFFFFu);
    oct.y = static_cast<i16>((packed >> 16u) & 0xFFFFu);
    return decodeOctahedralNormal(oct);
}

Vec2 CyprismeAsset::decodeUv0(const MeshletPageData& page, u32 vertexIndex) const noexcept {
    if (vertexIndex >= page.attributes.size()) {
        return {0.0f, 0.0f};
    }
    const u32 packed = page.attributes[vertexIndex].uv0Packed;
    const auto u = static_cast<u16>(packed & 0xFFFFu);
    const auto v = static_cast<u16>((packed >> 16u) & 0xFFFFu);
    if (quantization.uvUseFloat16) {
        return {halfToFloat(u), halfToFloat(v)};
    }
    return {unorm16ToFloat(u), unorm16ToFloat(v)};
}

const MeshletPageData* CyprismeAsset::findResidentPage(u32 pageIndex) const noexcept {
    for (const auto& page : pages) {
        if (page.pageIndex == pageIndex) {
            return &page;
        }
    }
    return nullptr;
}

const UserChunk* CyprismeAsset::findUserChunk(u32 fourCC) const noexcept {
    for (const auto& chunk : userChunks) {
        if (chunk.fourCC == fourCC) {
            return &chunk;
        }
    }
    return nullptr;
}

u64 CyprismeAsset::totalResidentTriangles() const noexcept {
    u64 count = 0;
    for (const auto& page : pages) {
        for (const auto& m : page.meshlets) {
            count += m.triangleCount;
        }
    }
    return count;
}

u64 CyprismeAsset::totalResidentMeshlets() const noexcept {
    u64 count = 0;
    for (const auto& page : pages) {
        count += page.meshlets.size();
    }
    return count;
}

} // namespace cyprisme
