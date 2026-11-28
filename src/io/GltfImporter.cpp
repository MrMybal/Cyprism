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

[[nodiscard]] Vec3 transformDirectionDouble(const Mat4d& m, const Vec3& dir) noexcept {
    const double dx = static_cast<double>(dir.x);
    const double dy = static_cast<double>(dir.y);
    const double dz = static_cast<double>(dir.z);
    const Vec3 out{
        static_cast<float>(m.m[0] * dx + m.m[4] * dy + m.m[8] * dz),
        static_cast<float>(m.m[1] * dx + m.m[5] * dy + m.m[9] * dz),
        static_cast<float>(m.m[2] * dx + m.m[6] * dy + m.m[10] * dz),
    };
    return normalizeSafe(out, {0.0f, 1.0f, 0.0f});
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

/// Reads `count` elements of `comps` floats from `acc`, pre-filled with `defaults` (`comps` values).
/// Non-sparse accessors are bulk-unpacked (memcpy for tightly packed float data); other cases use
/// the per-element path, which matches `cgltf_accessor_read_float` semantics exactly.
void readFloatElements(const cgltf_accessor* acc, std::size_t count, std::size_t comps,
                       const float* defaults, std::vector<float>& out) {
    out.resize(count * comps);
    for (std::size_t i = 0; i < count; ++i) {
        std::memcpy(out.data() + i * comps, defaults, comps * sizeof(float));
    }
    if (!acc || count == 0u) {
        return;
    }
    const std::size_t nc = cgltf_num_components(acc->type);
    const std::size_t bulkCount = std::min<std::size_t>(count, acc->count);
    if (!acc->is_sparse && acc->buffer_view != nullptr && nc >= 1u && nc <= comps &&
        bulkCount == count) {
        std::vector<float> tmp(bulkCount * nc);
        if (cgltf_accessor_unpack_floats(acc, tmp.data(), tmp.size()) == tmp.size()) {
            if (nc == comps) {
                std::memcpy(out.data(), tmp.data(), tmp.size() * sizeof(float));
            } else {
                for (std::size_t i = 0; i < bulkCount; ++i) {
                    std::memcpy(out.data() + i * comps, tmp.data() + i * nc, nc * sizeof(float));
                }
            }
            return;
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        cgltf_accessor_read_float(acc, i, out.data() + i * comps, comps);
    }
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

    std::vector<u32> indices; // local (no base vertex)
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

    readFloatElements(posAcc, vCount, 3u, kZero4, d.positions);
    if (normAcc) readFloatElements(normAcc, vCount, 3u, kZero4, d.normals);
    if (tanAcc) readFloatElements(tanAcc, vCount, 4u, kTangentDefault, d.tangents);
    if (uv0Acc) readFloatElements(uv0Acc, vCount, 2u, kZero4, d.uv0);
    if (uv1Acc) readFloatElements(uv1Acc, vCount, 2u, kZero4, d.uv1);
    if (colAcc) readFloatElements(colAcc, vCount, 4u, kColorDefault, d.colors);
    d.hasSkin = (jointsAcc != nullptr && weightsAcc != nullptr);
    if (d.hasSkin) {
        d.joints.assign(vCount * 4u, 0u);
        for (std::size_t i = 0; i < vCount; ++i) {
            cgltf_accessor_read_uint(jointsAcc, i, d.joints.data() + i * 4u, 4);
        }
        readFloatElements(weightsAcc, vCount, 4u, kWeightDefault, d.weights);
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
        readFloatElements(dPos, md.count, 3u, kZero4, md.dp);
        if (dNorm) {
            const std::size_t nCount = std::min<std::size_t>(md.count, dNorm->count);
            readFloatElements(dNorm, nCount, 3u, kZero4, md.dn);
        }
        md.dn.resize(md.count * 3u, 0.0f);
    }

    // Indices
    if (prim.indices && prim.indices->count > 0) {
        const std::size_t iCount = static_cast<std::size_t>(prim.indices->count);
        d.indices.resize(iCount);
        if (cgltf_accessor_unpack_indices(prim.indices, d.indices.data(), sizeof(u32), iCount) !=
            iCount) {
            for (std::size_t i = 0; i < iCount; ++i) {
                d.indices[i] = static_cast<u32>(cgltf_accessor_read_index(prim.indices, i));
            }
        }
    } else {
        d.indices.resize(vCount);
        for (std::size_t i = 0; i < vCount; ++i) {
            d.indices[i] = static_cast<u32>(i);
        }
    }
    return d;
}

void appendDecodedPrimitive(const DecodedPrimitive& d, const Mat4d* worldTransform, RawMesh& dst) {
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
        if (worldTransform) {
            const Vec3d tp = transformPoint(*worldTransform, pos);
            pos = {static_cast<float>(tp.x), static_cast<float>(tp.y), static_cast<float>(tp.z)};
        }
        dst.positions[baseVertex + i] = pos;

        if (hasNorm) {
            const float* n = d.normals.data() + i * 3u;
            Vec3 nv{n[0], n[1], n[2]};
            if (worldTransform) {
                nv = transformDirectionDouble(*worldTransform, nv);
            }
            dst.normals[baseVertex + i] = normalizeSafe(nv, {0.0f, 1.0f, 0.0f});
        }
        if (hasTan) {
            const float* t = d.tangents.data() + i * 4u;
            Vec3 tv{t[0], t[1], t[2]};
            if (worldTransform) {
                tv = transformDirectionDouble(*worldTransform, tv);
            }
            dst.tangents[baseVertex + i] = {tv.x, tv.y, tv.z, t[3] < 0.0f ? -1.0f : 1.0f};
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
                if (dp[0] != 0.0f || dp[1] != 0.0f || dp[2] != 0.0f || dn[0] != 0.0f ||
                    dn[1] != 0.0f || dn[2] != 0.0f) {
                    mt.deltas.push_back({baseVertex + static_cast<u32>(i),
                                         {dp[0], dp[1], dp[2]},
                                         {dn[0], dn[1], dn[2]}});
                }
            }
        }
    }

    // Indices
    const u32 firstIdx = static_cast<u32>(dst.indices.size());
    dst.indices.reserve(dst.indices.size() + d.indices.size());
    for (u32 idx : d.indices) {
        dst.indices.push_back(baseVertex + idx);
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
        if (skin->inverse_bind_matrices && j < skin->inverse_bind_matrices->count) {
            float m[16]{};
            cgltf_accessor_read_float(skin->inverse_bind_matrices, j, m, 16);
            for (int e = 0; e < 16; ++e) {
                bone.inverseBindMatrix.m[e] = m[e];
            }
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
        const Mat4d* xformPtr = options.applyNodeTransforms ? &worldXform : nullptr;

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
    return convertCgltfData(data.get(), options);
}

} // namespace cyprisme
