// The CRT deprecation switch must be seen before the first CRT header, so it comes first.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "detail/Trace.h"
#include "detail/ThirdPartyWarnings.h"

CYPRISME_THIRD_PARTY_BEGIN
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
CYPRISME_THIRD_PARTY_END

#include "cyprisme/io/GltfImporter.h"
#include "cook/VertexFrames.h"
#include "detail/Directions.h"
#include "detail/FileHead.h"
#include "detail/FilePath.h"
#include <cyskalyr/CySkalyr.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cyprisme {
namespace sk = cyskalyr;

namespace {

using detail::kMinDirectionLength;

struct CgltfDeleter {
    void operator()(cgltf_data* data) const noexcept {
        if (data) {
            cgltf_free(data);
        }
    }
};

using CgltfPtr = std::unique_ptr<cgltf_data, CgltfDeleter>;

/// Reads the glTF file and the buffers beside it for cgltf, whose own reader gives the name to fopen: on
/// Windows, that is a name in the code page of the machine, and a folder with an accent is not found.
/// `size`: the bytes wanted, 0 for the whole file. Allocated as cgltf does: its own release frees it.
cgltf_result readUtf8File(const cgltf_memory_options* memory, const cgltf_file_options*, const char* path,
                          cgltf_size* size, void** data) {
    std::ifstream file(detail::utf8Path(path), std::ios::binary | std::ios::ate);
    if (!file) {
        return cgltf_result_file_not_found;
    }
    const auto end = file.tellg();
    const cgltf_size wanted = size != nullptr ? *size : 0u;
    if (end < 0 || static_cast<u64>(end) < wanted) {
        return cgltf_result_io_error; // also when the buffer says more bytes than its file has
    }
    const cgltf_size count = wanted != 0u ? wanted : static_cast<cgltf_size>(end);
    void* bytes = memory->alloc_func ? memory->alloc_func(memory->user_data, count)
                                     : cgltf_default_alloc(memory->user_data, count);
    if (bytes == nullptr) {
        return cgltf_result_out_of_memory;
    }
    if (!detail::readFileRange(file, 0u, {static_cast<u8*>(bytes), count})) {
        memory->free_func ? memory->free_func(memory->user_data, bytes)
                          : cgltf_default_free(memory->user_data, bytes);
        return cgltf_result_io_error;
    }
    if (size != nullptr) {
        *size = count;
    }
    *data = bytes;
    return cgltf_result_success;
}

/// The local matrix of a node: its matrix, or T * R * S with the rotation normalised (a rotation
/// no longer than 1e-12 is the identity).
[[nodiscard]] sk::DMat4 localMatrix(const cgltf_node* node) noexcept {
    if (node->has_matrix) {
        const cgltf_float* e = node->matrix;
        return {{e[0], e[1], e[2], e[3]}, {e[4], e[5], e[6], e[7]}, {e[8], e[9], e[10], e[11]},
                {e[12], e[13], e[14], e[15]}};
    }
    const auto component = [](bool has, const cgltf_float* v, int i, double fallback) noexcept {
        return has ? static_cast<double>(v[i]) : fallback;
    };
    const sk::DVec3 t{component(node->has_translation, node->translation, 0, 0.0),
                      component(node->has_translation, node->translation, 1, 0.0),
                      component(node->has_translation, node->translation, 2, 0.0)};
    const sk::DVec3 s{component(node->has_scale, node->scale, 0, 1.0),
                      component(node->has_scale, node->scale, 1, 1.0),
                      component(node->has_scale, node->scale, 2, 1.0)};
    const sk::DQuat q{component(node->has_rotation, node->rotation, 0, 0.0),
                      component(node->has_rotation, node->rotation, 1, 0.0),
                      component(node->has_rotation, node->rotation, 2, 0.0),
                      component(node->has_rotation, node->rotation, 3, 1.0)};
    return sk::DMat4::fromTRS(t, sk::normalizeOr(q, sk::DQuat::identity(), 1.0e-12), s);
}

[[nodiscard]] sk::DMat4 worldMatrix(const cgltf_node* node) noexcept {
    const sk::DMat4 local = localMatrix(node);
    return node->parent ? worldMatrix(node->parent) * local : local;
}

/// Everything needed to bake a transform into vertex data, derived once per node so the
/// per-vertex loops only do multiply-adds (no matrix inversion, no branches on the matrix).
struct BakedTransform {
    sk::DMat4 world{};             ///< Positions (affine, double precision).
    sk::DMat3 linear{};            ///< Upper 3x3: tangents, position deltas.
    sk::DMat3 normal{sk::DVec3{}, sk::DVec3{}, sk::DVec3{}}; ///< Inverse-transpose (zero if singular).
    double normalDeltaScale = 1.0; ///< cbrt(|det|): keeps normal deltas unit-consistent.
    bool flipWinding = false;      ///< det < 0: mirror transform, triangles must be re-wound.
};

[[nodiscard]] BakedTransform makeBakedTransform(const sk::DMat4& world) noexcept {
    BakedTransform bt{};
    bt.world = world;
    bt.linear = sk::DMat3{world.c0.xyz(), world.c1.xyz(), world.c2.xyz()};
    const double det = sk::determinant(bt.linear);
    if (sk::isFinite(det) && sk::abs(det) > 1e-300) {
        bt.normal = sk::transpose(sk::inverse(bt.linear));
        bt.flipWinding = det < 0.0;
        bt.normalDeltaScale = sk::cbrt(sk::abs(det));
    }
    return bt;
}

/// glTF's frame (right-handed, +Y up, +Z forward, metres) to Cyngine's (left-handed, +X forward,
/// +Y right, +Z up, centimetres), as a matrix: its columns are the glTF axes converted by
/// kGltfFrame. A mirror (determinant -100^3), so baking it re-winds triangles and flips tangent.w
/// exactly as a mirroring node transform does. Every vertex goes through it once, at import.
[[nodiscard]] sk::DMat4 cyngineFromGltf() noexcept {
    const auto axis = [](double x, double y, double z) noexcept {
        return sk::DVec4{sk::pointFromFrame(sk::kGltfFrame, sk::DVec3{x, y, z}), 0.0};
    };
    return {axis(1.0, 0.0, 0.0), axis(0.0, 1.0, 0.0), axis(0.0, 0.0, 1.0), {0.0, 0.0, 0.0, 1.0}};
}

/// m * v computed in double precision, rounded to float.
[[nodiscard]] inline cyskalyr::Vec3 mul3x3(const sk::DMat3& m, float x, float y, float z) noexcept {
    const sk::DVec3 r = m * sk::DVec3{x, y, z};
    return {static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.z)};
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
    std::vector<cgltf_uint> jointsMore; // the bones 5 to 8, 4 per vertex; empty when none weighs
    std::vector<float> weightsMore;
    bool hasSkin = false;
    u32 verticesOfMoreBones = 0;       // GltfImportResult
    float largestWeightLeftOut = 0.0f; // GltfImportResult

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

/// The attribute of `prim` of that type and set (JOINTS_1: joints, 1); null: none.
[[nodiscard]] const cgltf_accessor* attributeOf(const cgltf_primitive& prim, cgltf_attribute_type type, int set) noexcept {
    for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
        if (prim.attributes[a].type == type && prim.attributes[a].index == set) {
            return prim.attributes[a].data;
        }
    }
    return nullptr;
}

/// The sets of bones after the first (JOINTS_1 and WEIGHTS_1...) brought into it. A vertex
/// keeps its 8 largest weights (the last 4 in jointsMore and weightsMore), scaled to the sum of all of them; one whose later sets weigh nothing
/// keeps its first set as it is. False when an accessor cannot be decoded.
[[nodiscard]] bool keepStrongestBones(const cgltf_primitive& prim, DecodedPrimitive& d, std::vector<float>& scratch) {
    static constexpr float kNothing[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    struct Bone {
        cgltf_uint joint;
        float weight;
    };
    std::vector<std::vector<float>> joints;
    std::vector<std::vector<float>> weights;
    for (int set = 1;; ++set) {
        const cgltf_accessor* j = attributeOf(prim, cgltf_attribute_type_joints, set);
        const cgltf_accessor* w = attributeOf(prim, cgltf_attribute_type_weights, set);
        if (j == nullptr || w == nullptr) {
            break;
        }
        if (!readFloatElements(j, d.vCount, 4u, kNothing, joints.emplace_back(), scratch) ||
            !readFloatElements(w, d.vCount, 4u, kNothing, weights.emplace_back(), scratch)) {
            return false;
        }
    }
    std::vector<Bone> bones;
    for (std::size_t v = 0; v < d.vCount && !joints.empty(); ++v) {
        bones.clear();
        for (std::size_t k = v * 4u; k < v * 4u + 4u; ++k) {
            bones.push_back({d.joints[k], d.weights[k]});
        }
        bool more = false;
        for (std::size_t set = 0; set < joints.size(); ++set) {
            for (std::size_t k = v * 4u; k < v * 4u + 4u; ++k) {
                if (weights[set][k] > 0.0f) { // false for NaN too
                    bones.push_back({joints[set][k] > 0.0f ? static_cast<cgltf_uint>(joints[set][k]) : 0u, weights[set][k]});
                    more = true;
                }
            }
        }
        if (!more) {
            continue;
        }
        // The heaviest first, those of the same weight in the order of the file.
        std::stable_sort(bones.begin(), bones.end(), [](const Bone& a, const Bone& b) {
            return (a.weight > 0.0f ? a.weight : 0.0f) > (b.weight > 0.0f ? b.weight : 0.0f);
        });
        float all = 0.0f;
        float kept = 0.0f;
        for (std::size_t i = 0; i < bones.size(); ++i) {
            const float weight = bones[i].weight > 0.0f ? bones[i].weight : 0.0f;
            all += weight;
            kept += i < 8u ? weight : 0.0f;
        }
        for (std::size_t i = 0; i < 4u; ++i) {
            const bool weighs = bones[i].weight > 0.0f;
            d.joints[v * 4u + i] = weighs ? bones[i].joint : 0u;
            d.weights[v * 4u + i] = weighs ? bones[i].weight * (all / kept) : 0.0f;
        }
        if (bones.size() > 4u && bones[4].weight > 0.0f) {
            d.jointsMore.resize(d.vCount * 4u, 0u);
            d.weightsMore.resize(d.vCount * 4u, 0.0f);
            for (std::size_t i = 4u; i < bones.size() && i < 8u && bones[i].weight > 0.0f; ++i) {
                d.jointsMore[v * 4u + i - 4u] = bones[i].joint;
                d.weightsMore[v * 4u + i - 4u] = bones[i].weight * (all / kept);
            }
        }
        if (bones.size() > 8u && bones[8].weight > 0.0f) {
            ++d.verticesOfMoreBones;
            d.largestWeightLeftOut = std::max(d.largestWeightLeftOut, 1.0f - kept / all);
        }
    }
    return true;
}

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
    if (!normAcc) {
        tanAcc = nullptr; // glTF 2.0 (3.7.2.1): without normals, the tangents are ignored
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
            ok = keepStrongestBones(prim, d, scratch);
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

/// Appends `d` to `dst` with `xf` baked in (the change to Cyngine's frame, preceded by the node
/// world transform when it applies): positions by the affine matrix, normals by the
/// inverse-transpose, tangents by the linear part (w flipped for mirror transforms so the
/// bitangent keeps following the UV v axis), morph deltas by the linear part only, and triangle
/// winding is reversed when the transform mirrors (det < 0). `xf` is never null here.
/// `bones`: the bone of each joint of its skin, or null when they are the same.
/// `rigidBone`: the only bone of the part (its own skin is not used), or kInvalidId.
/// Normals and tangents that only some parts have are completed at the end, from `parts`
/// (`cookdetail::completePartFrames`).
void appendDecodedPrimitive(const DecodedPrimitive& d, const BakedTransform* xf, RawMesh& dst,
                            std::vector<cookdetail::MeshPart>& parts,
                            const std::vector<u32>* bones = nullptr, u32 rigidBone = kInvalidId) {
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
    const bool isRigid = rigidBone != kInvalidId;
    const bool hasSkin = d.hasSkin && !isRigid;

    // Backfill optional streams if prior primitives didn't have them
    auto ensureStream = [&](auto& vec, const auto& defaultVal, bool present) {
        if (present || !vec.empty()) {
            vec.resize(baseVertex + vCount, defaultVal);
        }
    };

    dst.positions.resize(baseVertex + vCount);
    ensureStream(dst.normals, cyskalyr::Vec3::up(), hasNorm);
    ensureStream(dst.tangents, cyskalyr::Vec4{1.0f, 0.0f, 0.0f, 1.0f}, hasTan);
    ensureStream(dst.uv0, cyskalyr::Vec2{0.0f, 0.0f}, hasUv0);
    ensureStream(dst.uv1, cyskalyr::Vec2{0.0f, 0.0f}, hasUv1);
    ensureStream(dst.colors, cyskalyr::Vec4{1.0f, 1.0f, 1.0f, 1.0f}, hasCol);
    ensureStream(dst.skinBoneIndices,
                 std::array<u16, 4>{isRigid ? static_cast<u16>(rigidBone) : u16{0}, 0, 0, 0}, hasSkin || isRigid);
    ensureStream(dst.skinBoneWeights, std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f}, hasSkin || isRigid);
    const bool hasMoreBones = hasSkin && !d.jointsMore.empty();
    ensureStream(dst.skinBoneIndicesMore, std::array<u16, 4>{0, 0, 0, 0}, hasMoreBones);
    ensureStream(dst.skinBoneWeightsMore, std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}, hasMoreBones);

    for (std::size_t i = 0; i < vCount; ++i) {
        const float* p = d.positions.data() + i * 3u;
        cyskalyr::Vec3 pos{p[0], p[1], p[2]};
        if (xf) {
            const sk::DVec3 tp = sk::transformPoint(xf->world, sk::DVec3(pos));
            pos = {static_cast<float>(tp.x), static_cast<float>(tp.y), static_cast<float>(tp.z)};
        }
        dst.positions[baseVertex + i] = pos;

        if (hasNorm) {
            const float* n = d.normals.data() + i * 3u;
            cyskalyr::Vec3 nv{n[0], n[1], n[2]};
            if (xf) {
                nv = mul3x3(xf->normal, n[0], n[1], n[2]);
            }
            dst.normals[baseVertex + i] = cyskalyr::normalizeOr(nv, cyskalyr::Vec3::up(), kMinDirectionLength);
        }
        if (hasTan) {
            const float* t = d.tangents.data() + i * 4u;
            cyskalyr::Vec3 tv{t[0], t[1], t[2]};
            float w = t[3] < 0.0f ? -1.0f : 1.0f;
            if (xf) {
                tv = cyskalyr::normalizeOr(mul3x3(xf->linear, t[0], t[1], t[2]), sk::Vec3{1.0f, 0.0f, 0.0f}, kMinDirectionLength);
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
        if (hasSkin) {
            const cgltf_uint* j = d.joints.data() + i * 4u;
            const float* w = d.weights.data() + i * 4u;
            for (std::size_t k = 0; k < 4u; ++k) {
                dst.skinBoneIndices[baseVertex + i][k] = static_cast<u16>(bones ? (*bones)[j[k]] : j[k]);
            }
            dst.skinBoneWeights[baseVertex + i] = {w[0], w[1], w[2], w[3]};
            for (std::size_t k = 0; hasMoreBones && k < 4u; ++k) {
                const cgltf_uint joint = d.jointsMore[i * 4u + k];
                dst.skinBoneIndicesMore[baseVertex + i][k] = static_cast<u16>(bones ? (*bones)[joint] : joint);
                dst.skinBoneWeightsMore[baseVertex + i][k] = d.weightsMore[i * 4u + k];
            }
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
                cyskalyr::Vec3 tdp{dp[0], dp[1], dp[2]};
                cyskalyr::Vec3 tdn{dn[0], dn[1], dn[2]};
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
                            const cyskalyr::Vec3 base = dst.normals[baseVertex + i];
                            const cyskalyr::Vec3 morphed = cyskalyr::normalizeOr(
                                mul3x3(xf->normal, n[0] + dn[0], n[1] + dn[1], n[2] + dn[2]), base, kMinDirectionLength);
                            tdn = {morphed.x - base.x, morphed.y - base.y, morphed.z - base.z};
                        } else {
                            const float s = static_cast<float>(xf->normalDeltaScale);
                            const cyskalyr::Vec3 v = mul3x3(xf->normal, dn[0], dn[1], dn[2]);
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
    parts.push_back({baseVertex, static_cast<u32>(vCount), firstIdx, idxCount, hasNorm, hasTan});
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
        // Bone matrices map glTF space to glTF space: conjugated by the change of frame.
        if (j < ibmCount) {
            const float* e = ibm.data() + j * 16u; // glTF matrices are stored by columns
            const cyskalyr::Mat4 ibmGltf{{e[0], e[1], e[2], e[3]}, {e[4], e[5], e[6], e[7]},
                                         {e[8], e[9], e[10], e[11]}, {e[12], e[13], e[14], e[15]}};
            bone.inverseBindMatrix = sk::matrixFromFrame(sk::kGltfFrame, ibmGltf);
        }
        bone.bindLocalMatrix = sk::Mat4(sk::matrixFromFrame(sk::kGltfFrame, localMatrix(joint)));
        outBones[j] = std::move(bone);
    }
}

/// Every joint number is one of the `count` of the skin. A number without a weight may be anything in
/// practice: it becomes 0.
[[nodiscard]] bool checkJoints(DecodedPrimitive& d, std::size_t count) noexcept {
    for (std::size_t i = 0; i < d.joints.size(); ++i) {
        if (d.joints[i] >= count) {
            if (d.weights[i] != 0.0f) {
                return false;
            }
            d.joints[i] = 0u;
        }
    }
    for (const cgltf_uint joint : d.jointsMore) { // 0 where nothing weighs
        if (joint >= count) {
            return false;
        }
    }
    return true;
}

/// The skeleton of the merged mesh: the bones of every skin, and how a part without a skin is bound to it.
class MergedSkeleton {
public:
    std::vector<SkeletonBone> bones;

    /// Adds the bones of `skin` that are not there yet: a bone is a joint and its inverse bind matrix
    /// (two skins may bind the same joint in two ways). The first skin keeps its numbers.
    void addSkin(const cgltf_skin* skin, const std::vector<SkeletonBone>& skinBones) {
        if (skinBones.empty() || skins_.contains(skin)) {
            return;
        }
        std::vector<u32>& map = skins_[skin];
        const std::size_t firstNew = bones.size();
        for (std::size_t j = 0; j < skinBones.size(); ++j) {
            const cgltf_node* joint = skin->joints[j];
            std::size_t b = 0;
            while (b < firstNew && !(joints_[b] == joint && bones[b].inverseBindMatrix == skinBones[j].inverseBindMatrix)) {
                ++b;
            }
            if (b == firstNew) {
                b = bones.size();
                bones.push_back(skinBones[j]);
                bones.back().parentIndex = -1;
                joints_.push_back(joint);
            }
            map.push_back(static_cast<u32>(b));
        }
        // Parents: in this skin first; a bone whose parent was not in its own skin may have it here.
        for (std::size_t j = 0; j < skinBones.size(); ++j) {
            if (const i32 parent = skinBones[j].parentIndex; parent >= 0 && bones[map[j]].parentIndex < 0) {
                bones[map[j]].parentIndex = static_cast<i32>(map[static_cast<std::size_t>(parent)]);
            }
        }
        for (std::size_t b = 0; b < bones.size(); ++b) {
            if (bones[b].parentIndex < 0 && joints_[b]->parent) {
                const auto it = std::find(joints_.begin(), joints_.end(), joints_[b]->parent);
                if (it != joints_.end()) {
                    bones[b].parentIndex = static_cast<i32>(it - joints_.begin());
                }
            }
        }
    }

    /// The bone of each joint of `skin`. Null: the same numbers.
    [[nodiscard]] const std::vector<u32>* bonesOf(const cgltf_skin* skin) const {
        const auto it = skins_.find(skin);
        return it != skins_.end() ? &it->second : nullptr;
    }

    struct RigidBinding {
        u32 bone = kInvalidId;
        sk::DMat4 world{}; ///< Places the part in bind space (Cyngine's frame).
    };
    /// A part that is not skinned, in an animated mesh: it follows the joint above its node (a sword in
    /// a hand), or a bone that never moves, added to the skeleton. `world`: of the node, in Cyngine's frame.
    [[nodiscard]] RigidBinding bindRigid(const cgltf_node& node, const sk::DMat4& world) {
        for (const cgltf_node* n = &node; n != nullptr; n = n->parent) {
            const auto it = std::find(joints_.begin(), joints_.end(), n);
            if (it == joints_.end()) {
                continue;
            }
            // The bone moves bind space by (joint now) * inverseBind: cancel both for the pose of the file.
            const auto bone = static_cast<std::size_t>(it - joints_.begin());
            const auto fromBind = sk::tryInverse(sk::DMat4(bones[bone].inverseBindMatrix));
            const auto fromJoint = sk::tryInverse(sk::matrixFromFrame(sk::kGltfFrame, worldMatrix(n)));
            if (fromBind && fromJoint) {
                return {static_cast<u32>(bone), fromBind.value() * fromJoint.value() * world};
            }
            break;
        }
        return {fixedBone(), world};
    }
    [[nodiscard]] u32 fixedBone() {
        if (fixedBone_ == kInvalidId) {
            fixedBone_ = static_cast<u32>(bones.size());
            SkeletonBone bone{};
            bone.name = "cyprisme_static";
            bones.push_back(std::move(bone));
        }
        return fixedBone_;
    }

private:
    std::vector<const cgltf_node*> joints_; ///< Of each bone, but the fixed one.
    std::unordered_map<const cgltf_skin*, std::vector<u32>> skins_;
    u32 fixedBone_ = kInvalidId;
};

[[nodiscard]] Result<GltfImportResult> convertCgltfData(const cgltf_data* data,
                                                        const GltfImportOptions& options) {
    GltfImportResult result{};
    const auto materials = extractMaterials(data);
    result.mergedMesh.materials = materials;
    // The one conversion of glTF data to Cyngine's frame and unit.
    const sk::DMat4 fromGltf = cyngineFromGltf();
    const BakedTransform toCyngine = makeBakedTransform(fromGltf);

    // The whole skeleton first: the parts that are not skinned are bound to it.
    MergedSkeleton skeleton;
    for (cgltf_size n = 0; n < data->nodes_count; ++n) {
        if (const cgltf_node& node = data->nodes[n]; node.mesh && node.skin && !options.eachMeshOnce) {
            std::vector<SkeletonBone> bones;
            extractSkin(node.skin, bones);
            skeleton.addSkin(node.skin, bones);
        }
    }
    const bool isAnimated = !skeleton.bones.empty();
    if (skeleton.bones.size() > 0xFFFFu) { // one more may be needed; vertices hold 16-bit numbers
        return Result<GltfImportResult>::error(StatusCode::OutOfBounds,
                                               "The skins of the glTF file have more than 65535 bones");
    }

    std::vector<cookdetail::MeshPart> mergedParts;
    std::vector<cookdetail::MeshPart> parts;
    bool foundMeshNode = false;
    for (cgltf_size n = 0; n < data->nodes_count; ++n) {
        const cgltf_node& node = data->nodes[n];
        if (!node.mesh || options.eachMeshOnce) {
            continue;
        }
        foundMeshNode = true;
        parts.clear();
        const sk::DMat4 worldXform = worldMatrix(&node);
        // glTF 2.0 (3.7.3.3): the transform of a node that instantiates a skinned mesh is ignored;
        // only the joint hierarchy places the vertices. Keep skinned meshes in bind space.
        const BakedTransform baked = makeBakedTransform(fromGltf * worldXform);
        const BakedTransform* xformPtr = // of the merged mesh
            (options.applyNodeTransforms && node.skin == nullptr) ? &baked : &toCyngine;

        GltfImportedMesh entry{};
        entry.name = node.name ? std::string(node.name)
                               : (node.mesh->name ? std::string(node.mesh->name)
                                                  : ("mesh_" + std::to_string(n)));
        entry.worldTransform = sk::matrixFromFrame(sk::kGltfFrame, worldXform);
        entry.mesh.materials = materials;
        if (node.skin) {
            extractSkin(node.skin, entry.mesh.skeleton);
        }
        MergedSkeleton::RigidBinding rigid{};
        BakedTransform rigidXform{};
        if (isAnimated && node.skin == nullptr && options.applyNodeTransforms) {
            rigid = skeleton.bindRigid(node, entry.worldTransform);
            rigidXform = makeBakedTransform(rigid.world * fromGltf);
            xformPtr = &rigidXform;
        }

        for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
            // Decode accessors once; derive both the local and the merged (transformed) copy.
            DecodedPrimitive decoded = decodePrimitive(data, node.mesh->primitives[p]);
            if (decoded.error) {
                return Result<GltfImportResult>::error(StatusCode::CorruptData, decoded.error);
            }
            if (node.skin && !checkJoints(decoded, node.skin->joints_count)) {
                return Result<GltfImportResult>::error(StatusCode::CorruptData,
                                                       "glTF vertex bound to a joint its skin does not have");
            }
            result.verticesOfMoreBones += decoded.verticesOfMoreBones;
            result.largestWeightLeftOut = std::max(result.largestWeightLeftOut, decoded.largestWeightLeftOut);
            appendDecodedPrimitive(decoded, &toCyngine, entry.mesh, parts);
            if (options.mergeMeshes) {
                u32 bone = rigid.bone;
                if (isAnimated && bone == kInvalidId && (node.skin == nullptr || !decoded.hasSkin)) {
                    bone = skeleton.fixedBone();
                }
                appendDecodedPrimitive(decoded, xformPtr, result.mergedMesh, mergedParts,
                                       skeleton.bonesOf(node.skin), bone);
            }
        }
        cookdetail::completePartFrames(entry.mesh, parts, options.normalCreaseAngleRadians);
        result.meshes.push_back(std::move(entry));
    }

    // Each mesh once; also for the glTF files whose meshes no node places
    if (!foundMeshNode) {
        for (cgltf_size m = 0; m < data->meshes_count; ++m) {
            const cgltf_mesh& mesh = data->meshes[m];
            GltfImportedMesh entry{};
            entry.name = mesh.name ? std::string(mesh.name) : ("mesh_" + std::to_string(m));
            entry.mesh.materials = materials;
            parts.clear();
            for (cgltf_size p = 0; p < mesh.primitives_count; ++p) {
                const DecodedPrimitive decoded = decodePrimitive(data, mesh.primitives[p]);
                if (decoded.error) {
                    return Result<GltfImportResult>::error(StatusCode::CorruptData,
                                                           decoded.error);
                }
                appendDecodedPrimitive(decoded, &toCyngine, entry.mesh, parts);
                if (options.mergeMeshes) {
                    appendDecodedPrimitive(decoded, &toCyngine, result.mergedMesh, mergedParts);
                }
            }
            cookdetail::completePartFrames(entry.mesh, parts, options.normalCreaseAngleRadians);
            result.meshes.push_back(std::move(entry));
        }
    }
    cookdetail::completePartFrames(result.mergedMesh, mergedParts, options.normalCreaseAngleRadians);
    result.mergedMesh.skeleton = std::move(skeleton.bones);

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
    CYI_SCOPE("Cyprisme.Gltf.ImportFile");
    cgltf_options copt{};
    copt.file.read = &readUtf8File;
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
    CYI_SCOPE("Cyprisme.Gltf.ImportMemory");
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
