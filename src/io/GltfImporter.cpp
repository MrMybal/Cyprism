#if defined(_MSC_VER)
#pragma warning(push, 0)
#define _CRT_SECURE_NO_WARNINGS
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Weverything"
#endif

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

#include "cyprisme/io/GltfImporter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cyprisme {
namespace {

struct CgltfDeleter {
    void operator()(cgltf_data* data) const noexcept {
        if (data) {
            cgltf_free(data);
        }
    }
};

using CgltfPtr = std::unique_ptr<cgltf_data, CgltfDeleter>;

[[nodiscard]] Mat4d mat4dFromTrs(const cgltf_node* node) noexcept {
    if (node->has_matrix) {
        Mat4d m{};
        for (int i = 0; i < 16; ++i) {
            m.m[i] = static_cast<double>(node->matrix[i]);
        }
        return m;
    }

    const double tx = node->has_translation ? static_cast<double>(node->translation[0]) : 0.0;
    const double ty = node->has_translation ? static_cast<double>(node->translation[1]) : 0.0;
    const double tz = node->has_translation ? static_cast<double>(node->translation[2]) : 0.0;

    const double sx = node->has_scale ? static_cast<double>(node->scale[0]) : 1.0;
    const double sy = node->has_scale ? static_cast<double>(node->scale[1]) : 1.0;
    const double sz = node->has_scale ? static_cast<double>(node->scale[2]) : 1.0;

    double qx = node->has_rotation ? static_cast<double>(node->rotation[0]) : 0.0;
    double qy = node->has_rotation ? static_cast<double>(node->rotation[1]) : 0.0;
    double qz = node->has_rotation ? static_cast<double>(node->rotation[2]) : 0.0;
    double qw = node->has_rotation ? static_cast<double>(node->rotation[3]) : 1.0;
    const double qLen = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (qLen > 1e-12) {
        qx /= qLen;
        qy /= qLen;
        qz /= qLen;
        qw /= qLen;
    } else {
        qx = qy = qz = 0.0;
        qw = 1.0;
    }

    const double xx = qx * qx, yy = qy * qy, zz = qz * qz;
    const double xy = qx * qy, xz = qx * qz, yz = qy * qz;
    const double wx = qw * qx, wy = qw * qy, wz = qw * qz;

    Mat4d r{};
    r.m[0] = (1.0 - 2.0 * (yy + zz)) * sx;
    r.m[1] = (2.0 * (xy + wz)) * sx;
    r.m[2] = (2.0 * (xz - wy)) * sx;
    r.m[3] = 0.0;

    r.m[4] = (2.0 * (xy - wz)) * sy;
    r.m[5] = (1.0 - 2.0 * (xx + zz)) * sy;
    r.m[6] = (2.0 * (yz + wx)) * sy;
    r.m[7] = 0.0;

    r.m[8] = (2.0 * (xz + wy)) * sz;
    r.m[9] = (2.0 * (yz - wx)) * sz;
    r.m[10] = (1.0 - 2.0 * (xx + yy)) * sz;
    r.m[11] = 0.0;

    r.m[12] = tx;
    r.m[13] = ty;
    r.m[14] = tz;
    r.m[15] = 1.0;
    return r;
}

[[nodiscard]] Mat4d computeNodeWorldTransformDouble(const cgltf_node* node) noexcept {
    Mat4d local = mat4dFromTrs(node);
    if (!node->parent) {
        return local;
    }
    return multiply(computeNodeWorldTransformDouble(node->parent), local);
}

/// Everything needed to bake a node world transform into vertex data, derived once per node so the
/// per-vertex loops only do multiply-adds (no matrix inversion, no branches on the matrix).
struct BakedTransform {
    Mat4d world = Mat4d::identity(); ///< Positions (affine, double precision).
    double linear[9] = {};           ///< Upper 3x3, column-major: tangents, position deltas.
    double normal[9] = {};           ///< Inverse-transpose of the upper 3x3, column-major: normals.
    double normalDeltaScale = 1.0;   ///< cbrt(|det|): keeps normal deltas unit-consistent.
    bool flipWinding = false;        ///< det < 0: mirror transform, triangles must be re-wound.
};

[[nodiscard]] BakedTransform makeBakedTransform(const Mat4d& world) noexcept {
    BakedTransform bt{};
    bt.world = world;
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            bt.linear[c * 3 + r] = world.m[c * 4 + r];
        }
    }
    const double* a0 = bt.linear + 0;
    const double* a1 = bt.linear + 3;
    const double* a2 = bt.linear + 6;
    // Columns of the cofactor matrix (== det * inverse-transpose): a1 x a2, a2 x a0, a0 x a1.
    const auto cross = [](const double* u, const double* v, double* out) noexcept {
        out[0] = u[1] * v[2] - u[2] * v[1];
        out[1] = u[2] * v[0] - u[0] * v[2];
        out[2] = u[0] * v[1] - u[1] * v[0];
    };
    cross(a1, a2, bt.normal + 0);
    cross(a2, a0, bt.normal + 3);
    cross(a0, a1, bt.normal + 6);
    const double det = a0[0] * bt.normal[0] + a0[1] * bt.normal[1] + a0[2] * bt.normal[2];
    if (std::isfinite(det) && std::fabs(det) > 1e-300) {
        const double invDet = 1.0 / det;
        for (double& e : bt.normal) {
            e *= invDet;
        }
        bt.flipWinding = det < 0.0;
        bt.normalDeltaScale = std::cbrt(std::fabs(det));
    }
    return bt;
}

/// out = M3 * v (M3 column-major 3x3), computed in double precision.
[[nodiscard]] inline Vec3 mul3x3(const double* m3, float x, float y, float z) noexcept {
    const double dx = static_cast<double>(x);
    const double dy = static_cast<double>(y);
    const double dz = static_cast<double>(z);
    return {static_cast<float>(m3[0] * dx + m3[3] * dy + m3[6] * dz),
            static_cast<float>(m3[1] * dx + m3[4] * dy + m3[7] * dz),
            static_cast<float>(m3[2] * dx + m3[5] * dy + m3[8] * dz)};
}

[[nodiscard]] SurfaceFlags mapGltfMaterialFlags(const cgltf_material* mat) noexcept {
    if (!mat) {
        return SurfaceFlags::DefaultOpaque;
    }
    SurfaceFlags sf = SurfaceFlags::None;
    switch (mat->alpha_mode) {
    case cgltf_alpha_mode_opaque:
        sf = SurfaceFlags::Opaque | SurfaceFlags::BlocksCollision | SurfaceFlags::BlocksVisibility;
        break;
    case cgltf_alpha_mode_mask:
        sf = SurfaceFlags::AlphaTested | SurfaceFlags::BlocksCollision |
             SurfaceFlags::BlocksVisibility;
        break;
    case cgltf_alpha_mode_blend:
        sf = SurfaceFlags::Translucent | SurfaceFlags::RenderOnly;
        break;
    default:
        sf = SurfaceFlags::DefaultOpaque;
        break;
    }
    if (mat->double_sided) {
        sf |= SurfaceFlags::DoubleSided;
    }
    return sf;
}

[[nodiscard]] std::vector<MaterialSlot> extractMaterials(const cgltf_data* data) {
    std::vector<MaterialSlot> materials;
    if (data->materials_count == 0) {
        materials.push_back(MaterialSlot{"default", SurfaceFlags::DefaultOpaque, 0.5f, 0u});
        return materials;
    }
    materials.reserve(data->materials_count);
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const cgltf_material& m = data->materials[i];
        MaterialSlot slot{};
        slot.name = m.name ? std::string(m.name) : ("material_" + std::to_string(i));
        slot.flags = mapGltfMaterialFlags(&m);
        slot.alphaCutoff = m.alpha_cutoff;
        slot.userTag = static_cast<u32>(i);
        materials.push_back(std::move(slot));
    }
    return materials;
}

[[nodiscard]] u32 findMaterialIndex(const cgltf_data* data, const cgltf_material* mat) noexcept {
    if (!mat || data->materials_count == 0) {
        return 0u;
    }
    const auto idx = static_cast<std::ptrdiff_t>(mat - data->materials);
    if (idx >= 0 && static_cast<cgltf_size>(idx) < data->materials_count) {
        return static_cast<u32>(idx);
    }
    return 0u;
}

/// Reads `count` elements of `comps` floats from `acc` into `out`. Elements past the accessor
/// count, and components the accessor does not have, take `defaults` (`comps` values).
///
/// Always goes through `cgltf_accessor_unpack_floats`, which applies sparse substitution and
/// zero-fills accessors without a buffer view (the per-element `cgltf_accessor_read_float` returns
/// 0 *without writing* for sparse accessors). The whole accessor is unpacked because sparse writes
/// are addressed by the accessor's own element index. `scratch` is reused across calls so a
/// primitive costs at most one temporary allocation. Returns false if cgltf cannot decode the
/// accessor (e.g. compressed buffer view without decoded data).
[[nodiscard]] bool readFloatElements(const cgltf_accessor* acc, std::size_t count,
                                     std::size_t comps, const float* defaults,
                                     std::vector<float>& out, std::vector<float>& scratch) {
    out.resize(count * comps);
    const auto fillDefaults = [&](std::size_t from) {
        for (std::size_t i = from; i < count; ++i) {
            std::memcpy(out.data() + i * comps, defaults, comps * sizeof(float));
        }
    };
    if (!acc || count == 0u) {
        fillDefaults(0u);
        return true;
    }
    const std::size_t nc = cgltf_num_components(acc->type);
    const std::size_t avail = static_cast<std::size_t>(acc->count);
    const std::size_t n = std::min(count, avail);
    if (nc == comps && n == avail) {
        // Fast path: unpack straight into the destination.
        if (cgltf_accessor_unpack_floats(acc, out.data(), avail * nc) != avail * nc) {
            return false;
        }
    } else {
        scratch.resize(avail * nc);
        if (cgltf_accessor_unpack_floats(acc, scratch.data(), scratch.size()) != scratch.size()) {
            return false;
        }
        const std::size_t copyComps = std::min(nc, comps);
        for (std::size_t i = 0; i < n; ++i) {
            float* dst = out.data() + i * comps;
            std::memcpy(dst, scratch.data() + i * nc, copyComps * sizeof(float));
            if (copyComps < comps) {
                std::memcpy(dst + copyComps, defaults + copyComps,
                            (comps - copyComps) * sizeof(float));
            }
        }
    }
    fillDefaults(n);
    return true;
}

/// Raw (untransformed) primitive data decoded once from cgltf, shared by the per-node mesh and the
/// merged mesh so accessors are never decoded twice.
struct DecodedPrimitive {
    bool valid = false;
    std::size_t vCount = 0;
    u32 materialIndex = 0;
    std::vector<float> positions; // 3 per vertex
    std::vector<float> normals;   // 3 per vertex (empty if absent)
    std::vector<float> tangents;  // 4 per vertex
    std::vector<float> uv0;       // 2 per vertex
    std::vector<float> uv1;       // 2 per vertex
    std::vector<float> colors;    // 4 per vertex
    std::vector<cgltf_uint> joints;
    std::vector<float> weights; // 4 per vertex
    bool hasSkin = false;

    struct MorphDeltas {
        std::size_t count = 0; // min(vCount, positionDelta accessor count); 0 if no position deltas
        std::vector<float> dp;
        std::vector<float> dn;
    };
    std::size_t targetsCount = 0;
    std::vector<MorphDeltas> morphs;

    std::vector<u32> indices; // local (no base vertex), always a multiple of 3

    /// Non-null when the primitive is malformed (undecodable accessor, index out of range); the
    /// importer then fails with StatusCode::CorruptData and this message.
    const char* error = nullptr;
};

[[nodiscard]] DecodedPrimitive decodePrimitive(const cgltf_data* data,
                                               const cgltf_primitive& prim) {
    DecodedPrimitive d{};
    if (prim.type != cgltf_primitive_type_triangles) {
        return d;
    }

    const cgltf_accessor* posAcc = nullptr;
    const cgltf_accessor* normAcc = nullptr;
    const cgltf_accessor* tanAcc = nullptr;
    const cgltf_accessor* uv0Acc = nullptr;
    const cgltf_accessor* uv1Acc = nullptr;
    const cgltf_accessor* colAcc = nullptr;
    const cgltf_accessor* jointsAcc = nullptr;
    const cgltf_accessor* weightsAcc = nullptr;

    for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
        const auto& attr = prim.attributes[a];
        switch (attr.type) {
        case cgltf_attribute_type_position:
            posAcc = attr.data;
            break;
        case cgltf_attribute_type_normal:
            normAcc = attr.data;
            break;
        case cgltf_attribute_type_tangent:
            tanAcc = attr.data;
            break;
        case cgltf_attribute_type_texcoord:
            if (attr.index == 0) uv0Acc = attr.data;
            else if (attr.index == 1) uv1Acc = attr.data;
            break;
        case cgltf_attribute_type_color:
            if (attr.index == 0) colAcc = attr.data;
            break;
        case cgltf_attribute_type_joints:
            if (attr.index == 0) jointsAcc = attr.data;
            break;
        case cgltf_attribute_type_weights:
            if (attr.index == 0) weightsAcc = attr.data;
            break;
        default:
            break;
        }
    }

    if (!posAcc || posAcc->count == 0) {
        return d;
    }

    d.valid = true;
    d.vCount = static_cast<std::size_t>(posAcc->count);
    d.materialIndex = findMaterialIndex(data, prim.material);
    const std::size_t vCount = d.vCount;

    static constexpr float kZero4[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static constexpr float kTangentDefault[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    static constexpr float kColorDefault[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    static constexpr float kWeightDefault[4] = {1.0f, 0.0f, 0.0f, 0.0f};

    const auto fail = [&d](const char* message) -> DecodedPrimitive {
        d.valid = false;
        d.error = message;
        return std::move(d);
    };
    static constexpr const char* kUndecodable = "glTF accessor data could not be decoded";

    std::vector<float> scratch;
    bool ok = readFloatElements(posAcc, vCount, 3u, kZero4, d.positions, scratch);
    if (normAcc) ok = ok && readFloatElements(normAcc, vCount, 3u, kZero4, d.normals, scratch);
    if (tanAcc) {
        ok = ok && readFloatElements(tanAcc, vCount, 4u, kTangentDefault, d.tangents, scratch);
    }
    if (uv0Acc) ok = ok && readFloatElements(uv0Acc, vCount, 2u, kZero4, d.uv0, scratch);
    if (uv1Acc) ok = ok && readFloatElements(uv1Acc, vCount, 2u, kZero4, d.uv1, scratch);
    if (colAcc) {
        ok = ok && readFloatElements(colAcc, vCount, 4u, kColorDefault, d.colors, scratch);
    }
    d.hasSkin = (jointsAcc != nullptr && weightsAcc != nullptr);
    if (d.hasSkin) {
        // JOINTS_0 is u8/u16 (exact as float); unpack_floats also handles sparse accessors.
        std::vector<float> jointsF;
        ok = ok && readFloatElements(jointsAcc, vCount, 4u, kZero4, jointsF, scratch);
        ok = ok && readFloatElements(weightsAcc, vCount, 4u, kWeightDefault, d.weights, scratch);
        if (ok) {
            d.joints.resize(vCount * 4u);
            for (std::size_t i = 0; i < jointsF.size(); ++i) {
                const float j = jointsF[i];
                d.joints[i] = j > 0.0f ? static_cast<cgltf_uint>(j) : 0u;
            }
        }
    }
    if (!ok) {
        return fail(kUndecodable);
    }

    // Morph targets (raw deltas)
    d.targetsCount = static_cast<std::size_t>(prim.targets_count);
    d.morphs.resize(d.targetsCount);
    for (cgltf_size t = 0; t < prim.targets_count; ++t) {
        const cgltf_accessor* dPos = nullptr;
        const cgltf_accessor* dNorm = nullptr;
        for (cgltf_size a = 0; a < prim.targets[t].attributes_count; ++a) {
            if (prim.targets[t].attributes[a].type == cgltf_attribute_type_position) {
                dPos = prim.targets[t].attributes[a].data;
            } else if (prim.targets[t].attributes[a].type == cgltf_attribute_type_normal) {
                dNorm = prim.targets[t].attributes[a].data;
            }
        }
        if (!dPos) {
            continue;
        }
        auto& md = d.morphs[t];
        md.count = std::min<std::size_t>(vCount, dPos->count);
        if (!readFloatElements(dPos, md.count, 3u, kZero4, md.dp, scratch)) {
            return fail(kUndecodable);
        }
        if (dNorm) {
            const std::size_t nCount = std::min<std::size_t>(md.count, dNorm->count);
            if (!readFloatElements(dNorm, nCount, 3u, kZero4, md.dn, scratch)) {
                return fail(kUndecodable);
            }
        }
        md.dn.resize(md.count * 3u, 0.0f);
    }

    // Indices
    if (prim.indices && prim.indices->count > 0) {
        const cgltf_accessor* idxAcc = prim.indices;
        const std::size_t iCount = static_cast<std::size_t>(idxAcc->count);
        d.indices.resize(iCount);
        if (idxAcc->is_sparse) {
            // cgltf has no sparse index unpacker; go through floats, which is exact for every
            // valid index as long as the vertex count fits in a float mantissa (2^24).
            if (vCount > (std::size_t{1} << 24u)) {
                return fail("sparse glTF index accessor on a primitive with > 2^24 vertices");
            }
            if (cgltf_num_components(idxAcc->type) != 1u) {
                return fail(kUndecodable);
            }
            scratch.resize(iCount);
            if (cgltf_accessor_unpack_floats(idxAcc, scratch.data(), iCount) != iCount) {
                return fail(kUndecodable);
            }
            for (std::size_t i = 0; i < iCount; ++i) {
                const float v = scratch[i];
                // Negative/NaN map to vCount so the range check below rejects them.
                d.indices[i] = v >= 0.0f ? static_cast<u32>(v) : static_cast<u32>(vCount);
            }
        } else if (idxAcc->buffer_view == nullptr) {
            // glTF: an accessor without a buffer view is all zeros.
            std::fill(d.indices.begin(), d.indices.end(), 0u);
        } else if (cgltf_accessor_unpack_indices(idxAcc, d.indices.data(), sizeof(u32), iCount) !=
                   iCount) {
            return fail(kUndecodable);
        }
        // cgltf_validate only bounds-checks plain (non-sparse, uncompressed) index buffers, so
        // check every index against the POSITION count here: an out-of-range index would make
        // every later stage read past the vertex streams.
        u32 maxIndex = 0u;
        for (const u32 idx : d.indices) {
            maxIndex = idx > maxIndex ? idx : maxIndex;
        }
        if (static_cast<std::size_t>(maxIndex) >= vCount) {
            return fail("glTF primitive index references a missing vertex");
        }
    } else {
        d.indices.resize(vCount);
        for (std::size_t i = 0; i < vCount; ++i) {
            d.indices[i] = static_cast<u32>(i);
        }
    }
    // Drop a trailing incomplete triangle (the cleaner rejects index counts not divisible by 3).
    d.indices.resize(d.indices.size() - d.indices.size() % 3u);
    return d;
}

/// Appends `d` to `dst`. When `xf` is non-null the node world transform is baked in: positions by
/// the affine matrix, normals by the inverse-transpose, tangents by the linear part (w flipped for
/// mirror transforms so the bitangent keeps following the UV v axis), morph deltas by the linear
/// part only, and triangle winding is reversed when the transform mirrors (det < 0).
void appendDecodedPrimitive(const DecodedPrimitive& d, const BakedTransform* xf, RawMesh& dst) {
    if (!d.valid) {
        return;
    }

    const u32 baseVertex = static_cast<u32>(dst.positions.size());
    const std::size_t vCount = d.vCount;
    const bool hasNorm = !d.normals.empty();
    const bool hasTan = !d.tangents.empty();
    const bool hasUv0 = !d.uv0.empty();
    const bool hasUv1 = !d.uv1.empty();
    const bool hasCol = !d.colors.empty();

    // Backfill optional streams if prior primitives didn't have them
    auto ensureStream = [&](auto& vec, const auto& defaultVal, bool present) {
        if (present || !vec.empty()) {
            vec.resize(baseVertex + vCount, defaultVal);
        }
    };

    dst.positions.resize(baseVertex + vCount);
    ensureStream(dst.normals, Vec3{0.0f, 1.0f, 0.0f}, hasNorm);
    ensureStream(dst.tangents, Vec4{1.0f, 0.0f, 0.0f, 1.0f}, hasTan);
    ensureStream(dst.uv0, Vec2{0.0f, 0.0f}, hasUv0);
    ensureStream(dst.uv1, Vec2{0.0f, 0.0f}, hasUv1);
    ensureStream(dst.colors, Vec4{1.0f, 1.0f, 1.0f, 1.0f}, hasCol);
    ensureStream(dst.skinBoneIndices, std::array<u16, 4>{0, 0, 0, 0}, d.hasSkin);
    ensureStream(dst.skinBoneWeights, std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f}, d.hasSkin);

    for (std::size_t i = 0; i < vCount; ++i) {
        const float* p = d.positions.data() + i * 3u;
        Vec3 pos{p[0], p[1], p[2]};
        if (xf) {
            const Vec3d tp = transformPoint(xf->world, pos);
            pos = {static_cast<float>(tp.x), static_cast<float>(tp.y), static_cast<float>(tp.z)};
        }
        dst.positions[baseVertex + i] = pos;

        if (hasNorm) {
            const float* n = d.normals.data() + i * 3u;
            Vec3 nv{n[0], n[1], n[2]};
            if (xf) {
                nv = mul3x3(xf->normal, n[0], n[1], n[2]);
            }
            dst.normals[baseVertex + i] = normalizeSafe(nv, {0.0f, 1.0f, 0.0f});
        }
        if (hasTan) {
            const float* t = d.tangents.data() + i * 4u;
            Vec3 tv{t[0], t[1], t[2]};
            float w = t[3] < 0.0f ? -1.0f : 1.0f;
            if (xf) {
                tv = normalizeSafe(mul3x3(xf->linear, t[0], t[1], t[2]), {1.0f, 0.0f, 0.0f});
                w = xf->flipWinding ? -w : w;
            }
            dst.tangents[baseVertex + i] = {tv.x, tv.y, tv.z, w};
        }
        if (hasUv0) {
            dst.uv0[baseVertex + i] = {d.uv0[i * 2u], d.uv0[i * 2u + 1u]};
        }
        if (hasUv1) {
            dst.uv1[baseVertex + i] = {d.uv1[i * 2u], d.uv1[i * 2u + 1u]};
        }
        if (hasCol) {
            const float* c = d.colors.data() + i * 4u;
            dst.colors[baseVertex + i] = {c[0], c[1], c[2], c[3]};
        }
        if (d.hasSkin) {
            const cgltf_uint* j = d.joints.data() + i * 4u;
            const float* w = d.weights.data() + i * 4u;
            dst.skinBoneIndices[baseVertex + i] = {
                static_cast<u16>(j[0]), static_cast<u16>(j[1]), static_cast<u16>(j[2]),
                static_cast<u16>(j[3])};
            dst.skinBoneWeights[baseVertex + i] = {w[0], w[1], w[2], w[3]};
        }
    }

    // Morph targets
    if (d.targetsCount > 0) {
        if (dst.morphTargets.size() < d.targetsCount) {
            dst.morphTargets.resize(d.targetsCount);
        }
        for (std::size_t t = 0; t < d.targetsCount; ++t) {
            auto& mt = dst.morphTargets[t];
            if (mt.name.empty()) {
                mt.name = "morph_" + std::to_string(t);
            }
            const auto& md = d.morphs[t];
            for (std::size_t i = 0; i < md.count; ++i) {
                const float* dp = md.dp.data() + i * 3u;
                const float* dn = md.dn.data() + i * 3u;
                const bool hasDp = dp[0] != 0.0f || dp[1] != 0.0f || dp[2] != 0.0f;
                const bool hasDn = dn[0] != 0.0f || dn[1] != 0.0f || dn[2] != 0.0f;
                if (!hasDp && !hasDn) {
                    continue;
                }
                Vec3 tdp{dp[0], dp[1], dp[2]};
                Vec3 tdn{dn[0], dn[1], dn[2]};
                if (xf) {
                    // Deltas are directions: linear part only, no translation.
                    if (hasDp) {
                        tdp = mul3x3(xf->linear, dp[0], dp[1], dp[2]);
                    }
                    if (hasDn) {
                        if (hasNorm) {
                            // Exact at weight 1: transformed morphed normal minus transformed base
                            // normal (the inverse-transpose is not length preserving).
                            const float* n = d.normals.data() + i * 3u;
                            const Vec3 base = dst.normals[baseVertex + i];
                            const Vec3 morphed =
                                normalizeSafe(mul3x3(xf->normal, n[0] + dn[0], n[1] + dn[1],
                                                     n[2] + dn[2]),
                                              base);
                            tdn = {morphed.x - base.x, morphed.y - base.y, morphed.z - base.z};
                        } else {
                            const float s = static_cast<float>(xf->normalDeltaScale);
                            const Vec3 v = mul3x3(xf->normal, dn[0], dn[1], dn[2]);
                            tdn = {v.x * s, v.y * s, v.z * s};
                        }
                    }
                }
                mt.deltas.push_back({baseVertex + static_cast<u32>(i), tdp, tdn});
            }
        }
    }

    // Indices
    const u32 firstIdx = static_cast<u32>(dst.indices.size());
    dst.indices.resize(dst.indices.size() + d.indices.size());
    u32* outIdx = dst.indices.data() + firstIdx;
    const std::size_t srcIdxCount = d.indices.size(); // multiple of 3 (see decodePrimitive)
    if (xf && xf->flipWinding) {
        for (std::size_t i = 0; i < srcIdxCount; i += 3u) {
            outIdx[i + 0u] = baseVertex + d.indices[i + 0u];
            outIdx[i + 1u] = baseVertex + d.indices[i + 2u];
            outIdx[i + 2u] = baseVertex + d.indices[i + 1u];
        }
    } else {
        for (std::size_t i = 0; i < srcIdxCount; ++i) {
            outIdx[i] = baseVertex + d.indices[i];
        }
    }
    const u32 idxCount = static_cast<u32>(dst.indices.size()) - firstIdx;
    if (idxCount >= 3u) {
        RawSubmesh sm{};
        sm.materialIndex = d.materialIndex;
        sm.firstIndex = firstIdx;
        sm.indexCount = idxCount;
        dst.submeshes.push_back(sm);
    }
}

void extractSkin(const cgltf_skin* skin, std::vector<SkeletonBone>& outBones) {
    if (!skin || skin->joints_count == 0) {
        return;
    }
    outBones.resize(skin->joints_count);
    // Unpack all inverse bind matrices at once: handles sparse accessors (per-element reads return
    // 0 without writing for those) and avoids one accessor lookup per joint.
    std::vector<float> ibm;
    std::size_t ibmCount = 0;
    if (const cgltf_accessor* ibmAcc = skin->inverse_bind_matrices;
        ibmAcc && cgltf_num_components(ibmAcc->type) == 16u) {
        ibm.resize(static_cast<std::size_t>(ibmAcc->count) * 16u);
        if (cgltf_accessor_unpack_floats(ibmAcc, ibm.data(), ibm.size()) == ibm.size()) {
            ibmCount = static_cast<std::size_t>(ibmAcc->count);
        }
    }
    for (cgltf_size j = 0; j < skin->joints_count; ++j) {
        const cgltf_node* joint = skin->joints[j];
        SkeletonBone bone{};
        bone.name = joint->name ? std::string(joint->name) : ("bone_" + std::to_string(j));
        bone.parentIndex = -1;
        if (joint->parent) {
            for (cgltf_size k = 0; k < skin->joints_count; ++k) {
                if (skin->joints[k] == joint->parent) {
                    bone.parentIndex = static_cast<i32>(k);
                    break;
                }
            }
        }
        if (j < ibmCount) {
            std::memcpy(bone.inverseBindMatrix.m, ibm.data() + j * 16u, 16u * sizeof(float));
        }
        const Mat4d localD = mat4dFromTrs(joint);
        for (int e = 0; e < 16; ++e) {
            bone.bindLocalMatrix.m[e] = static_cast<float>(localD.m[e]);
        }
        outBones[j] = std::move(bone);
    }
}

[[nodiscard]] Result<GltfImportResult> convertCgltfData(const cgltf_data* data,
                                                        const GltfImportOptions& options) {
    GltfImportResult result{};
    const auto materials = extractMaterials(data);
    result.mergedMesh.materials = materials;

    bool foundMeshNode = false;
    for (cgltf_size n = 0; n < data->nodes_count; ++n) {
        const cgltf_node& node = data->nodes[n];
        if (!node.mesh) {
            continue;
        }
        foundMeshNode = true;
        const Mat4d worldXform = computeNodeWorldTransformDouble(&node);
        // glTF 2.0 (3.7.3.3): the transform of a node that instantiates a skinned mesh is ignored;
        // only the joint hierarchy places the vertices. Keep skinned meshes in bind space.
        const BakedTransform baked = makeBakedTransform(worldXform);
        const BakedTransform* xformPtr =
            (options.applyNodeTransforms && node.skin == nullptr) ? &baked : nullptr;

        GltfImportedMesh entry{};
        entry.name = node.name ? std::string(node.name)
                               : (node.mesh->name ? std::string(node.mesh->name)
                                                  : ("mesh_" + std::to_string(n)));
        entry.worldTransform = worldXform;
        entry.mesh.materials = materials;
        if (node.skin) {
            extractSkin(node.skin, entry.mesh.skeleton);
            if (result.mergedMesh.skeleton.empty()) {
                result.mergedMesh.skeleton = entry.mesh.skeleton;
            }
        }

        for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
            // Decode accessors once; derive both the local and the merged (transformed) copy.
            const DecodedPrimitive decoded = decodePrimitive(data, node.mesh->primitives[p]);
            if (decoded.error) {
                return Result<GltfImportResult>::error(StatusCode::CorruptData, decoded.error);
            }
            appendDecodedPrimitive(decoded, nullptr, entry.mesh);
            if (options.mergeMeshes) {
                appendDecodedPrimitive(decoded, xformPtr, result.mergedMesh);
            }
        }
        result.meshes.push_back(std::move(entry));
    }

    // Fallback: glTF files with meshes not referenced by any node
    if (!foundMeshNode) {
        for (cgltf_size m = 0; m < data->meshes_count; ++m) {
            const cgltf_mesh& mesh = data->meshes[m];
            GltfImportedMesh entry{};
            entry.name = mesh.name ? std::string(mesh.name) : ("mesh_" + std::to_string(m));
            entry.mesh.materials = materials;
            for (cgltf_size p = 0; p < mesh.primitives_count; ++p) {
                const DecodedPrimitive decoded = decodePrimitive(data, mesh.primitives[p]);
                if (decoded.error) {
                    return Result<GltfImportResult>::error(StatusCode::CorruptData,
                                                           decoded.error);
                }
                appendDecodedPrimitive(decoded, nullptr, entry.mesh);
                if (options.mergeMeshes) {
                    appendDecodedPrimitive(decoded, nullptr, result.mergedMesh);
                }
            }
            result.meshes.push_back(std::move(entry));
        }
    }

    if (result.meshes.empty()) {
        return Result<GltfImportResult>::error(StatusCode::EmptyInput,
                                               "glTF file contains no triangle meshes");
    }

    return result;
}

/// Runs cgltf's structural validation (accessor/buffer-view/buffer bounds, attribute count
/// consistency, index bounds, node cycles). Without it a malformed file makes the accessor reads
/// above go out of bounds.
[[nodiscard]] Status validateCgltfData(cgltf_data* data) {
    const cgltf_result vr = cgltf_validate(data);
    if (vr == cgltf_result_success) {
        return Status::ok();
    }
    const char* reason = vr == cgltf_result_data_too_short
                             ? "glTF validation failed: accessor or buffer view exceeds its buffer"
                             : "glTF validation failed: invalid or inconsistent glTF structure";
    return Status::error(StatusCode::CorruptData, reason);
}

} // namespace

Result<GltfImportResult> importGltfFromFile(std::string_view filePath,
                                            const GltfImportOptions& options) {
    cgltf_options copt{};
    cgltf_data* raw = nullptr;
    const std::string pathStr(filePath);
    if (cgltf_parse_file(&copt, pathStr.c_str(), &raw) != cgltf_result_success) {
        return Result<GltfImportResult>::error(StatusCode::IoError, "Failed to parse glTF file");
    }
    CgltfPtr data(raw);
    if (cgltf_load_buffers(&copt, data.get(), pathStr.c_str()) != cgltf_result_success) {
        return Result<GltfImportResult>::error(StatusCode::IoError,
                                               "Failed to load glTF external/embedded buffers");
    }
    if (Status vs = validateCgltfData(data.get()); !vs.isOk()) {
        return Result<GltfImportResult>(std::move(vs));
    }
    return convertCgltfData(data.get(), options);
}

Result<GltfImportResult> importGltfFromMemory(ByteSpan bytes, const GltfImportOptions& options) {
    if (bytes.empty()) {
        return Result<GltfImportResult>::error(StatusCode::EmptyInput, "Empty glTF buffer");
    }
    cgltf_options copt{};
    cgltf_data* raw = nullptr;
    if (cgltf_parse(&copt, bytes.data(), bytes.size(), &raw) != cgltf_result_success) {
        return Result<GltfImportResult>::error(StatusCode::CorruptData,
                                               "Failed to parse glTF from memory");
    }
    CgltfPtr data(raw);
    if (cgltf_load_buffers(&copt, data.get(), nullptr) != cgltf_result_success) {
        return Result<GltfImportResult>::error(StatusCode::CorruptData,
                                               "Failed to decode glTF embedded buffers");
    }
    if (Status vs = validateCgltfData(data.get()); !vs.isOk()) {
        return Result<GltfImportResult>(std::move(vs));
    }
    return convertCgltfData(data.get(), options);
}

} // namespace cyprisme
