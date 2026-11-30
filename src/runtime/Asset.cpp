#include "cyprisme/runtime/Asset.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>

namespace cyprisme {

cyskalyr::Vec3 CyprismeAsset::decodePosition(const MeshletPageData& page, u32 vertexIndex) const noexcept {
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

namespace {

// Same arithmetic as `dequantizeAxis` in Quantize.cpp (kept bit-identical), inlined for batching.
[[nodiscard]] inline float dequantizeAxisInline(u32 code, double origin, double scale,
                                                double maxCode) noexcept {
    const double t = static_cast<double>(code) / maxCode;
    return static_cast<float>(origin + t * scale);
}

} // namespace

void CyprismeAsset::decodePositions(const MeshletPageData& page,
                                    std::span<cyskalyr::Vec3> out) const noexcept {
    const std::size_t n = out.size();
    const double ox = quantization.origin.x;
    const double oy = quantization.origin.y;
    const double oz = quantization.origin.z;
    const double sx = quantization.scale.x;
    const double sy = quantization.scale.y;
    const double sz = quantization.scale.z;
    std::size_t avail = 0;
    switch (quantization.positionMode) {
    case PositionQuantizationMode::Float32: {
        avail = std::min(n, page.positionsFloat.size());
        const auto* src = page.positionsFloat.data();
        for (std::size_t i = 0; i < avail; ++i) {
            out[i] = {src[i].x, src[i].y, src[i].z};
        }
        break;
    }
    case PositionQuantizationMode::Unorm16: {
        avail = std::min(n, page.positionsQ16.size());
        const auto* src = page.positionsQ16.data();
        constexpr double kMax = 65535.0;
        for (std::size_t i = 0; i < avail; ++i) {
            out[i] = {dequantizeAxisInline(src[i].xyPacked & 0xFFFFu, ox, sx, kMax),
                      dequantizeAxisInline((src[i].xyPacked >> 16u) & 0xFFFFu, oy, sy, kMax),
                      dequantizeAxisInline(src[i].zFlagsPacked & 0xFFFFu, oz, sz, kMax)};
        }
        break;
    }
    case PositionQuantizationMode::Unorm21: {
        avail = std::min(n, page.positionsQ21.size());
        const auto* src = page.positionsQ21.data();
        constexpr double kMax = static_cast<double>((1u << 21u) - 1u);
        for (std::size_t i = 0; i < avail; ++i) {
            const u64 packed = static_cast<u64>(src[i].lo) | (static_cast<u64>(src[i].hi) << 32u);
            out[i] = {dequantizeAxisInline(static_cast<u32>(packed & 0x1FFFFFull), ox, sx, kMax),
                      dequantizeAxisInline(static_cast<u32>((packed >> 21u) & 0x1FFFFFull), oy, sy, kMax),
                      dequantizeAxisInline(static_cast<u32>((packed >> 42u) & 0x1FFFFFull), oz, sz, kMax)};
        }
        break;
    }
    }
    for (std::size_t i = avail; i < n; ++i) {
        out[i] = {};
    }
}

cyskalyr::Vec3 CyprismeAsset::decodeNormal(const MeshletPageData& page, u32 vertexIndex) const noexcept {
    if (vertexIndex >= page.attributes.size()) {
        return cyskalyr::Vec3::up();
    }
    const u32 packed = page.attributes[vertexIndex].normalOctPacked;
    OctahedralNormal16 oct{};
    oct.x = static_cast<i16>(packed & 0xFFFFu);
    oct.y = static_cast<i16>((packed >> 16u) & 0xFFFFu);
    return decodeOctahedralNormal(oct);
}

cyskalyr::Vec2 CyprismeAsset::decodeUv0(const MeshletPageData& page, u32 vertexIndex) const noexcept {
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

const StreamingPageDesc* CyprismeAsset::findPageDesc(u32 pageIndex) const noexcept {
    if (pageIndex < pageTable.size() && pageTable[pageIndex].pageIndex == pageIndex) {
        return &pageTable[pageIndex];
    }
    for (const auto& d : pageTable) {
        if (d.pageIndex == pageIndex) {
            return &d;
        }
    }
    return nullptr;
}

void buildResidentPageLookup(const CyprismeAsset& asset,
                             std::vector<const MeshletPageData*>& out) {
    // Sized by the page table: resident pages always come from it. Out-of-table indices are left
    // to `findResidentPage` so a corrupt index can never trigger a huge allocation here.
    out.assign(asset.pageTable.size(), nullptr);
    for (const auto& page : asset.pages) {
        if (page.pageIndex < out.size() && out[page.pageIndex] == nullptr) {
            out[page.pageIndex] = &page;
        }
    }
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
