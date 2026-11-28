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
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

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

void appendPrimitiveToRawMesh(const cgltf_data* data, const cgltf_primitive& prim,
                              const Mat4d* worldTransform, RawMesh& dst) {
    if (prim.type != cgltf_primitive_type_triangles) {
        return;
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
        return;
    }

    const u32 baseVertex = static_cast<u32>(dst.positions.size());
    const std::size_t vCount = static_cast<std::size_t>(posAcc->count);

    // Backfill optional streams if prior primitives didn't have them
    auto ensureStream = [&](auto& vec, const auto& defaultVal, bool present) {
        if (present || !vec.empty()) {
            vec.resize(baseVertex + vCount, defaultVal);
        }
    };

    dst.positions.resize(baseVertex + vCount);
    ensureStream(dst.normals, Vec3{0.0f, 1.0f, 0.0f}, normAcc != nullptr);
    ensureStream(dst.tangents, Vec4{1.0f, 0.0f, 0.0f, 1.0f}, tanAcc != nullptr);
    ensureStream(dst.uv0, Vec2{0.0f, 0.0f}, uv0Acc != nullptr);
    ensureStream(dst.uv1, Vec2{0.0f, 0.0f}, uv1Acc != nullptr);
    ensureStream(dst.colors, Vec4{1.0f, 1.0f, 1.0f, 1.0f}, colAcc != nullptr);
    const bool hasSkin = (jointsAcc != nullptr && weightsAcc != nullptr);
    ensureStream(dst.skinBoneIndices, std::array<u16, 4>{0, 0, 0, 0}, hasSkin);
    ensureStream(dst.skinBoneWeights, std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f}, hasSkin);

    for (std::size_t i = 0; i < vCount; ++i) {
        float p[3]{};
        cgltf_accessor_read_float(posAcc, i, p, 3);
        Vec3 pos{p[0], p[1], p[2]};
        if (worldTransform) {
            const Vec3d tp = transformPoint(*worldTransform, pos);
            pos = {static_cast<float>(tp.x), static_cast<float>(tp.y), static_cast<float>(tp.z)};
        }
        dst.positions[baseVertex + i] = pos;

        if (normAcc) {
            float n[3]{};
            cgltf_accessor_read_float(normAcc, i, n, 3);
            Vec3 nv{n[0], n[1], n[2]};
            if (worldTransform) {
                nv = transformDirectionDouble(*worldTransform, nv);
            }
            dst.normals[baseVertex + i] = normalizeSafe(nv, {0.0f, 1.0f, 0.0f});
        }
        if (tanAcc) {
            float t[4]{1.0f, 0.0f, 0.0f, 1.0f};
            cgltf_accessor_read_float(tanAcc, i, t, 4);
            Vec3 tv{t[0], t[1], t[2]};
            if (worldTransform) {
                tv = transformDirectionDouble(*worldTransform, tv);
            }
            dst.tangents[baseVertex + i] = {tv.x, tv.y, tv.z, t[3] < 0.0f ? -1.0f : 1.0f};
        }
        if (uv0Acc) {
            float uv[2]{};
            cgltf_accessor_read_float(uv0Acc, i, uv, 2);
            dst.uv0[baseVertex + i] = {uv[0], uv[1]};
        }
        if (uv1Acc) {
            float uv[2]{};
            cgltf_accessor_read_float(uv1Acc, i, uv, 2);
            dst.uv1[baseVertex + i] = {uv[0], uv[1]};
        }
        if (colAcc) {
            float c[4]{1.0f, 1.0f, 1.0f, 1.0f};
            cgltf_accessor_read_float(colAcc, i, c, 4);
            dst.colors[baseVertex + i] = {c[0], c[1], c[2], c[3]};
        }
        if (hasSkin) {
            cgltf_uint j[4]{0, 0, 0, 0};
            cgltf_accessor_read_uint(jointsAcc, i, j, 4);
            float w[4]{1.0f, 0.0f, 0.0f, 0.0f};
            cgltf_accessor_read_float(weightsAcc, i, w, 4);
            dst.skinBoneIndices[baseVertex + i] = {
                static_cast<u16>(j[0]), static_cast<u16>(j[1]), static_cast<u16>(j[2]),
                static_cast<u16>(j[3])};
            dst.skinBoneWeights[baseVertex + i] = {w[0], w[1], w[2], w[3]};
        }
    }

    // Morph targets
    if (prim.targets_count > 0) {
        if (dst.morphTargets.size() < prim.targets_count) {
            dst.morphTargets.resize(prim.targets_count);
        }
        for (cgltf_size t = 0; t < prim.targets_count; ++t) {
            auto& mt = dst.morphTargets[t];
            if (mt.name.empty()) {
                mt.name = "morph_" + std::to_string(t);
            }
            const cgltf_accessor* dPos = nullptr;
            const cgltf_accessor* dNorm = nullptr;
            for (cgltf_size a = 0; a < prim.targets[t].attributes_count; ++a) {
                if (prim.targets[t].attributes[a].type == cgltf_attribute_type_position) {
                    dPos = prim.targets[t].attributes[a].data;
                } else if (prim.targets[t].attributes[a].type == cgltf_attribute_type_normal) {
                    dNorm = prim.targets[t].attributes[a].data;
                }
            }
            if (dPos) {
                for (std::size_t i = 0; i < vCount && i < dPos->count; ++i) {
                    float dp[3]{};
                    cgltf_accessor_read_float(dPos, i, dp, 3);
                    float dn[3]{};
                    if (dNorm && i < dNorm->count) {
                        cgltf_accessor_read_float(dNorm, i, dn, 3);
                    }
                    if (dp[0] != 0.0f || dp[1] != 0.0f || dp[2] != 0.0f || dn[0] != 0.0f ||
                        dn[1] != 0.0f || dn[2] != 0.0f) {
                        mt.deltas.push_back({baseVertex + static_cast<u32>(i),
                                             {dp[0], dp[1], dp[2]},
                                             {dn[0], dn[1], dn[2]}});
                    }
                }
            }
        }
    }

    // Indices
    const u32 firstIdx = static_cast<u32>(dst.indices.size());
    if (prim.indices && prim.indices->count > 0) {
        dst.indices.reserve(dst.indices.size() + prim.indices->count);
        for (cgltf_size i = 0; i < prim.indices->count; ++i) {
            dst.indices.push_back(baseVertex +
                                  static_cast<u32>(cgltf_accessor_read_index(prim.indices, i)));
        }
    } else {
        dst.indices.reserve(dst.indices.size() + vCount);
        for (std::size_t i = 0; i < vCount; ++i) {
            dst.indices.push_back(baseVertex + static_cast<u32>(i));
        }
    }
    const u32 idxCount = static_cast<u32>(dst.indices.size()) - firstIdx;
    if (idxCount >= 3u) {
        RawSubmesh sm{};
        sm.materialIndex = findMaterialIndex(data, prim.material);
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
            appendPrimitiveToRawMesh(data, node.mesh->primitives[p], nullptr, entry.mesh);
            if (options.mergeMeshes) {
                appendPrimitiveToRawMesh(data, node.mesh->primitives[p], xformPtr,
                                         result.mergedMesh);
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
                appendPrimitiveToRawMesh(data, mesh.primitives[p], nullptr, entry.mesh);
                if (options.mergeMeshes) {
                    appendPrimitiveToRawMesh(data, mesh.primitives[p], nullptr, result.mergedMesh);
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
