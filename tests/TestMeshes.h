#pragma once

#include "cyprisme/cook/MeshCleaner.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace cyprisme::testutil {

inline constexpr float kPi = 3.14159265358979323846f;

/// Generates a closed UV sphere with positions, normals, and UVs.
inline RawMesh makeUvSphere(u32 rings, u32 sectors, float radius = 1.0f) {
    RawMesh mesh{};
    mesh.materials.push_back(MaterialSlot{"sphere_mat", SurfaceFlags::DefaultOpaque, 0.5f, 0u});

    for (u32 r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float phi = v * kPi;
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);
        for (u32 s = 0; s <= sectors; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(sectors);
            const float theta = u * 2.0f * kPi;
            const Vec3 n{std::cos(theta) * sinPhi, cosPhi, std::sin(theta) * sinPhi};
            mesh.positions.push_back(n * radius);
            mesh.normals.push_back(n);
            mesh.uv0.push_back({u, v});
        }
    }

    const u32 stride = sectors + 1u;
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < sectors; ++s) {
            const u32 a = r * stride + s;
            const u32 b = (r + 1u) * stride + s;
            const u32 c = (r + 1u) * stride + (s + 1u);
            const u32 d = r * stride + (s + 1u);
            if (r > 0) {
                mesh.indices.push_back(a);
                mesh.indices.push_back(b);
                mesh.indices.push_back(d);
            }
            if (r + 1u < rings) {
                mesh.indices.push_back(b);
                mesh.indices.push_back(c);
                mesh.indices.push_back(d);
            }
        }
    }
    mesh.submeshes.push_back(RawSubmesh{0u, 0u, static_cast<u32>(mesh.indices.size())});
    return mesh;
}

/// Generates a closed watertight torus (great for DAG zero-crack & topological tests).
inline RawMesh makeTorus(u32 majorSegments, u32 minorSegments, float majorRadius = 2.0f,
                         float minorRadius = 0.6f) {
    RawMesh mesh{};
    mesh.materials.push_back(MaterialSlot{"torus_mat", SurfaceFlags::DefaultOpaque, 0.5f, 0u});

    for (u32 i = 0; i < majorSegments; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(majorSegments);
        const float theta = u * 2.0f * kPi;
        const float cosT = std::cos(theta);
        const float sinT = std::sin(theta);
        for (u32 j = 0; j < minorSegments; ++j) {
            const float v = static_cast<float>(j) / static_cast<float>(minorSegments);
            const float phi = v * 2.0f * kPi;
            const float cosP = std::cos(phi);
            const float sinP = std::sin(phi);
            const float r = majorRadius + minorRadius * cosP;
            const Vec3 pos{r * cosT, minorRadius * sinP, r * sinT};
            const Vec3 n = normalizeSafe({cosP * cosT, sinP, cosP * sinT});
            mesh.positions.push_back(pos);
            mesh.normals.push_back(n);
            mesh.uv0.push_back({u, v});
        }
    }

    for (u32 i = 0; i < majorSegments; ++i) {
        const u32 nextI = (i + 1u) % majorSegments;
        for (u32 j = 0; j < minorSegments; ++j) {
            const u32 nextJ = (j + 1u) % minorSegments;
            const u32 v00 = i * minorSegments + j;
            const u32 v10 = nextI * minorSegments + j;
            const u32 v11 = nextI * minorSegments + nextJ;
            const u32 v01 = i * minorSegments + nextJ;
            mesh.indices.push_back(v00);
            mesh.indices.push_back(v10);
            mesh.indices.push_back(v11);
            mesh.indices.push_back(v00);
            mesh.indices.push_back(v11);
            mesh.indices.push_back(v01);
        }
    }
    mesh.submeshes.push_back(RawSubmesh{0u, 0u, static_cast<u32>(mesh.indices.size())});
    return mesh;
}

/// Generates a subdivided heightfield grid with UVs.
inline RawMesh makeGrid(u32 cellsX, u32 cellsZ, float width = 10.0f, float depth = 10.0f) {
    RawMesh mesh{};
    mesh.materials.push_back(MaterialSlot{"grid_mat", SurfaceFlags::DefaultOpaque, 0.5f, 0u});

    const u32 vx = cellsX + 1u;
    const u32 vz = cellsZ + 1u;
    for (u32 z = 0; z < vz; ++z) {
        const float tz = static_cast<float>(z) / static_cast<float>(cellsZ);
        for (u32 x = 0; x < vx; ++x) {
            const float tx = static_cast<float>(x) / static_cast<float>(cellsX);
            const float px = (tx - 0.5f) * width;
            const float pz = (tz - 0.5f) * depth;
            const float py = 0.4f * std::sin(px * 0.8f) * std::cos(pz * 0.8f);
            mesh.positions.push_back({px, py, pz});
            mesh.uv0.push_back({tx, tz});
        }
    }
    for (u32 z = 0; z < cellsZ; ++z) {
        for (u32 x = 0; x < cellsX; ++x) {
            const u32 i00 = z * vx + x;
            const u32 i10 = z * vx + (x + 1u);
            const u32 i01 = (z + 1u) * vx + x;
            const u32 i11 = (z + 1u) * vx + (x + 1u);
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i10);
        }
    }
    mesh.submeshes.push_back(RawSubmesh{0u, 0u, static_cast<u32>(mesh.indices.size())});
    return mesh;
}

/// Generates a valid in-memory GLB 2.0 binary containing 2 primitives (1 opaque, 1 alpha-masked double-sided).
inline std::vector<u8> makeProceduralGlb() {
    // 8 vertices (2 quads = 4 triangles)
    const float positions[8 * 3] = {
        // Quad 0 (opaque)
        0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f,
        // Quad 1 (alpha-masked double-sided fence)
        0.0f, 0.0f, 2.0f, 1.0f, 0.0f, 2.0f, 1.0f, 1.0f, 2.0f, 0.0f, 1.0f, 2.0f,
    };
    const float uvs[8 * 2] = {
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
    };
    const u16 idx0[6] = {0, 1, 2, 0, 2, 3};
    const u16 idx1[6] = {4, 5, 6, 4, 6, 7};

    std::vector<u8> bin;
    const auto appendBin = [&](const void* ptr, std::size_t sz) -> std::size_t {
        while ((bin.size() % 4u) != 0u) bin.push_back(0u);
        const std::size_t off = bin.size();
        const auto* b = static_cast<const u8*>(ptr);
        bin.insert(bin.end(), b, b + sz);
        return off;
    };

    const std::size_t posOff = appendBin(positions, sizeof(positions));
    const std::size_t uvOff = appendBin(uvs, sizeof(uvs));
    const std::size_t i0Off = appendBin(idx0, sizeof(idx0));
    const std::size_t i1Off = appendBin(idx1, sizeof(idx1));
    while ((bin.size() % 4u) != 0u) bin.push_back(0u);

    std::string json =
        "{"
        "\"asset\":{\"version\":\"2.0\"},"
        "\"scene\":0,"
        "\"scenes\":[{\"nodes\":[0]}],"
        "\"nodes\":[{\"name\":\"root_node\",\"translation\":[10.0,20.0,30.0],\"mesh\":0}],"
        "\"materials\":["
        "{\"name\":\"wall_opaque\",\"alphaMode\":\"OPAQUE\",\"doubleSided\":false},"
        "{\"name\":\"fence_masked\",\"alphaMode\":\"MASK\",\"alphaCutoff\":0.35,\"doubleSided\":true}"
        "],"
        "\"meshes\":[{\"name\":\"test_mesh\",\"primitives\":["
        "{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},\"indices\":2,\"material\":0},"
        "{\"attributes\":{\"POSITION\":0,\"TEXCOORD_0\":1},\"indices\":3,\"material\":1}"
        "]}],"
        "\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],"
        "\"bufferViews\":["
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(posOff) + ",\"byteLength\":" + std::to_string(sizeof(positions)) + "},"
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(uvOff) + ",\"byteLength\":" + std::to_string(sizeof(uvs)) + "},"
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(i0Off) + ",\"byteLength\":" + std::to_string(sizeof(idx0)) + "},"
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(i1Off) + ",\"byteLength\":" + std::to_string(sizeof(idx1)) + "}"
        "],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":8,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,2]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":8,\"type\":\"VEC2\"},"
        "{\"bufferView\":2,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"},"
        "{\"bufferView\":3,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}"
        "]"
        "}";
    while ((json.size() % 4u) != 0u) json.push_back(' ');

    const u32 totalLen = static_cast<u32>(12u + 8u + json.size() + 8u + bin.size());
    std::vector<u8> glb;
    glb.reserve(totalLen);
    const auto pushU32 = [&](u32 v) {
        glb.push_back(static_cast<u8>(v & 0xFFu));
        glb.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
        glb.push_back(static_cast<u8>((v >> 16u) & 0xFFu));
        glb.push_back(static_cast<u8>((v >> 24u) & 0xFFu));
    };

    pushU32(0x46546C67u); // "glTF"
    pushU32(2u);          // version
    pushU32(totalLen);
    pushU32(static_cast<u32>(json.size()));
    pushU32(0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());
    pushU32(static_cast<u32>(bin.size()));
    pushU32(0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

} // namespace cyprisme::testutil
