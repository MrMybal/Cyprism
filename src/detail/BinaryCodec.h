#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Types.h"
#include <cyskalyr/geom/Aabb.h>
#include <cyskalyr/geom/Frustum.h>
#include <cyskalyr/geom/NormalCone.h>
#include <cyskalyr/geom/Sphere.h>
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>
#include "cyprisme/shared/GpuMeshlet.h"

#include <bit>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace cyprisme::detail {

class ByteWriter {
public:
    void reserve(std::size_t n) {
        buf_.reserve(n);
    }

    void writeU8(u8 v) {
        buf_.push_back(v);
    }

    void writeU16(u16 v) {
        appendLe(&v, 1u);
    }

    void writeU32(u32 v) {
        appendLe(&v, 1u);
    }

    void writeI32(i32 v) {
        writeU32(std::bit_cast<u32>(v));
    }

    void writeU64(u64 v) {
        appendLe(&v, 1u);
    }

    void writeF32(float v) {
        writeU32(std::bit_cast<u32>(v));
    }

    void writeVec2(const cyskalyr::Vec2& v) {
        const u32 w[2] = {std::bit_cast<u32>(v.x), std::bit_cast<u32>(v.y)};
        appendLe(w, 2u);
    }

    void writeVec3(const cyskalyr::Vec3& v) {
        const u32 w[3] = {std::bit_cast<u32>(v.x), std::bit_cast<u32>(v.y), std::bit_cast<u32>(v.z)};
        appendLe(w, 3u);
    }

    void writeFloat4(const gpu::Float4& v) {
        const u32 w[4] = {std::bit_cast<u32>(v.x), std::bit_cast<u32>(v.y),
                          std::bit_cast<u32>(v.z), std::bit_cast<u32>(v.w)};
        appendLe(w, 4u);
    }

    void writeAabb(const cyskalyr::Aabb& box) {
        writeVec3(box.lower);
        writeVec3(box.upper);
    }

    void writeSphere(const cyskalyr::Sphere& s) {
        writeVec3(s.center);
        writeF32(s.radius);
    }

    /// By columns, the translation in floats 12 to 14 (the layout of the file).
    void writeMat4(const cyskalyr::Mat4& m) {
        const cyskalyr::Vec4* columns[4] = {&m.c0, &m.c1, &m.c2, &m.c3};
        for (const cyskalyr::Vec4* c : columns) {
            const u32 w[4] = {std::bit_cast<u32>(c->x), std::bit_cast<u32>(c->y), std::bit_cast<u32>(c->z),
                              std::bit_cast<u32>(c->w)};
            appendLe(w, 4u);
        }
    }

    void writeBytes(const void* data, std::size_t size) {
        if (size == 0) {
            return;
        }
        const auto* ptr = static_cast<const u8*>(data);
        buf_.insert(buf_.end(), ptr, ptr + size);
    }

    void writeString(std::string_view s) {
        writeU32(static_cast<u32>(s.size()));
        writeBytes(s.data(), s.size());
    }

    void padTo(std::size_t alignment) {
        const std::size_t target = alignUp(buf_.size(), alignment);
        if (target > buf_.size()) {
            buf_.resize(target, 0u);
        }
    }

    void writeGpuMeshlet(const gpu::GpuMeshlet& m) {
        const u32 w[16] = {
            m.vertexOffset, m.triangleOffset, m.vertexCount, m.triangleCount,
            std::bit_cast<u32>(m.boundingSphere.x), std::bit_cast<u32>(m.boundingSphere.y),
            std::bit_cast<u32>(m.boundingSphere.z), std::bit_cast<u32>(m.boundingSphere.w),
            std::bit_cast<u32>(m.normalCone.x), std::bit_cast<u32>(m.normalCone.y),
            std::bit_cast<u32>(m.normalCone.z), std::bit_cast<u32>(m.normalCone.w),
            m.materialIndex, m.groupIndex, m.flags, m.pageIndex,
        };
        appendLe(w, 16u);
    }

    void writeGpuClusterGroup(const gpu::GpuClusterGroup& g) {
        const u32 w[16] = {
            std::bit_cast<u32>(g.boundingSphere.x), std::bit_cast<u32>(g.boundingSphere.y),
            std::bit_cast<u32>(g.boundingSphere.z), std::bit_cast<u32>(g.boundingSphere.w),
            std::bit_cast<u32>(g.groupError), std::bit_cast<u32>(g.parentError),
            g.lodLevel, g.clusterStart, g.clusterCount, g.parentGroupIndex, g.pageIndex, g.flags,
            std::bit_cast<u32>(g.aabbMinPad.x), std::bit_cast<u32>(g.aabbMinPad.y),
            std::bit_cast<u32>(g.aabbMinPad.z), std::bit_cast<u32>(g.aabbMinPad.w),
        };
        appendLe(w, 16u);
    }

    void writeGpuDagNode(const gpu::GpuDagNode& n) {
        const u32 w[16] = {
            std::bit_cast<u32>(n.boundingSphere.x), std::bit_cast<u32>(n.boundingSphere.y),
            std::bit_cast<u32>(n.boundingSphere.z), std::bit_cast<u32>(n.boundingSphere.w),
            std::bit_cast<u32>(n.parentBoundingSphere.x), std::bit_cast<u32>(n.parentBoundingSphere.y),
            std::bit_cast<u32>(n.parentBoundingSphere.z), std::bit_cast<u32>(n.parentBoundingSphere.w),
            std::bit_cast<u32>(n.error), std::bit_cast<u32>(n.parentError),
            n.childOffset, n.childCount, n.groupIndex, n.pageIndex, n.lodLevel, n.flags,
        };
        appendLe(w, 16u);
    }

    [[nodiscard]] std::vector<u8>& buffer() noexcept {
        return buf_;
    }

    [[nodiscard]] const std::vector<u8>& buffer() const noexcept {
        return buf_;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return buf_.size();
    }

private:
    /// Appends `count` unsigned integers in little-endian order with a single resize.
    template <typename UInt>
    void appendLe(const UInt* values, std::size_t count) {
        static_assert(std::is_unsigned_v<UInt>, "appendLe expects unsigned integers");
        const std::size_t offset = buf_.size();
        buf_.resize(offset + count * sizeof(UInt));
        u8* dst = buf_.data() + offset;
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(dst, values, count * sizeof(UInt));
        } else {
            for (std::size_t i = 0; i < count; ++i) {
                for (std::size_t b = 0; b < sizeof(UInt); ++b) {
                    *dst++ = static_cast<u8>((values[i] >> (8u * b)) & 0xFFu);
                }
            }
        }
    }

    std::vector<u8> buf_;
};

class ByteReader {
public:
    explicit ByteReader(ByteSpan span) noexcept : data_(span.data()), size_(span.size()) {}

    [[nodiscard]] std::size_t offset() const noexcept {
        return offset_;
    }

    [[nodiscard]] std::size_t remaining() const noexcept {
        return (offset_ <= size_) ? (size_ - offset_) : 0u;
    }

    [[nodiscard]] bool skip(std::size_t count) noexcept {
        if (count > remaining()) {
            return false;
        }
        offset_ += count;
        return true;
    }

    [[nodiscard]] bool readU8(u8& out) noexcept {
        if (remaining() < 1) {
            return false;
        }
        out = data_[offset_++];
        return true;
    }

    [[nodiscard]] bool readU16(u16& out) noexcept {
        if (remaining() < 2) {
            return false;
        }
        out = static_cast<u16>(data_[offset_]) |
              static_cast<u16>(static_cast<u16>(data_[offset_ + 1]) << 8u);
        offset_ += 2;
        return true;
    }

    [[nodiscard]] bool readU32(u32& out) noexcept {
        if (remaining() < 4) {
            return false;
        }
        out = static_cast<u32>(data_[offset_]) |
              (static_cast<u32>(data_[offset_ + 1]) << 8u) |
              (static_cast<u32>(data_[offset_ + 2]) << 16u) |
              (static_cast<u32>(data_[offset_ + 3]) << 24u);
        offset_ += 4;
        return true;
    }

    [[nodiscard]] bool readI32(i32& out) noexcept {
        u32 bits = 0;
        if (!readU32(bits)) {
            return false;
        }
        out = std::bit_cast<i32>(bits);
        return true;
    }

    [[nodiscard]] bool readU64(u64& out) noexcept {
        if (remaining() < 8) {
            return false;
        }
        u64 val = 0;
        for (unsigned i = 0; i < 8u; ++i) {
            val |= static_cast<u64>(data_[offset_ + i]) << (i * 8u);
        }
        offset_ += 8;
        out = val;
        return true;
    }

    [[nodiscard]] bool readF32(float& out) noexcept {
        u32 bits = 0;
        if (!readU32(bits)) {
            return false;
        }
        out = std::bit_cast<float>(bits);
        return true;
    }

    [[nodiscard]] bool readVec2(cyskalyr::Vec2& out) noexcept {
        return readF32(out.x) && readF32(out.y);
    }

    [[nodiscard]] bool readVec3(cyskalyr::Vec3& out) noexcept {
        return readF32(out.x) && readF32(out.y) && readF32(out.z);
    }

    [[nodiscard]] bool readFloat4(gpu::Float4& out) noexcept {
        return readF32(out.x) && readF32(out.y) && readF32(out.z) && readF32(out.w);
    }

    [[nodiscard]] bool readAabb(cyskalyr::Aabb& out) noexcept {
        return readVec3(out.lower) && readVec3(out.upper);
    }

    [[nodiscard]] bool readSphere(cyskalyr::Sphere& out) noexcept {
        return readVec3(out.center) && readF32(out.radius);
    }

    [[nodiscard]] bool readMat4(cyskalyr::Mat4& out) noexcept {
        cyskalyr::Vec4* columns[4] = {&out.c0, &out.c1, &out.c2, &out.c3};
        for (cyskalyr::Vec4* c : columns) {
            if (!readF32(c->x) || !readF32(c->y) || !readF32(c->z) || !readF32(c->w)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool readSpan(std::size_t count, ByteSpan& out) noexcept {
        if (count > remaining()) {
            return false;
        }
        out = ByteSpan(data_ + offset_, count);
        offset_ += count;
        return true;
    }

    [[nodiscard]] bool readString(std::string& out) {
        u32 len = 0;
        if (!readU32(len) || len > remaining()) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data_ + offset_), len);
        offset_ += len;
        return true;
    }

    [[nodiscard]] bool readGpuMeshlet(gpu::GpuMeshlet& m) noexcept {
        return readU32(m.vertexOffset) && readU32(m.triangleOffset) && readU32(m.vertexCount) &&
               readU32(m.triangleCount) && readFloat4(m.boundingSphere) &&
               readFloat4(m.normalCone) && readU32(m.materialIndex) && readU32(m.groupIndex) &&
               readU32(m.flags) && readU32(m.pageIndex);
    }

    [[nodiscard]] bool readGpuClusterGroup(gpu::GpuClusterGroup& g) noexcept {
        return readFloat4(g.boundingSphere) && readF32(g.groupError) && readF32(g.parentError) &&
               readU32(g.lodLevel) && readU32(g.clusterStart) && readU32(g.clusterCount) &&
               readU32(g.parentGroupIndex) && readU32(g.pageIndex) && readU32(g.flags) &&
               readFloat4(g.aabbMinPad);
    }

    [[nodiscard]] bool readGpuDagNode(gpu::GpuDagNode& n) noexcept {
        return readFloat4(n.boundingSphere) && readFloat4(n.parentBoundingSphere) &&
               readF32(n.error) && readF32(n.parentError) && readU32(n.childOffset) &&
               readU32(n.childCount) && readU32(n.groupIndex) && readU32(n.pageIndex) &&
               readU32(n.lodLevel) && readU32(n.flags);
    }

private:
    const u8* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t offset_ = 0;
};

} // namespace cyprisme::detail
