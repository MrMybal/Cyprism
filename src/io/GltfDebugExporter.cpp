// The CRT deprecation switch must be seen before the first CRT header, so it comes first.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "detail/Trace.h"
#include "detail/FilePath.h"
#include "detail/ThirdPartyWarnings.h"

CYPRISME_THIRD_PARTY_BEGIN
#define CGLTF_WRITE_IMPLEMENTATION
#include "cgltf_write.h"
CYPRISME_THIRD_PARTY_END

#include "cyprisme/io/GltfDebugExporter.h"
#include <cyskalyr/CySkalyr.h>

#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace cyprisme {
namespace {

void hashDebugColor(u32 id, float& r, float& g, float& b) noexcept {
    const u32 h = (id * 2654435761u) ^ (id >> 13u);
    r = 0.25f + 0.70f * static_cast<float>(h & 0xFFu) / 255.0f;
    g = 0.25f + 0.70f * static_cast<float>((h >> 8u) & 0xFFu) / 255.0f;
    b = 0.25f + 0.70f * static_cast<float>((h >> 16u) & 0xFFu) / 255.0f;
}

/// Cyngine's frame to glTF's, the one conversion of the exporter: positions by kGltfFrame (cm to
/// m); the frames have opposite handedness, so each triangle is written with two corners swapped.
[[nodiscard]] cyskalyr::Vec3 toGltf(const cyskalyr::Vec3& p) noexcept {
    return cyskalyr::pointToFrame(cyskalyr::kGltfFrame, p);
}

void pushTriangleToGltf(std::vector<u32>& dst, u32 a, u32 b, u32 c) {
    dst.push_back(a);
    dst.push_back(c);
    dst.push_back(b);
}

void pushU32Le(std::vector<u8>& dst, u32 v) {
    dst.push_back(static_cast<u8>(v & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 16u) & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 24u) & 0xFFu));
}

} // namespace

Result<std::vector<u8>> exportDebugGlbToMemory(const CyprismeAsset& asset,
                                               const DebugGlbExportOptions& options) {
    CYI_SCOPE("Cyprisme.Gltf.ExportDebug");
    std::vector<cyskalyr::Vec3> positions;
    std::vector<cyskalyr::Vec4> colors;
    std::vector<u32> indices;
    cyskalyr::Aabb bounds = cyskalyr::Aabb{};

    auto appendProxy = [&](const ProxyMeshData& proxy, const cyskalyr::Vec4& col) {
        if (proxy.empty()) {
            return;
        }
        const u32 base = static_cast<u32>(positions.size());
        for (const auto& p : proxy.positions) {
            const cyskalyr::Vec3 g = toGltf(p);
            positions.push_back(g);
            colors.push_back(col);
            bounds.expand(g);
        }
        for (std::size_t i = 0; i + 2u < proxy.indices.size(); i += 3u) {
            pushTriangleToGltf(indices, base + proxy.indices[i], base + proxy.indices[i + 1u],
                               base + proxy.indices[i + 2u]);
        }
    };

    if (options.mode == DebugColorMode::CollisionProxy) {
        appendProxy(asset.collisionProxy, {0.2f, 0.85f, 0.35f, 1.0f});
    } else if (options.mode == DebugColorMode::VisibilityProxy) {
        appendProxy(asset.visibilityProxy, {0.2f, 0.55f, 0.95f, 1.0f});
    } else {
        // Level of each meshlet, per page: a page can hold several. Without a DAG everything is LOD 0.
        const bool filtered = options.filterLodLevel != kInvalidId;
        const u32 wantedLod = std::min(options.filterLodLevel, asset.maxLodLevel);
        std::vector<const MeshletPageData*> lookup;
        buildResidentPageLookup(asset, lookup);
        struct MeshletLod {
            u32 lod = 0;
            bool wanted = true;
        };
        std::vector<std::vector<MeshletLod>> lods(asset.dagNodes.empty() ? 0u : lookup.size());
        for (const auto& node : asset.dagNodes) {
            if (node.pageIndex >= lookup.size() || lookup[node.pageIndex] == nullptr ||
                node.childOffset >= lookup[node.pageIndex]->meshlets.size()) {
                continue;
            }
            auto& pageLods = lods[node.pageIndex];
            pageLods.resize(lookup[node.pageIndex]->meshlets.size());
            pageLods[node.childOffset] = {node.lodLevel, !filtered || isNodeAtLod(node, wantedLod)};
        }

        u32 globalMeshletId = 0;
        for (const auto& page : asset.pages) {
            const auto* pageLods =
                page.pageIndex < lods.size() && !lods[page.pageIndex].empty() ? &lods[page.pageIndex] : nullptr;
            for (std::size_t mi = 0; mi < page.meshlets.size(); ++mi) {
                const auto& m = page.meshlets[mi];
                const MeshletLod lod = pageLods != nullptr ? (*pageLods)[mi] : MeshletLod{};
                if (!lod.wanted) {
                    ++globalMeshletId;
                    continue;
                }
                const u32 colorKey = (options.mode == DebugColorMode::LodLevel) ? lod.lod : globalMeshletId;
                float r = 1.0f, g = 1.0f, b = 1.0f;
                hashDebugColor(colorKey + 1u, r, g, b);
                const u32 base = static_cast<u32>(positions.size());
                for (u32 v = 0; v < m.vertexCount; ++v) {
                    const u32 pv = page.meshletVertices[m.vertexOffset + v];
                    const cyskalyr::Vec3 p = toGltf(asset.decodePosition(page, pv));
                    positions.push_back(p);
                    colors.push_back({r, g, b, 1.0f});
                    bounds.expand(p);
                }
                const u8* tri = page.meshletTriangles.data() + m.triangleOffset;
                for (u32 t = 0; t < m.triangleCount; ++t) {
                    pushTriangleToGltf(indices, base + tri[t * 3u], base + tri[t * 3u + 1u],
                                       base + tri[t * 3u + 2u]);
                }
                ++globalMeshletId;
            }
        }
    }

    if (positions.empty() || indices.empty()) {
        return Result<std::vector<u8>>::error(StatusCode::EmptyInput,
                                              "No geometry available for debug GLB export");
    }

    // Build contiguous binary chunk (4-byte aligned segments)
    std::vector<u8> bin;
    const auto appendAligned = [&](const void* data, std::size_t sizeBytes) -> std::size_t {
        while ((bin.size() % 4u) != 0u) {
            bin.push_back(0u);
        }
        const std::size_t off = bin.size();
        const auto* ptr = static_cast<const u8*>(data);
        bin.insert(bin.end(), ptr, ptr + sizeBytes);
        return off;
    };

    const std::size_t posBytes = positions.size() * sizeof(cyskalyr::Vec3);
    const std::size_t colBytes = colors.size() * sizeof(cyskalyr::Vec4);
    const std::size_t idxBytes = indices.size() * sizeof(u32);

    const std::size_t posOff = appendAligned(positions.data(), posBytes);
    const std::size_t colOff = appendAligned(colors.data(), colBytes);
    const std::size_t idxOff = appendAligned(indices.data(), idxBytes);
    while ((bin.size() % 4u) != 0u) {
        bin.push_back(0u);
    }

    // Describe scene in cgltf_data and emit spec-compliant JSON via cgltf_write
    cgltf_buffer buffer{};
    buffer.size = bin.size();

    cgltf_buffer_view views[3]{};
    views[0].buffer = &buffer;
    views[0].offset = posOff;
    views[0].size = posBytes;
    views[0].type = cgltf_buffer_view_type_vertices;

    views[1].buffer = &buffer;
    views[1].offset = colOff;
    views[1].size = colBytes;
    views[1].type = cgltf_buffer_view_type_vertices;

    views[2].buffer = &buffer;
    views[2].offset = idxOff;
    views[2].size = idxBytes;
    views[2].type = cgltf_buffer_view_type_indices;

    cgltf_accessor accessors[3]{};
    accessors[0].component_type = cgltf_component_type_r_32f;
    accessors[0].type = cgltf_type_vec3;
    accessors[0].count = positions.size();
    accessors[0].buffer_view = &views[0];
    accessors[0].has_min = 1;
    accessors[0].has_max = 1;
    accessors[0].min[0] = bounds.lower.x;
    accessors[0].min[1] = bounds.lower.y;
    accessors[0].min[2] = bounds.lower.z;
    accessors[0].max[0] = bounds.upper.x;
    accessors[0].max[1] = bounds.upper.y;
    accessors[0].max[2] = bounds.upper.z;

    accessors[1].component_type = cgltf_component_type_r_32f;
    accessors[1].type = cgltf_type_vec4;
    accessors[1].count = colors.size();
    accessors[1].buffer_view = &views[1];

    accessors[2].component_type = cgltf_component_type_r_32u;
    accessors[2].type = cgltf_type_scalar;
    accessors[2].count = indices.size();
    accessors[2].buffer_view = &views[2];

    char attrPosName[] = "POSITION";
    char attrColName[] = "COLOR_0";
    cgltf_attribute attrs[2]{};
    attrs[0].name = attrPosName;
    attrs[0].type = cgltf_attribute_type_position;
    attrs[0].index = 0;
    attrs[0].data = &accessors[0];

    attrs[1].name = attrColName;
    attrs[1].type = cgltf_attribute_type_color;
    attrs[1].index = 0;
    attrs[1].data = &accessors[1];

    cgltf_primitive prim{};
    prim.type = cgltf_primitive_type_triangles;
    prim.indices = &accessors[2];
    prim.attributes = attrs;
    prim.attributes_count = 2;

    char meshName[] = "cyprisme_debug";
    cgltf_mesh mesh{};
    mesh.name = meshName;
    mesh.primitives = &prim;
    mesh.primitives_count = 1;

    char nodeName[] = "cyprisme_debug_root";
    cgltf_node node{};
    node.name = nodeName;
    node.mesh = &mesh;

    cgltf_node* sceneNodes[1] = {&node};
    cgltf_scene scene{};
    scene.nodes = sceneNodes;
    scene.nodes_count = 1;

    char generator[] = "Cyprisme";
    char version[] = "2.0";

    cgltf_data data{};
    data.asset.generator = generator;
    data.asset.version = version;
    data.buffers = &buffer;
    data.buffers_count = 1;
    data.buffer_views = views;
    data.buffer_views_count = 3;
    data.accessors = accessors;
    data.accessors_count = 3;
    data.meshes = &mesh;
    data.meshes_count = 1;
    data.nodes = &node;
    data.nodes_count = 1;
    data.scenes = &scene;
    data.scenes_count = 1;
    data.scene = &scene;

    cgltf_options copt{};
    copt.type = cgltf_file_type_glb;

    const cgltf_size jsonNeeded = cgltf_write(&copt, nullptr, 0, &data);
    if (jsonNeeded <= 1) {
        return Result<std::vector<u8>>::error(StatusCode::InternalError,
                                              "cgltf_write failed to compute JSON size");
    }

    std::string json(jsonNeeded, '\0');
    const cgltf_size written = cgltf_write(&copt, json.data(), json.size(), &data);
    if (written == 0) {
        return Result<std::vector<u8>>::error(StatusCode::InternalError, "cgltf_write failed");
    }
    // Strip null terminator and space-pad JSON chunk to 4-byte boundary per GLB 2.0 spec
    while (!json.empty() && json.back() == '\0') {
        json.pop_back();
    }
    while ((json.size() % 4u) != 0u) {
        json.push_back(' ');
    }

    const u32 totalSize = static_cast<u32>(12u + 8u + json.size() + 8u + bin.size());
    std::vector<u8> glb;
    glb.reserve(totalSize);

    // GLB header
    pushU32Le(glb, 0x46546C67u); // "glTF"
    pushU32Le(glb, 2u);          // version 2
    pushU32Le(glb, totalSize);

    // JSON chunk
    pushU32Le(glb, static_cast<u32>(json.size()));
    pushU32Le(glb, 0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());

    // BIN chunk
    pushU32Le(glb, static_cast<u32>(bin.size()));
    pushU32Le(glb, 0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());

    return glb;
}

Status exportDebugGlbToFile(const CyprismeAsset& asset, std::string_view filePath,
                            const DebugGlbExportOptions& options) {
    CYI_SCOPE("Cyprisme.Gltf.ExportDebugFile");
    auto res = exportDebugGlbToMemory(asset, options);
    if (!res) {
        return res.status();
    }
    std::ofstream file(detail::utf8Path(filePath), std::ios::binary | std::ios::trunc); // UTF-8 name: see utf8Path()
    if (!file) {
        return Status::error(StatusCode::IoError, "Failed to open output .glb file");
    }
    const auto& bytes = res.value();
    if (!bytes.empty() && !file.write(reinterpret_cast<const char*>(bytes.data()),
                                      static_cast<std::streamsize>(bytes.size()))) {
        return Status::error(StatusCode::IoError, "Failed to write .glb file");
    }
    return Status::ok();
}

} // namespace cyprisme
