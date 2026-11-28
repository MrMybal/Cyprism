#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/io/GltfImporter.h"
#include "cyprisme/runtime/Reader.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] GltfRegression.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testProceduralGlbImportAndCook() {
    const auto glb = cyprisme::testutil::makeProceduralGlb();
    auto importRes = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(importRes.hasValue());
    if (!importRes.hasValue()) {
        return;
    }
    const auto& imported = importRes.value();

    CYPRISME_CHECK(imported.meshes.size() == 1u);
    CYPRISME_CHECK(imported.meshes[0].name == "root_node");
    // Verify double-precision world transform preserved
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 0) - 10.0) < 1e-9);
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 1) - 20.0) < 1e-9);
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 2) - 30.0) < 1e-9);

    // Verify material SurfaceFlags mapping (OPAQUE vs MASK+doubleSided)
    CYPRISME_CHECK(imported.mergedMesh.materials.size() == 2u);
    const auto& m0 = imported.mergedMesh.materials[0];
    const auto& m1 = imported.mergedMesh.materials[1];
    CYPRISME_CHECK(cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::Opaque));
    CYPRISME_CHECK(cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::BlocksCollision));
    CYPRISME_CHECK(!cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::AlphaTested));
    CYPRISME_CHECK(!cyprisme::hasFlag(m0.flags, cyprisme::SurfaceFlags::DoubleSided));

    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::AlphaTested));
    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::DoubleSided));
    CYPRISME_CHECK(cyprisme::hasFlag(m1.flags, cyprisme::SurfaceFlags::BlocksVisibility));
    CYPRISME_CHECK(std::fabs(m1.alphaCutoff - 0.35f) < 1e-4f);

    // Verify mergedMesh applied node translation (10, 20, 30)
    auto cookRes = cyprisme::cookMesh(imported.mergedMesh);
    CYPRISME_CHECK(cookRes.hasValue());
    const auto& asset = cookRes.value().asset;
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.x - 10.0f) < 1e-3f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.y - 20.0f) < 1e-3f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.min.z - 30.0f) < 1e-3f);
    CYPRISME_CHECK(asset.submeshes.size() == 2u);
    CYPRISME_CHECK(asset.totalResidentTriangles() == 4u);

    auto binRes = cyprisme::writeCyprismeToMemory(asset);
    CYPRISME_CHECK(binRes.hasValue());
    auto reloadRes = cyprisme::readCyprismeFromMemory(binRes.value());
    CYPRISME_CHECK(reloadRes.hasValue());
    CYPRISME_CHECK(reloadRes.value().materials.size() == 2u);
    CYPRISME_CHECK(cyprisme::hasFlag(reloadRes.value().materials[1].flags,
                                     cyprisme::SurfaceFlags::AlphaTested));
}

// --- In-memory GLB builder for small node-transform / validation cases -------------------------

using cyprisme::u16;
using cyprisme::u32;
using cyprisme::u8;

std::vector<u8> packGlb(std::string json, const std::vector<u8>& bin) {
    while ((json.size() % 4u) != 0u) json.push_back(' ');
    const u32 totalLen = static_cast<u32>(12u + 8u + json.size() + 8u + bin.size());
    std::vector<u8> glb;
    glb.reserve(totalLen);
    const auto pushU32 = [&](u32 v) {
        for (u32 s = 0; s < 32u; s += 8u) glb.push_back(static_cast<u8>((v >> s) & 0xFFu));
    };
    pushU32(0x46546C67u); // "glTF"
    pushU32(2u);
    pushU32(totalLen);
    pushU32(static_cast<u32>(json.size()));
    pushU32(0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());
    pushU32(static_cast<u32>(bin.size()));
    pushU32(0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

struct TriangleGlbParams {
    /// JSON fragments for the "nodes" array body and the scene's root node list.
    std::string nodes = R"({"mesh":0})";
    std::string sceneRoots = "0";
    std::string skins;              // optional "skins" array body
    u32 positionAccessorCount = 3u; // > 3 makes the accessor overflow its buffer view
    /// Morph target POSITION as a sparse accessor (no buffer view): vertex 2 moves by (0,0,1).
    bool sparseMorph = false;
    u16 indices[3] = {0u, 1u, 2u};
};

/// One CCW triangle in the plane x + y = 1 (face normal (1,1,0)/sqrt2), tangent along edge 0->1,
/// and one morph target moving vertex 0 by (1,0,0).
std::vector<u8> makeTriangleGlb(const TriangleGlbParams& prm) {
    const float positions[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f};
    const float r = 0.70710678f;
    const float normals[9] = {r, r, 0.0f, r, r, 0.0f, r, r, 0.0f};
    const float tangents[12] = {-r, r, 0.0f, 1.0f, -r, r, 0.0f, 1.0f, -r, r, 0.0f, 1.0f};
    const float morphDp[9] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    std::vector<u8> bin;
    const auto append = [&](const void* ptr, std::size_t sz) {
        while ((bin.size() % 4u) != 0u) bin.push_back(0u);
        const std::size_t off = bin.size();
        bin.resize(off + sz);
        std::memcpy(bin.data() + off, ptr, sz);
        return off;
    };
    const std::size_t posOff = append(positions, sizeof(positions));
    const std::size_t nrmOff = append(normals, sizeof(normals));
    const std::size_t tanOff = append(tangents, sizeof(tangents));
    const std::size_t dpOff = append(morphDp, sizeof(morphDp));
    const std::size_t idxOff = append(prm.indices, sizeof(prm.indices));
    const u16 sparseIdx[1] = {2u};
    const float sparseVal[3] = {0.0f, 0.0f, 1.0f};
    const std::size_t spIdxOff = append(sparseIdx, sizeof(sparseIdx));
    const std::size_t spValOff = append(sparseVal, sizeof(sparseVal));
    while ((bin.size() % 4u) != 0u) bin.push_back(0u);

    const auto view = [](std::size_t off, std::size_t len) {
        return "{\"buffer\":0,\"byteOffset\":" + std::to_string(off) +
               ",\"byteLength\":" + std::to_string(len) + "}";
    };
    std::string json = "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[" +
                       prm.sceneRoots + "]}],\"nodes\":[" + prm.nodes + "],";
    if (!prm.skins.empty()) {
        json += "\"skins\":[" + prm.skins + "],";
    }
    json += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,"
            "\"TANGENT\":2},\"targets\":[{\"POSITION\":3}],\"indices\":4}]}],"
            "\"buffers\":[{\"byteLength\":" +
            std::to_string(bin.size()) + "}],\"bufferViews\":[" +
            view(posOff, sizeof(positions)) + "," + view(nrmOff, sizeof(normals)) + "," +
            view(tanOff, sizeof(tangents)) + "," + view(dpOff, sizeof(morphDp)) + "," +
            view(idxOff, sizeof(prm.indices)) + "," + view(spIdxOff, sizeof(sparseIdx)) + "," +
            view(spValOff, sizeof(sparseVal)) +
            "],\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":" +
            std::to_string(prm.positionAccessorCount) +
            ",\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,1]},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}," +
            std::string(prm.sparseMorph
                            ? "{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
                              "\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":5,"
                              "\"componentType\":5123},\"values\":{\"bufferView\":6}}},"
                            : "{\"bufferView\":3,\"componentType\":5126,\"count\":3,"
                              "\"type\":\"VEC3\"},") +
            "{\"bufferView\":4,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}]}";
    return packGlb(std::move(json), bin);
}

bool nearF(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

bool nearVec(const cyprisme::Vec3& v, float x, float y, float z, float eps = 1e-4f) {
    return nearF(v.x, x, eps) && nearF(v.y, y, eps) && nearF(v.z, z, eps);
}

cyprisme::Vec3 faceNormal(const cyprisme::RawMesh& m, std::size_t tri) {
    const cyprisme::Vec3 a = m.positions[m.indices[tri * 3u + 0u]];
    const cyprisme::Vec3 b = m.positions[m.indices[tri * 3u + 1u]];
    const cyprisme::Vec3 c = m.positions[m.indices[tri * 3u + 2u]];
    const cyprisme::Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z};
    const cyprisme::Vec3 e2{c.x - a.x, c.y - a.y, c.z - a.z};
    return cyprisme::normalizeSafe(
        {e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x});
}

/// Parent translates, child scales non-uniformly: world = T(5,-3,2) * S(2,3,4).
void testNestedTranslatedScaledNode() {
    TriangleGlbParams prm{};
    prm.nodes = R"({"name":"parent","translation":[5,-3,2],"children":[1]},)"
                R"({"name":"child","scale":[2,3,4],"mesh":0})";
    const auto glb = makeTriangleGlb(prm);
    auto res = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(res.hasValue());
    if (!res.hasValue()) {
        return;
    }
    const auto& imported = res.value();
    CYPRISME_CHECK(imported.meshes.size() == 1u);
    const auto& mm = imported.mergedMesh;
    CYPRISME_CHECK(mm.positions.size() == 3u && mm.indices.size() == 3u);
    if (imported.meshes.size() != 1u || mm.positions.size() != 3u || mm.indices.size() != 3u) {
        return;
    }
    // p' = T + S * p
    CYPRISME_CHECK(nearVec(mm.positions[0], 7.0f, -3.0f, 2.0f));
    CYPRISME_CHECK(nearVec(mm.positions[1], 5.0f, 0.0f, 2.0f));
    CYPRISME_CHECK(nearVec(mm.positions[2], 7.0f, -3.0f, 6.0f));
    // The per-node copy stays in mesh-local space; its world transform carries the hierarchy.
    CYPRISME_CHECK(nearVec(imported.meshes[0].mesh.positions[0], 1.0f, 0.0f, 0.0f));
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(0, 0) - 2.0) < 1e-9);
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(3, 0) - 5.0) < 1e-9);

    cyprisme::Vec3 mn = mm.positions[0];
    cyprisme::Vec3 mx = mm.positions[0];
    for (const auto& p : mm.positions) {
        mn = {std::fmin(mn.x, p.x), std::fmin(mn.y, p.y), std::fmin(mn.z, p.z)};
        mx = {std::fmax(mx.x, p.x), std::fmax(mx.y, p.y), std::fmax(mx.z, p.z)};
    }
    CYPRISME_CHECK(nearVec(mn, 5.0f, -3.0f, 2.0f));
    CYPRISME_CHECK(nearVec(mx, 7.0f, 0.0f, 6.0f));

    // Normals use the inverse-transpose: they stay perpendicular to the scaled surface.
    const cyprisme::Vec3 fn = faceNormal(mm, 0);
    CYPRISME_CHECK(nearVec(fn, 0.83205029f, 0.55470020f, 0.0f));
    CYPRISME_CHECK(cyprisme::dot(fn, mm.normals[0]) > 0.9999f);
    // Tangents use the linear part: in the surface plane, unit length, w kept.
    CYPRISME_CHECK(mm.tangents.size() == 3u);
    if (mm.tangents.size() == 3u) {
        const cyprisme::Vec4 t = mm.tangents[0];
        CYPRISME_CHECK(nearF(t.x * fn.x + t.y * fn.y + t.z * fn.z, 0.0f));
        CYPRISME_CHECK(nearF(t.x * t.x + t.y * t.y + t.z * t.z, 1.0f));
        CYPRISME_CHECK(nearF(t.x, -0.55470020f) && nearF(t.y, 0.83205029f));
        CYPRISME_CHECK(t.w == 1.0f);
    }
    // Morph position delta: linear part only (scale), no translation.
    CYPRISME_CHECK(mm.morphTargets.size() == 1u);
    if (mm.morphTargets.size() == 1u) {
        CYPRISME_CHECK(mm.morphTargets[0].deltas.size() == 1u);
        if (mm.morphTargets[0].deltas.size() == 1u) {
            CYPRISME_CHECK(mm.morphTargets[0].deltas[0].vertexIndex == 0u);
            CYPRISME_CHECK(nearVec(mm.morphTargets[0].deltas[0].positionDelta, 2.0f, 0.0f, 0.0f));
        }
    }

    auto cookRes = cyprisme::cookMesh(mm);
    CYPRISME_CHECK(cookRes.hasValue());
    if (cookRes.hasValue()) {
        const auto& aabb = cookRes.value().asset.localAabb;
        CYPRISME_CHECK(nearVec(aabb.min, 5.0f, -3.0f, 2.0f, 1e-3f));
        CYPRISME_CHECK(nearVec(aabb.max, 7.0f, 0.0f, 6.0f, 1e-3f));
    }
}

/// Mirror (det < 0): winding must be reversed so the geometric face normal still agrees with the
/// transformed vertex normal, and tangent handedness flips.
void testNegativeScaleNodeFlipsWinding() {
    TriangleGlbParams prm{};
    prm.nodes = R"({"name":"mirror","scale":[-1,1,1],"mesh":0})";
    const auto glb = makeTriangleGlb(prm);
    auto res = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(res.hasValue());
    if (!res.hasValue()) {
        return;
    }
    const auto& mm = res.value().mergedMesh;
    CYPRISME_CHECK(mm.indices.size() == 3u && mm.normals.size() == 3u && mm.tangents.size() == 3u);
    if (mm.indices.size() != 3u || mm.normals.size() != 3u || mm.tangents.size() != 3u) {
        return;
    }
    CYPRISME_CHECK(nearVec(mm.positions[0], -1.0f, 0.0f, 0.0f));
    const float r = 0.70710678f;
    CYPRISME_CHECK(nearVec(mm.normals[0], -r, r, 0.0f));
    const cyprisme::Vec3 fn = faceNormal(mm, 0);
    CYPRISME_CHECK(cyprisme::dot(fn, mm.normals[0]) > 0.9999f);
    CYPRISME_CHECK(mm.indices[0] == 0u && mm.indices[1] == 2u && mm.indices[2] == 1u);
    CYPRISME_CHECK(mm.tangents[0].w == -1.0f);
    // The per-node local copy is untouched (original winding).
    const auto& local = res.value().meshes[0].mesh;
    CYPRISME_CHECK(local.indices.size() == 3u && local.indices[1] == 1u);
}

/// glTF ignores the node transform of skinned meshes: the merged copy must stay in bind space.
void testSkinnedNodeTransformIgnored() {
    TriangleGlbParams prm{};
    prm.nodes = R"({"name":"skinned","translation":[100,0,0],"scale":[3,3,3],"mesh":0,"skin":0},)"
                R"({"name":"joint"})";
    prm.sceneRoots = "0,1";
    prm.skins = R"({"joints":[1]})";
    const auto glb = makeTriangleGlb(prm);
    auto res = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(res.hasValue());
    if (!res.hasValue()) {
        return;
    }
    const auto& mm = res.value().mergedMesh;
    CYPRISME_CHECK(mm.positions.size() == 3u && nearVec(mm.positions[0], 1.0f, 0.0f, 0.0f));
}

/// Sparse morph target (no buffer view, one substituted element): the delta must survive decoding
/// (per-element cgltf reads silently return nothing for sparse accessors) and be transformed.
void testSparseMorphTarget() {
    TriangleGlbParams prm{};
    prm.nodes = R"({"name":"scaled","scale":[2,3,4],"mesh":0})";
    prm.sparseMorph = true;
    auto res = cyprisme::importGltfFromMemory(makeTriangleGlb(prm));
    CYPRISME_CHECK(res.hasValue());
    if (!res.hasValue()) {
        return;
    }
    const auto& local = res.value().meshes[0].mesh;
    CYPRISME_CHECK(local.morphTargets.size() == 1u && local.morphTargets[0].deltas.size() == 1u);
    if (local.morphTargets.size() == 1u && local.morphTargets[0].deltas.size() == 1u) {
        CYPRISME_CHECK(local.morphTargets[0].deltas[0].vertexIndex == 2u);
        CYPRISME_CHECK(nearVec(local.morphTargets[0].deltas[0].positionDelta, 0.0f, 0.0f, 1.0f));
    }
    const auto& mm = res.value().mergedMesh;
    CYPRISME_CHECK(mm.morphTargets.size() == 1u && mm.morphTargets[0].deltas.size() == 1u);
    if (mm.morphTargets.size() == 1u && mm.morphTargets[0].deltas.size() == 1u) {
        CYPRISME_CHECK(mm.morphTargets[0].deltas[0].vertexIndex == 2u);
        CYPRISME_CHECK(nearVec(mm.morphTargets[0].deltas[0].positionDelta, 0.0f, 0.0f, 4.0f));
    }
}

void testMalformedFilesAreRejected() {
    {
        // POSITION accessor claims 1000 elements over a 36-byte buffer view.
        TriangleGlbParams prm{};
        prm.positionAccessorCount = 1000u;
        auto res = cyprisme::importGltfFromMemory(makeTriangleGlb(prm));
        CYPRISME_CHECK(!res.hasValue());
        CYPRISME_CHECK(res.code() == cyprisme::StatusCode::CorruptData);
    }
    {
        // Index 7 with only 3 vertices.
        TriangleGlbParams prm{};
        prm.indices[2] = 7u;
        auto res = cyprisme::importGltfFromMemory(makeTriangleGlb(prm));
        CYPRISME_CHECK(!res.hasValue());
        CYPRISME_CHECK(res.code() == cyprisme::StatusCode::CorruptData);
    }
}

} // namespace

int main() {
    testProceduralGlbImportAndCook();
    testNestedTranslatedScaledNode();
    testNegativeScaleNodeFlipsWinding();
    testSkinnedNodeTransformIgnored();
    testSparseMorphTarget();
    testMalformedFilesAreRejected();

    if (gFailures != 0) {
        std::fprintf(stderr, "GltfRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("GltfRegression PASSED\n");
    return 0;
}
