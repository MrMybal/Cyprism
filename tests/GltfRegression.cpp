#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/io/GltfDebugExporter.h"
#include "cyprisme/io/GltfImporter.h"
#include "cyprisme/runtime/Reader.h"

#include <cyskalyr/conventions/CoordinateSystems.h>
#include <cyskalyr/linear/Mat4.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

// The importer converts glTF data to Cyngine's frame once (kGltfFrame: metres to centimetres,
// +Y up to +Z up, right- to left-handed). Expectations below are written in glTF terms and
// converted the same way.
cyskalyr::Vec3 gltfPoint(float x, float y, float z) {
    const cyskalyr::Vec3 p = cyskalyr::pointFromFrame(cyskalyr::kGltfFrame, cyskalyr::Vec3{x, y, z});
    return {p.x, p.y, p.z};
}

cyskalyr::Vec3 gltfDirection(float x, float y, float z) {
    const cyskalyr::Vec3 d = cyskalyr::directionFromFrame(cyskalyr::kGltfFrame, cyskalyr::Vec3{x, y, z});
    return {d.x, d.y, d.z};
}

/// The box of two glTF corners in Cyngine's frame: an axis changes sign, so corners are re-sorted.
void gltfBox(const cyskalyr::Vec3& lo, const cyskalyr::Vec3& hi, cyskalyr::Vec3& outMin,
             cyskalyr::Vec3& outMax) {
    const cyskalyr::Vec3 a = gltfPoint(lo.x, lo.y, lo.z);
    const cyskalyr::Vec3 b = gltfPoint(hi.x, hi.y, hi.z);
    outMin = {std::fmin(a.x, b.x), std::fmin(a.y, b.y), std::fmin(a.z, b.z)};
    outMax = {std::fmax(a.x, b.x), std::fmax(a.y, b.y), std::fmax(a.z, b.z)};
}

/// A glTF node matrix as the importer reports it: conjugated by the change of frame.
bool sameAsGltfMatrix(const cyskalyr::DMat4& m, const cyskalyr::DMat4& gltf) {
    const cyskalyr::DMat4 e = cyskalyr::matrixFromFrame(cyskalyr::kGltfFrame, gltf);
    const double expected[16] = {e.c0.x, e.c0.y, e.c0.z, e.c0.w, e.c1.x, e.c1.y, e.c1.z, e.c1.w,
                                 e.c2.x, e.c2.y, e.c2.z, e.c2.w, e.c3.x, e.c3.y, e.c3.z, e.c3.w};
    const double actual[16] = {m.c0.x, m.c0.y, m.c0.z, m.c0.w, m.c1.x, m.c1.y, m.c1.z, m.c1.w,
                               m.c2.x, m.c2.y, m.c2.z, m.c2.w, m.c3.x, m.c3.y, m.c3.z, m.c3.w};
    for (int i = 0; i < 16; ++i) {
        if (!(std::fabs(actual[i] - expected[i]) < 1e-9)) {
            return false;
        }
    }
    return true;
}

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
    // Verify double-precision world transform preserved: glTF translation (10, 20, 30) m.
    CYPRISME_CHECK(sameAsGltfMatrix(imported.meshes[0].worldTransform,
                                    cyskalyr::DMat4::fromTranslation({10.0, 20.0, 30.0})));
    CYPRISME_CHECK(std::fabs(imported.meshes[0].worldTransform.at(0, 3) - 3000.0) < 1e-9);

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

    // Verify mergedMesh applied node translation (10, 20, 30): glTF box (10..11, 20..21, 30..32) m.
    auto cookRes = cyprisme::cookMesh(imported.mergedMesh);
    CYPRISME_CHECK(cookRes.hasValue());
    const auto& asset = cookRes.value().asset;
    cyskalyr::Vec3 boxMin{}, boxMax{};
    gltfBox({10.0f, 20.0f, 30.0f}, {11.0f, 21.0f, 32.0f}, boxMin, boxMax);
    CYPRISME_CHECK(std::fabs(asset.localAabb.lower.x - boxMin.x) < 0.1f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.lower.y - boxMin.y) < 0.1f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.lower.z - boxMin.z) < 0.1f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.upper.x - boxMax.x) < 0.1f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.upper.y - boxMax.y) < 0.1f);
    CYPRISME_CHECK(std::fabs(asset.localAabb.upper.z - boxMax.z) < 0.1f);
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

bool nearVec(const cyskalyr::Vec3& v, float x, float y, float z, float eps = 1e-4f) {
    return nearF(v.x, x, eps) && nearF(v.y, y, eps) && nearF(v.z, z, eps);
}

bool nearVec(const cyskalyr::Vec3& v, const cyskalyr::Vec3& e, float eps = 1e-4f) {
    return nearVec(v, e.x, e.y, e.z, eps);
}

/// A position or a length vector given in glTF metres (tolerance 1e-4 m = 1e-2 cm).
bool nearGltfPoint(const cyskalyr::Vec3& v, float x, float y, float z, float epsMetres = 1e-4f) {
    return nearVec(v, gltfPoint(x, y, z), epsMetres * 100.0f);
}

/// A unit direction given in glTF axes.
bool nearGltfDirection(const cyskalyr::Vec3& v, float x, float y, float z, float eps = 1e-4f) {
    return nearVec(v, gltfDirection(x, y, z), eps);
}

cyskalyr::Vec3 faceNormal(const cyprisme::RawMesh& m, std::size_t tri) {
    const cyskalyr::Vec3 a = m.positions[m.indices[tri * 3u + 0u]];
    const cyskalyr::Vec3 b = m.positions[m.indices[tri * 3u + 1u]];
    const cyskalyr::Vec3 c = m.positions[m.indices[tri * 3u + 2u]];
    const cyskalyr::Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z};
    const cyskalyr::Vec3 e2{c.x - a.x, c.y - a.y, c.z - a.z};
    return cyskalyr::normalizeOr({e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x}, cyskalyr::Vec3::up(), 1.0e-10f);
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
    // p' = T + S * p (glTF), then converted to Cyngine's frame.
    CYPRISME_CHECK(nearGltfPoint(mm.positions[0], 7.0f, -3.0f, 2.0f));
    CYPRISME_CHECK(nearGltfPoint(mm.positions[1], 5.0f, 0.0f, 2.0f));
    CYPRISME_CHECK(nearGltfPoint(mm.positions[2], 7.0f, -3.0f, 6.0f));
    // The per-node copy stays in mesh-local space; its world transform carries the hierarchy.
    CYPRISME_CHECK(nearGltfPoint(imported.meshes[0].mesh.positions[0], 1.0f, 0.0f, 0.0f));
    CYPRISME_CHECK(sameAsGltfMatrix(imported.meshes[0].worldTransform,
                                    cyskalyr::DMat4::fromTranslation({5.0, -3.0, 2.0}) *
                                        cyskalyr::DMat4::fromScale({2.0, 3.0, 4.0})));

    cyskalyr::Vec3 mn = mm.positions[0];
    cyskalyr::Vec3 mx = mm.positions[0];
    for (const auto& p : mm.positions) {
        mn = {std::fmin(mn.x, p.x), std::fmin(mn.y, p.y), std::fmin(mn.z, p.z)};
        mx = {std::fmax(mx.x, p.x), std::fmax(mx.y, p.y), std::fmax(mx.z, p.z)};
    }
    cyskalyr::Vec3 expectMin{}, expectMax{};
    gltfBox({5.0f, -3.0f, 2.0f}, {7.0f, 0.0f, 6.0f}, expectMin, expectMax);
    CYPRISME_CHECK(nearVec(mn, expectMin, 1e-2f));
    CYPRISME_CHECK(nearVec(mx, expectMax, 1e-2f));

    // Normals use the inverse-transpose: they stay perpendicular to the scaled surface. The
    // triangle is re-wound with the change of handedness, so the face normal still points out.
    const cyskalyr::Vec3 fn = faceNormal(mm, 0);
    CYPRISME_CHECK(nearGltfDirection(fn, 0.83205029f, 0.55470020f, 0.0f));
    CYPRISME_CHECK(cyskalyr::dot(fn, mm.normals[0]) > 0.9999f);
    // Tangents use the linear part: in the surface plane, unit length; w flips with the change of
    // handedness so that the bitangent keeps following the UV v axis.
    CYPRISME_CHECK(mm.tangents.size() == 3u);
    if (mm.tangents.size() == 3u) {
        const cyskalyr::Vec4 t = mm.tangents[0];
        CYPRISME_CHECK(nearF(t.x * fn.x + t.y * fn.y + t.z * fn.z, 0.0f));
        CYPRISME_CHECK(nearF(t.x * t.x + t.y * t.y + t.z * t.z, 1.0f));
        CYPRISME_CHECK(nearGltfDirection({t.x, t.y, t.z}, -0.55470020f, 0.83205029f, 0.0f));
        CYPRISME_CHECK(t.w == -1.0f);
    }
    // Morph position delta: linear part only (scale), no translation.
    CYPRISME_CHECK(mm.morphTargets.size() == 1u);
    if (mm.morphTargets.size() == 1u) {
        CYPRISME_CHECK(mm.morphTargets[0].deltas.size() == 1u);
        if (mm.morphTargets[0].deltas.size() == 1u) {
            CYPRISME_CHECK(mm.morphTargets[0].deltas[0].vertexIndex == 0u);
            CYPRISME_CHECK(nearGltfPoint(mm.morphTargets[0].deltas[0].positionDelta, 2.0f, 0.0f, 0.0f));
        }
    }

    auto cookRes = cyprisme::cookMesh(mm);
    CYPRISME_CHECK(cookRes.hasValue());
    if (cookRes.hasValue()) {
        const auto& aabb = cookRes.value().asset.localAabb;
        CYPRISME_CHECK(nearVec(aabb.lower, expectMin, 0.1f));
        CYPRISME_CHECK(nearVec(aabb.upper, expectMax, 0.1f));
    }
}

/// A mirroring node (det < 0) composed with the change of frame (itself a mirror) is a rotation:
/// the winding is kept, the geometric face normal still agrees with the transformed vertex normal,
/// and tangent handedness is kept. The per-node local copy only goes through the change of frame:
/// it is re-wound.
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
    CYPRISME_CHECK(nearGltfPoint(mm.positions[0], -1.0f, 0.0f, 0.0f));
    const float r = 0.70710678f;
    CYPRISME_CHECK(nearGltfDirection(mm.normals[0], -r, r, 0.0f));
    const cyskalyr::Vec3 fn = faceNormal(mm, 0);
    CYPRISME_CHECK(cyskalyr::dot(fn, mm.normals[0]) > 0.9999f);
    CYPRISME_CHECK(mm.indices[0] == 0u && mm.indices[1] == 1u && mm.indices[2] == 2u);
    CYPRISME_CHECK(mm.tangents[0].w == 1.0f);
    const auto& local = res.value().meshes[0].mesh;
    CYPRISME_CHECK(local.indices.size() == 3u && local.indices[1] == 2u);
    CYPRISME_CHECK(local.tangents.size() == 3u && local.tangents[0].w == -1.0f);
    CYPRISME_CHECK(cyskalyr::dot(faceNormal(local, 0), local.normals[0]) > 0.9999f);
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
    CYPRISME_CHECK(mm.positions.size() == 3u && nearGltfPoint(mm.positions[0], 1.0f, 0.0f, 0.0f));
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
        CYPRISME_CHECK(nearGltfPoint(local.morphTargets[0].deltas[0].positionDelta, 0.0f, 0.0f, 1.0f));
    }
    const auto& mm = res.value().mergedMesh;
    CYPRISME_CHECK(mm.morphTargets.size() == 1u && mm.morphTargets[0].deltas.size() == 1u);
    if (mm.morphTargets.size() == 1u && mm.morphTargets[0].deltas.size() == 1u) {
        CYPRISME_CHECK(mm.morphTargets[0].deltas[0].vertexIndex == 2u);
        CYPRISME_CHECK(nearGltfPoint(mm.morphTargets[0].deltas[0].positionDelta, 0.0f, 0.0f, 4.0f));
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

/// The debug GLB goes back to glTF's frame (and winding); importing it returns to Cyngine's: the
/// round trip keeps the positions and the outward faces.
void testDebugGlbRoundTrip() {
    const auto sphere = cyprisme::testutil::makeUvSphere(12, 16, 150.0f);
    auto cooked = cyprisme::cookMesh(sphere);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    const auto& asset = cooked.value().asset;
    auto glb = cyprisme::exportDebugGlbToMemory(asset);
    CYPRISME_CHECK(glb.hasValue());
    if (!glb) {
        return;
    }
    auto back = cyprisme::importGltfFromMemory(glb.value());
    CYPRISME_CHECK(back.hasValue());
    if (!back) {
        return;
    }
    const auto& mm = back.value().mergedMesh;
    CYPRISME_CHECK(mm.indices.size() / 3u == asset.totalResidentTriangles());
    cyskalyr::Vec3 mn = mm.positions[0];
    cyskalyr::Vec3 mx = mm.positions[0];
    for (const auto& p : mm.positions) {
        mn = {std::fmin(mn.x, p.x), std::fmin(mn.y, p.y), std::fmin(mn.z, p.z)};
        mx = {std::fmax(mx.x, p.x), std::fmax(mx.y, p.y), std::fmax(mx.z, p.z)};
        CYPRISME_CHECK(std::fabs(cyskalyr::length(p) - 150.0f) < 0.1f);
    }
    CYPRISME_CHECK(nearVec(mn, asset.localAabb.lower, 0.01f));
    CYPRISME_CHECK(nearVec(mx, asset.localAabb.upper, 0.01f));
    for (std::size_t t = 0; t < mm.indices.size() / 3u; ++t) {
        const cyskalyr::Vec3 a = mm.positions[mm.indices[t * 3u]];
        const cyskalyr::Vec3 b = mm.positions[mm.indices[t * 3u + 1u]];
        const cyskalyr::Vec3 c = mm.positions[mm.indices[t * 3u + 2u]];
        const cyskalyr::Vec3 centroid{(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f, (a.z + b.z + c.z) / 3.0f};
        CYPRISME_CHECK(cyskalyr::dot(cyskalyr::cross(b - a, c - a), centroid) > 0.0f);
    }
}

// B4 (audit of 2026-12-22): the level filter of the debug export kept whole pages, which hold several
// levels: the export of one level is the surface at that level, as the other extractions give it.
void testDebugGlbOfOneLevel() {
    cyprisme::RawMesh scene{};
    cyprisme::testutil::appendMesh(scene, cyprisme::testutil::makeTorus(64, 32, 300.0f, 80.0f),
                                   {"torus", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 0u});
    cyprisme::testutil::appendMesh(scene, cyprisme::testutil::makeUvSphere(4, 6, 20.0f),
                                   {"small", cyprisme::SurfaceFlags::DefaultOpaque, 0.5f, 1u},
                                   {0.0f, 0.0f, 200.0f});
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    settings.targetPageSizeBytes = 12u * 1024u;
    auto cooked = cyprisme::cookMesh(scene, settings);
    CYPRISME_CHECK(cooked.hasValue());
    if (!cooked) {
        return;
    }
    const auto& asset = cooked.value().asset;
    for (cyprisme::u32 lod = 0; lod <= asset.maxLodLevel + 1u; ++lod) {
        cyprisme::TriangleVisitOptions visit{};
        visit.lodLevel = lod;
        const auto expected = cyprisme::visitTriangles(asset, visit, [](const cyprisme::TriangleView&) {});
        cyprisme::DebugGlbExportOptions options{};
        options.filterLodLevel = lod;
        const auto glb = cyprisme::exportDebugGlbToMemory(asset, options);
        CYPRISME_CHECK(glb.hasValue());
        const auto back = cyprisme::importGltfFromMemory(glb.value());
        CYPRISME_CHECK(back.hasValue());
        CYPRISME_CHECK(back && back.value().mergedMesh.indices.size() / 3u == expected);
    }
}

// --- Scenes of several parts -------------------------------------------------------------------

/// Binary data of a small glTF scene: each stream has its accessor and its buffer view.
struct GlbData {
    std::vector<u8> bin;
    std::string views;
    std::string accessors;
    int count = 0;

    int add(const void* data, std::size_t bytes, int componentType, const char* type, std::size_t elements,
            const std::string& bounds = {}) {
        while ((bin.size() % 4u) != 0u) bin.push_back(0u);
        const std::string separator = count == 0 ? "" : ",";
        views += separator + "{\"buffer\":0,\"byteOffset\":" + std::to_string(bin.size()) +
                 ",\"byteLength\":" + std::to_string(bytes) + "}";
        accessors += separator + "{\"bufferView\":" + std::to_string(count) + ",\"componentType\":" +
                     std::to_string(componentType) + ",\"count\":" + std::to_string(elements) +
                     ",\"type\":\"" + type + "\"" + bounds + "}";
        const auto* b = static_cast<const u8*>(data);
        bin.insert(bin.end(), b, b + bytes);
        return count++;
    }
    int floats(const std::vector<float>& v, const char* type, std::size_t components) {
        std::string bounds;
        if (components == 3u) {
            bounds = ",\"min\":[-1000,-1000,-1000],\"max\":[1000,1000,1000]";
        }
        return add(v.data(), v.size() * sizeof(float), 5126, type, v.size() / components, bounds);
    }
    int shorts(const std::vector<u16>& v, const char* type, std::size_t components) {
        return add(v.data(), v.size() * sizeof(u16), 5123, type, v.size() / components);
    }
    /// `body`: scenes, nodes, meshes, skins.
    std::vector<u8> glb(const std::string& body) const {
        return packGlb("{\"asset\":{\"version\":\"2.0\"}," + body + ",\"buffers\":[{\"byteLength\":" +
                           std::to_string(bin.size()) + "}],\"bufferViews\":[" + views +
                           "],\"accessors\":[" + accessors + "]}",
                       bin);
    }
};

/// The corners of a parallelogram o, o + u, o + u + v, o + v; its face looks along cross(u, v).
std::vector<float> quad(const cyskalyr::Vec3& o, const cyskalyr::Vec3& u, const cyskalyr::Vec3& v) {
    std::vector<float> out;
    for (const cyskalyr::Vec3& p : {o, o + u, o + u + v, o + v}) {
        out.insert(out.end(), {p.x, p.y, p.z});
    }
    return out;
}

std::string attribute(const char* name, int accessor) {
    return std::string("\"") + name + "\":" + std::to_string(accessor);
}

/// Every vertex normal of `m` is the normal of its flat face.
bool normalsFollowFaces(const cyprisme::RawMesh& m) {
    if (m.normals.size() != m.positions.size() || m.indices.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < m.indices.size(); ++i) {
        if (!(cyskalyr::dot(faceNormal(m, i / 3u), m.normals[m.indices[i]]) > 0.999f)) {
            return false;
        }
    }
    return true;
}

// B8 (audit of 2026-12-22): merged with a part that has normals, a part without got "up" everywhere,
// and the cleaner, which generates normals only when the whole stream is missing, left them.
void testPartWithoutNormals() {
    for (int variant = 0; variant < 8; ++variant) {
        const bool wallFirst = (variant & 1) != 0;
        const bool twoNodes = (variant & 2) != 0;
        const bool mirrored = (variant & 4) != 0;
        GlbData d;
        const int indices = d.shorts({0, 1, 2, 0, 2, 3}, "SCALAR", 1);
        const std::string tail = "},\"indices\":" + std::to_string(indices) + "}";
        const std::string floor =
            "{\"attributes\":{" +
            attribute("POSITION", d.floats(quad({0, 0, 0}, {0, 0, 1}, {1, 0, 0}), "VEC3", 3)) + "," +
            attribute("NORMAL", d.floats({0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0}, "VEC3", 3)) + tail;
        const std::string wall =
            "{\"attributes\":{" +
            attribute("POSITION", d.floats(quad({3, 0, 0}, {1, 0, 0}, {0, 1, 0}), "VEC3", 3)) + tail;
        const std::string& first = wallFirst ? wall : floor;
        const std::string& second = wallFirst ? floor : wall;
        const std::string placement =
            mirrored ? "\"scale\":[-2,1,1],\"rotation\":[0,0.6,0,0.8]" : "\"translation\":[1,2,3]";
        const auto glb = d.glb(
            twoNodes ? "\"nodes\":[{\"mesh\":0," + placement + "},{\"mesh\":1," + placement +
                           "}],\"meshes\":[{\"primitives\":[" + first + "]},{\"primitives\":[" + second + "]}]"
                     : "\"nodes\":[{\"mesh\":0," + placement + "}],\"meshes\":[{\"primitives\":[" + first +
                           "," + second + "]}]");
        const auto res = cyprisme::importGltfFromMemory(glb);
        CYPRISME_CHECK(res.hasValue());
        if (!res) continue;
        const auto& merged = res.value().mergedMesh;
        CYPRISME_CHECK(merged.positions.size() == 8u && merged.submeshes.size() == 2u);
        CYPRISME_CHECK(normalsFollowFaces(merged));
        if (!twoNodes) {
            CYPRISME_CHECK(normalsFollowFaces(res.value().meshes[0].mesh));
        }
        const auto cleaned = cyprisme::cleanMesh(merged);
        CYPRISME_CHECK(cleaned.hasValue() && normalsFollowFaces(cleaned.value().mesh));
    }
}

// B15 (audit of 2026-12-22): such a part follows the crease angle, as a mesh without any normal does.
void testCreaseAngleOfAPart() {
    for (const bool withUvs : {false, true}) {
        GlbData d;
        std::vector<float> corners;
        std::vector<float> uvs;
        for (int v = 0; v < 8; ++v) {
            corners.insert(corners.end(), {float(v & 1), float((v >> 1) & 1), float(v >> 2)});
            uvs.insert(uvs.end(), {float(v & 1) + 0.3f * float(v >> 2), float((v >> 1) & 1) + 0.2f * float(v >> 2)});
        }
        const std::string floor =
            "{\"attributes\":{" + attribute("POSITION", d.floats(quad({0, -1, 0}, {0, 0, 1}, {1, 0, 0}), "VEC3", 3)) + "," +
            attribute("NORMAL", d.floats({0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0}, "VEC3", 3)) +
            (withUvs ? "," + attribute("TEXCOORD_0", d.floats({0, 0, 1, 0, 1, 1, 0, 1}, "VEC2", 2)) + "," +
                           attribute("TANGENT", d.floats({1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1}, "VEC4", 4))
                     : "") +
            "},\"indices\":" + std::to_string(d.shorts({0, 1, 2, 0, 2, 3}, "SCALAR", 1)) + "}";
        const std::string cube =
            "{\"attributes\":{" + attribute("POSITION", d.floats(corners, "VEC3", 3)) +
            (withUvs ? "," + attribute("TEXCOORD_0", d.floats(uvs, "VEC2", 2)) : "") + "},\"indices\":" +
            std::to_string(d.shorts({0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                     2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5}, "SCALAR", 1)) + "}";
        const auto glb = d.glb("\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[" + cube + "," + floor + "]}]");
        cyprisme::GltfImportOptions options{};
        const auto sharp = cyprisme::importGltfFromMemory(glb, options);
        options.normalCreaseAngleRadians = 3.2f;
        const auto smooth = cyprisme::importGltfFromMemory(glb, options);
        CYPRISME_CHECK(sharp.hasValue() && smooth.hasValue());
        if (!sharp || !smooth) continue;
        for (const auto* mesh : {&sharp.value().mergedMesh, &sharp.value().meshes[0].mesh}) {
            CYPRISME_CHECK(normalsFollowFaces(*mesh));
            CYPRISME_CHECK(mesh->positions.size() >= 24u + 4u && mesh->normals.size() == mesh->positions.size());
            CYPRISME_CHECK(mesh->uv0.size() == (withUvs ? mesh->positions.size() : 0u));
            CYPRISME_CHECK(mesh->tangents.size() == (withUvs ? mesh->positions.size() : 0u));
            for (std::size_t v = 0; v < mesh->tangents.size(); ++v) { // the frames of the new vertices are whole
                const auto& t = mesh->tangents[v];
                CYPRISME_CHECK(std::fabs(cyskalyr::dot(mesh->normals[v], cyskalyr::Vec3{t.x, t.y, t.z})) < 1e-3f);
                CYPRISME_CHECK(std::fabs(t.x * t.x + t.y * t.y + t.z * t.z - 1.0f) < 1e-3f);
            }
        }
        CYPRISME_CHECK(!normalsFollowFaces(smooth.value().mergedMesh));
        CYPRISME_CHECK(withUvs || smooth.value().mergedMesh.positions.size() == 8u + 4u);
    }
}

// B8, tangents: the same as if the part had been imported alone, and always perpendicular to the normal.
void testPartWithoutTangents() {
    // A quad on the plane z = 0 of glTF whose right half mirrors the texture of its left half.
    const std::vector<float> positions{0, 0, 0, 1, 0, 0, 2, 0, 0, 2, 1, 0, 1, 1, 0, 0, 1, 0};
    const std::vector<float> uvs{0, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 0};
    std::vector<float> normals;
    for (int i = 0; i < 6; ++i) normals.insert(normals.end(), {0.0f, 0.0f, 1.0f});
    const std::vector<u16> indices{0, 1, 4, 0, 4, 5, 1, 2, 3, 1, 3, 4};

    const auto import = [&](bool withOther) {
        GlbData d;
        const std::string tail = "},\"indices\":" + std::to_string(d.shorts(indices, "SCALAR", 1)) + "}";
        const std::string pos = attribute("POSITION", d.floats(positions, "VEC3", 3));
        const std::string nrm = attribute("NORMAL", d.floats(normals, "VEC3", 3));
        std::string primitives = "{\"attributes\":{" + pos + "," + nrm + "," +
                                 attribute("TEXCOORD_0", d.floats(uvs, "VEC2", 2)) + tail;
        if (withOther) {
            std::vector<float> own;
            for (int i = 0; i < 6; ++i) own.insert(own.end(), {0.0f, 1.0f, 0.0f, 1.0f});
            // With tangents; then without tangents nor texture coordinates, facing glTF +X, where the
            // default (1, 0, 0) of Cyngine's frame is no tangent.
            primitives += ",{\"attributes\":{" + pos + "," + nrm + "," +
                          attribute("TANGENT", d.floats(own, "VEC4", 4)) + tail;
            primitives += ",{\"attributes\":{" + pos + "," + nrm + tail;
        }
        return cyprisme::importGltfFromMemory(
            d.glb("\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[" + primitives + "]}]"));
    };
    const auto alone = import(false);
    const auto merged = import(true);
    CYPRISME_CHECK(alone.hasValue() && merged.hasValue());
    if (!alone || !merged) return;
    const auto expectedMesh = cyprisme::cleanMesh(alone.value().mergedMesh);
    CYPRISME_CHECK(expectedMesh.hasValue());
    const auto& expected = expectedMesh.value().mesh;
    for (const cyprisme::RawMesh* m : {&merged.value().mergedMesh, &merged.value().meshes[0].mesh}) {
        CYPRISME_CHECK(m->tangents.size() == m->positions.size());
        CYPRISME_CHECK(m->submeshes.size() == 3u);
        for (std::size_t i = 0; i < m->indices.size() && i < m->tangents.size() * 6u; ++i) {
            const cyskalyr::Vec4 t = m->tangents[m->indices[i]];
            CYPRISME_CHECK(nearF(cyskalyr::dot(cyskalyr::Vec3{t.x, t.y, t.z}, m->normals[m->indices[i]]), 0.0f));
            CYPRISME_CHECK(nearF(t.x * t.x + t.y * t.y + t.z * t.z, 1.0f));
        }
        // First part, triangle by triangle: the corners of the mesh cleaned alone.
        const auto corner = [](const cyprisme::RawMesh& mesh, std::size_t i) {
            const cyskalyr::Vec3 p = mesh.positions[mesh.indices[i]];
            const cyskalyr::Vec4 t = mesh.tangents[mesh.indices[i]];
            return std::array<float, 7>{p.x, p.y, p.z, t.x, t.y, t.z, t.w};
        };
        CYPRISME_CHECK(expected.indices.size() == 12u);
        for (std::size_t tri = 0; tri < 4u; ++tri) {
            bool found = false;
            for (std::size_t other = 0; other < 4u && !found; ++other) {
                std::size_t same = 0;
                for (std::size_t a = 0; a < 3u; ++a) {
                    for (std::size_t b = 0; b < 3u; ++b) {
                        const auto x = corner(*m, tri * 3u + a);
                        const auto y = corner(expected, other * 3u + b);
                        bool equal = true;
                        for (std::size_t k = 0; k < 7u; ++k) equal = equal && nearF(x[k], y[k]);
                        same += equal ? 1u : 0u;
                    }
                }
                found = same == 3u;
            }
            CYPRISME_CHECK(found);
        }
    }
    // glTF 2.0 (3.7.2.1): without normals, the tangents of the file are ignored.
    GlbData d;
    const std::string tail = "},\"indices\":" + std::to_string(d.shorts(indices, "SCALAR", 1)) + "}";
    std::vector<float> wrong;
    for (int i = 0; i < 6; ++i) wrong.insert(wrong.end(), {0.0f, 0.0f, 1.0f, 1.0f});
    const auto ignored = cyprisme::importGltfFromMemory(
        d.glb("\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":{" +
              attribute("POSITION", d.floats(positions, "VEC3", 3)) + "," +
              attribute("TANGENT", d.floats(wrong, "VEC4", 4)) + tail + "]}]"));
    CYPRISME_CHECK(ignored.hasValue() && ignored.value().mergedMesh.tangents.empty());
}

using cyskalyr::DMat4;

/// A character with a floor beside it and a sword in its hand. With `cape`, a second skinned mesh whose
/// skeleton shares the hand (other order) and the root (other bind matrix), and has a bone of its own.
struct AnimatedScene {
    enum Node { Body, Cape, Floor, Root, Hand, Sword, Tail, NodeCount };
    static constexpr const char* kNames[NodeCount] = {"body", "cape", "floor", "root", "hand", "sword", "tail"};
    static constexpr int kParents[NodeCount] = {-1, -1, -1, -1, Root, Hand, Root};
    cyskalyr::DVec3 translations[NodeCount] = {{9, 9, 9}, {-9, 9, 9}, {0, -1, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0.5, 0}, {0, 0, -1}};
    cyskalyr::DQuat rotations[NodeCount] = {};
    std::vector<float> meshes[NodeCount];
    std::vector<int> capeJoints{Tail, Hand, Root};
    DMat4 bodyBind[2]; ///< Inverse bind matrices of root, hand.
    DMat4 capeBind[3]; ///< Of tail, hand, root.
    bool cape = false;

    explicit AnimatedScene(bool withCape) : cape(withCape) {
        rotations[Hand] = {0.6, 0.0, 0.0, 0.8};
        rotations[Sword] = {0.0, 0.6, 0.0, 0.8};
        meshes[Body] = quad({1, 0, 0}, {1, 0, 0}, {0, 2, 0});
        meshes[Cape] = quad({1, 0, -1}, {1, 0, 0}, {0, 1, 0});
        meshes[Floor] = quad({0, 0, 0}, {0, 0, 1}, {1, 0, 0});
        meshes[Sword] = quad({0, 0, 0}, {0.25f, 0, 0}, {0, 1, 0});
        // The pose of the nodes in the file is not the bind pose of the hand.
        bodyBind[0] = cyskalyr::inverse(world(Root));
        bodyBind[1] = cyskalyr::inverse(world(Hand)) * DMat4::fromTranslation({0.0, 0.25, 0.5});
        capeBind[0] = cyskalyr::inverse(world(Tail));
        capeBind[1] = bodyBind[1];
        capeBind[2] = bodyBind[0] * DMat4::fromTranslation({0.5, 0.0, 0.0});
    }
    [[nodiscard]] DMat4 local(int node) const {
        return DMat4::fromTRS(translations[node], rotations[node], {1.0, 1.0, 1.0});
    }
    [[nodiscard]] DMat4 world(int node) const {
        return kParents[node] < 0 ? local(node) : world(kParents[node]) * local(node);
    }

    [[nodiscard]] std::vector<u8> glb() const {
        GlbData d;
        const int indices = d.shorts({0, 1, 2, 0, 2, 3}, "SCALAR", 1);
        // Corners bound to one joint each, or to two.
        const int joints = d.shorts({0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4", 4);
        const int capeSlots = d.shorts({0, 0, 0, 0, 2, 1, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0}, "VEC4", 4);
        const int weights = d.floats({1, 0, 0, 0, 0.5f, 0.5f, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4", 4);
        const auto matrices = [&d](const DMat4* m, std::size_t count) {
            std::vector<float> v;
            for (std::size_t i = 0; i < count; ++i) {
                for (int c = 0; c < 4; ++c) {
                    for (int r = 0; r < 4; ++r) v.push_back(static_cast<float>(m[i].at(r, c)));
                }
            }
            return std::to_string(d.floats(v, "MAT4", 16));
        };
        std::string nodes;
        std::string meshList;
        int meshCount = 0;
        for (int n = 0; n < NodeCount; ++n) {
            const auto& t = translations[n];
            const auto& q = rotations[n];
            nodes += std::string(n == 0 ? "" : ",") + "{\"name\":\"" + kNames[n] + "\",\"translation\":[" +
                     std::to_string(t.x) + "," + std::to_string(t.y) + "," + std::to_string(t.z) +
                     "],\"rotation\":[" + std::to_string(q.x) + "," + std::to_string(q.y) + "," +
                     std::to_string(q.z) + "," + std::to_string(q.w) + "]";
            std::string children;
            for (int c = 0; c < NodeCount; ++c) {
                if (kParents[c] == n) children += (children.empty() ? "" : ",") + std::to_string(c);
            }
            if (!children.empty()) nodes += ",\"children\":[" + children + "]";
            if (!meshes[n].empty() && (n != Cape || cape)) {
                const bool skinned = n == Body || n == Cape;
                nodes += ",\"mesh\":" + std::to_string(meshCount);
                if (skinned) nodes += std::string(",\"skin\":") + (n == Body ? "0" : "1");
                meshList += std::string(meshCount == 0 ? "" : ",") + "{\"primitives\":[{\"attributes\":{" +
                            attribute("POSITION", d.floats(meshes[n], "VEC3", 3)) +
                            (skinned ? "," + attribute("JOINTS_0", n == Body ? joints : capeSlots) + "," +
                                           attribute("WEIGHTS_0", weights)
                                     : std::string()) +
                            "},\"indices\":" + std::to_string(indices) + "}]}";
                ++meshCount;
            }
            nodes += "}";
        }
        std::string skins = "{\"joints\":[3,4],\"inverseBindMatrices\":" + matrices(bodyBind, 2) + "}";
        if (cape) {
            skins += ",{\"joints\":[6,4,3],\"inverseBindMatrices\":" + matrices(capeBind, 3) + "}";
        }
        return d.glb("\"nodes\":[" + nodes + "],\"meshes\":[" + meshList + "],\"skins\":[" + skins + "]");
    }

    /// Where the glTF puts corner `c` of the mesh of `node`, in Cyngine's frame.
    [[nodiscard]] cyskalyr::DVec3 corner(int node, std::size_t c) const {
        const float* p = meshes[node].data() + c * 3u;
        const cyskalyr::DVec3 v{p[0], p[1], p[2]};
        const auto skin = [&](int joint, const DMat4& bind) { return cyskalyr::transformPoint(world(joint) * bind, v); };
        cyskalyr::DVec3 r{};
        if (node == Body) {
            const cyskalyr::DVec3 root = skin(Root, bodyBind[0]);
            const cyskalyr::DVec3 hand = skin(Hand, bodyBind[1]);
            r = c == 0u ? root : c == 1u ? (root + hand) * 0.5 : hand;
        } else if (node == Cape) {
            const cyskalyr::DVec3 tail = skin(Tail, capeBind[0]);
            const cyskalyr::DVec3 hand = skin(Hand, capeBind[1]);
            const cyskalyr::DVec3 root = skin(Root, capeBind[2]);
            r = c == 0u ? tail : c == 1u ? (root + hand) * 0.5 : c == 2u ? hand : root;
        } else {
            r = cyskalyr::transformPoint(world(node), v);
        }
        return cyskalyr::pointFromFrame(cyskalyr::kGltfFrame, r);
    }

    /// The largest distance (cm) between the merged mesh skinned with the pose of this scene and the glTF.
    /// `mesh` was imported from the scene in its first pose; bones are found by their name.
    [[nodiscard]] double error(const cyprisme::RawMesh& mesh) const {
        const auto bones = mesh.skeleton.size();
        const auto boneWorld = [&](auto&& self, std::size_t b) -> DMat4 {
            DMat4 m(mesh.skeleton[b].bindLocalMatrix);
            for (int n = 0; n < NodeCount; ++n) {
                if (mesh.skeleton[b].name == kNames[n]) {
                    m = cyskalyr::matrixFromFrame(cyskalyr::kGltfFrame, local(n));
                }
            }
            const auto parent = mesh.skeleton[b].parentIndex;
            return parent < 0 ? m : self(self, static_cast<std::size_t>(parent)) * m;
        };
        double worst = 0.0;
        std::size_t vertex = 0;
        for (int n = 0; n < NodeCount; ++n) {
            if (meshes[n].empty() || (n == Cape && !cape)) {
                continue;
            }
            for (std::size_t c = 0; c < 4u; ++c, ++vertex) {
                if (vertex >= mesh.positions.size() || vertex >= mesh.skinBoneIndices.size()) return 1e9;
                cyskalyr::DVec3 p{};
                for (std::size_t k = 0; k < 4u; ++k) {
                    const float w = mesh.skinBoneWeights[vertex][k];
                    const std::size_t b = mesh.skinBoneIndices[vertex][k];
                    if (w == 0.0f) continue;
                    if (b >= bones) return 1e9;
                    p = p + cyskalyr::transformPoint(boneWorld(boneWorld, b) * DMat4(mesh.skeleton[b].inverseBindMatrix),
                                                     cyskalyr::DVec3(mesh.positions[vertex])) * static_cast<double>(w);
                }
                worst = std::max(worst, cyskalyr::length(p - corner(n, c)));
            }
        }
        return vertex == mesh.positions.size() ? worst : 1e9;
    }
    void move() {
        rotations[Root] = {0.0, 0.6, 0.0, 0.8};
        rotations[Hand] = {0.0, 0.0, 0.6, 0.8};
        rotations[Tail] = {0.8, 0.0, 0.0, 0.6};
        translations[Root] = {1.0, 0.5, -2.0};
    }
};

// B8: a static part merged with an animated one was hung on bone 0. The floor stays, the sword follows
// the hand that holds it.
void testStaticPartsOfAnAnimatedScene() {
    AnimatedScene scene(false);
    const auto res = cyprisme::importGltfFromMemory(scene.glb());
    CYPRISME_CHECK(res.hasValue());
    if (!res) return;
    const auto& mesh = res.value().mergedMesh;
    CYPRISME_CHECK(scene.error(mesh) < 0.01);
    scene.move();
    CYPRISME_CHECK(scene.error(mesh) < 0.01);
    // root, hand, and one bone that never moves; the skeleton of the skinned mesh itself has no such bone.
    CYPRISME_CHECK(mesh.skeleton.size() == 3u);
    CYPRISME_CHECK(res.value().meshes[0].mesh.skeleton.size() == 2u);
    const auto cooked = cyprisme::cookMesh(mesh);
    CYPRISME_CHECK(cooked.hasValue() && cooked.value().asset.skeletal.bones.size() == 3u);
}

// B9 (audit of 2026-12-22): the merged mesh kept the first skeleton; the vertices of the others kept their
// bone numbers, which then named other bones.
void testSeveralSkeletons() {
    AnimatedScene scene(true);
    const auto res = cyprisme::importGltfFromMemory(scene.glb());
    CYPRISME_CHECK(res.hasValue());
    if (!res) return;
    const auto& mesh = res.value().mergedMesh;
    CYPRISME_CHECK(scene.error(mesh) < 0.01);
    scene.move();
    CYPRISME_CHECK(scene.error(mesh) < 0.01);
    // root, hand (shared), tail, the root bound otherwise, the bone that never moves.
    CYPRISME_CHECK(mesh.skeleton.size() == 5u);
    CYPRISME_CHECK(res.value().meshes[1].mesh.skeleton.size() == 3u);
    const auto cooked = cyprisme::cookMesh(mesh);
    CYPRISME_CHECK(cooked.hasValue() && cooked.value().asset.skeletal.bones.size() == 5u);
}

/// A vertex that names a joint its skin does not have.
void testJointOutOfTheSkin() {
    for (const float weight : {1.0f, 0.0f}) {
        GlbData d;
        const std::string attributes =
            attribute("POSITION", d.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3", 3)) + "," +
            attribute("JOINTS_0", d.shorts({0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, "VEC4", 4)) + "," +
            attribute("WEIGHTS_0", d.floats({1.0f - weight, weight, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4", 4));
        const auto res = cyprisme::importGltfFromMemory(
            d.glb("\"nodes\":[{\"mesh\":0,\"skin\":0},{\"name\":\"joint\"}],\"skins\":[{\"joints\":[1]}],"
                  "\"meshes\":[{\"primitives\":[{\"attributes\":{" + attributes + "}}]}]"));
        if (weight > 0.0f) {
            CYPRISME_CHECK(!res && res.status().code == cyprisme::StatusCode::CorruptData);
        } else {
            CYPRISME_CHECK(res.hasValue() && res.value().mergedMesh.skinBoneIndices[0][1] == 0u);
        }
    }
}

// B12 (audit of 2026-12-22): cgltf opened the file and its buffers with fopen, which reads a name in the code
// page of the machine on Windows: `D:\Modèles\arbre.gltf` was not found.
void testGltfFileNamesAreUtf8() {
    const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
    const auto text = [](const std::u8string& s) {
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    };
    // "cyprisme_modèles_日本", with buffers beside the file: one named as it is, one percent-encoded.
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::filesystem::path(u8"cyprisme_mod\u00e8les_\u65e5\u672c");
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    CYPRISME_CHECK(!ec);
    const auto store = [&](const std::filesystem::path& name, const void* data, std::size_t size) {
        std::ofstream out(folder / name, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        CYPRISME_CHECK(out.good());
    };
    const std::filesystem::path binName(u8"for\u00eat.bin"); // "forêt.bin"
    store(binName, positions.data(), positions.size() * sizeof(float));
    for (const std::string& uri : {text(u8"for\u00eat.bin"), std::string("for%C3%AAt.bin")}) {
        const std::string json =
            "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"mesh\":0}],\"meshes\":[{\"primitives\":[{\"attributes\":"
            "{\"POSITION\":0}}]}],\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
            "\"min\":[0,0,0],\"max\":[1,1,0]}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],\"buffers\":[{\"uri\":\"" +
            uri + "\",\"byteLength\":36}]}";
        const std::filesystem::path gltfName(u8"arbre_\u00e9t\u00e9.gltf");
        store(gltfName, json.data(), json.size());
        const auto res = cyprisme::importGltfFromFile(text((folder / gltfName).u8string()));
        CYPRISME_CHECK(res.hasValue());
        CYPRISME_CHECK(res && res.value().mergedMesh.positions.size() == 3u &&
                       nearGltfPoint(res.value().mergedMesh.positions[1], 1.0f, 0.0f, 0.0f));
    }
    // A buffer shorter than it says, or missing: an error, as before.
    store(binName, positions.data(), 20u);
    const std::filesystem::path gltfName(u8"arbre_\u00e9t\u00e9.gltf");
    CYPRISME_CHECK(!cyprisme::importGltfFromFile(text((folder / gltfName).u8string())));
    std::filesystem::remove(folder / binName, ec);
    CYPRISME_CHECK(!cyprisme::importGltfFromFile(text((folder / gltfName).u8string())));
    // One file.
    const auto glb = makeTriangleGlb({});
    const std::filesystem::path glbName(u8"\u65e5\u672c.glb");
    store(glbName, glb.data(), glb.size());
    CYPRISME_CHECK(cyprisme::importGltfFromFile(text((folder / glbName).u8string())).hasValue());
    std::filesystem::remove_all(folder, ec);

    // A name that is not UTF-8 is a file that is not found, not an exception.
    CYPRISME_CHECK(!cyprisme::importGltfFromFile("mod\xE8les\xFF.gltf"));
    CYPRISME_CHECK(!cyprisme::readCyprismeFromFile("mod\xE8les\xFF.cyprisme"));
}

// Bones past the fourth (JOINTS_1, WEIGHTS_1). The 4 that weigh the most are kept, wherever the
// file puts them, and take the weight of the others; a vertex of 4 bones or less keeps its weights as written.
void testMoreThanFourBones() {
    GlbData d;
    const std::string attributes =
        attribute("POSITION", d.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3", 3)) + "," +
        attribute("JOINTS_0", d.shorts({0, 1, 2, 3, 0, 1, 2, 3, 5, 4, 0, 0}, "VEC4", 4)) + "," +
        attribute("WEIGHTS_0", d.floats({0.1f, 0.2f, 0.1f, 0.2f, 0.4f, 0.3f, 0.2f, 0.1f, 0.6f, 0, 0, 0}, "VEC4", 4)) + "," +
        attribute("JOINTS_1", d.shorts({4, 5, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0}, "VEC4", 4)) + "," +
        attribute("WEIGHTS_1", d.floats({0.3f, 0.1f, 0, 0, 0, 0, 0, 0, 0.4f, 0, 0, 0}, "VEC4", 4));
    const auto res = cyprisme::importGltfFromMemory(
        d.glb("\"nodes\":[{\"mesh\":0,\"skin\":0},{},{},{},{},{},{}],\"skins\":[{\"joints\":[1,2,3,4,5,6]}],"
              "\"meshes\":[{\"primitives\":[{\"attributes\":{" + attributes + "}}]}]"));
    CYPRISME_CHECK(res.hasValue());
    if (!res) {
        return;
    }
    const auto& mesh = res.value().mergedMesh;
    CYPRISME_CHECK(res.value().verticesOfMoreBones == 0u);
    CYPRISME_CHECK(res.value().largestWeightLeftOut == 0.0f);
    CYPRISME_CHECK(mesh.skinBoneIndicesMore.size() == 3u && mesh.skinBoneWeightsMore.size() == 3u);
    CYPRISME_CHECK(mesh.skinBoneIndices.size() == 3u && mesh.skinBoneWeights.size() == 3u);
    if (mesh.skinBoneIndices.size() != 3u || mesh.skinBoneWeights.size() != 3u || mesh.skinBoneIndicesMore.size() != 3u ||
        mesh.skinBoneWeightsMore.size() != 3u) {
        return;
    }
    // 4 (0.3), 1 and 3 (0.2 each), then those at 0.1 in the order of the file: 0, then 2 and 5 after
    // the fourth.
    CYPRISME_CHECK((mesh.skinBoneIndices[0] == std::array<u16, 4>{4, 1, 3, 0}));
    const float expected[4] = {0.3f, 0.2f, 0.2f, 0.1f};
    for (std::size_t k = 0; k < 4u; ++k) {
        CYPRISME_CHECK(std::fabs(mesh.skinBoneWeights[0][k] - expected[k]) < 1e-5f);
    }
    CYPRISME_CHECK((mesh.skinBoneIndicesMore[0] == std::array<u16, 4>{2, 5, 0, 0}));
    CYPRISME_CHECK(std::fabs(mesh.skinBoneWeightsMore[0][0] - 0.1f) < 1e-5f && std::fabs(mesh.skinBoneWeightsMore[0][1] - 0.1f) < 1e-5f);
    CYPRISME_CHECK(mesh.skinBoneWeightsMore[0][2] == 0.0f && mesh.skinBoneWeightsMore[0][3] == 0.0f);
    for (std::size_t v = 1; v < 3u; ++v) {
        CYPRISME_CHECK((mesh.skinBoneWeightsMore[v] == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}));
    }
    // Nothing on its second set: as written, to the bit.
    CYPRISME_CHECK((mesh.skinBoneIndices[1] == std::array<u16, 4>{0, 1, 2, 3}));
    CYPRISME_CHECK((mesh.skinBoneWeights[1] == std::array<float, 4>{0.4f, 0.3f, 0.2f, 0.1f}));
    // Two bones, one in each set: both kept, nothing left out.
    CYPRISME_CHECK(mesh.skinBoneIndices[2][0] == 5u && mesh.skinBoneIndices[2][1] == 3u);
    CYPRISME_CHECK(std::fabs(mesh.skinBoneWeights[2][0] - 0.6f) < 1e-6f && std::fabs(mesh.skinBoneWeights[2][1] - 0.4f) < 1e-6f);
}

// Ten bones on a vertex: the eight that weigh the most, which take the weight of the two others.
void testMoreThanEightBones() {
    GlbData d;
    const std::vector<float> same = {0.15f, 0.15f, 0.15f, 0.15f};
    const auto thrice = [](const std::vector<float>& v) {
        std::vector<float> out;
        for (int i = 0; i < 3; ++i) {
            out.insert(out.end(), v.begin(), v.end());
        }
        return out;
    };
    const std::string attributes =
        attribute("POSITION", d.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3", 3)) + "," +
        attribute("JOINTS_0", d.shorts({0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3}, "VEC4", 4)) + "," +
        attribute("WEIGHTS_0", d.floats(thrice(same), "VEC4", 4)) + "," +
        attribute("JOINTS_1", d.shorts({4, 5, 6, 7, 4, 5, 6, 7, 4, 5, 6, 7}, "VEC4", 4)) + "," +
        attribute("WEIGHTS_1", d.floats(thrice({0.08f, 0.08f, 0.08f, 0.08f}), "VEC4", 4)) + "," +
        attribute("JOINTS_2", d.shorts({8, 9, 0, 0, 8, 9, 0, 0, 8, 9, 0, 0}, "VEC4", 4)) + "," +
        attribute("WEIGHTS_2", d.floats(thrice({0.05f, 0.03f, 0, 0}), "VEC4", 4));
    const auto res = cyprisme::importGltfFromMemory(
        d.glb("\"nodes\":[{\"mesh\":0,\"skin\":0},{},{},{},{},{},{},{},{},{},{}],\"skins\":[{\"joints\":[1,2,3,4,5,6,7,8,9,10]}],"
              "\"meshes\":[{\"primitives\":[{\"attributes\":{" + attributes + "}}]}]"));
    CYPRISME_CHECK(res.hasValue());
    if (!res) {
        return;
    }
    CYPRISME_CHECK(res.value().verticesOfMoreBones == 3u);
    CYPRISME_CHECK(std::fabs(res.value().largestWeightLeftOut - 0.08f) < 1e-4f);
    const auto& mesh = res.value().mergedMesh;
    CYPRISME_CHECK(mesh.skinBoneWeightsMore.size() == 3u);
    for (std::size_t v = 0; v < mesh.skinBoneWeightsMore.size(); ++v) {
        CYPRISME_CHECK((mesh.skinBoneIndicesMore[v] == std::array<u16, 4>{4, 5, 6, 7}));
        float sum = 0.0f;
        for (std::size_t k = 0; k < 4u; ++k) {
            sum += mesh.skinBoneWeights[v][k] + mesh.skinBoneWeightsMore[v][k];
        }
        CYPRISME_CHECK(std::fabs(sum - 1.0f) < 1e-5f);
    }
}

/// A mesh three nodes place is given once, where it is made; a skinned one comes without its skeleton.
void testEachMeshOnce() {
    TriangleGlbParams prm{};
    prm.nodes = R"({"mesh":0},{"translation":[5,-3,2],"mesh":0},{"scale":[2,3,4],"mesh":0})";
    prm.sceneRoots = "0,1,2";
    const auto glb = makeTriangleGlb(prm);
    const auto placed = cyprisme::importGltfFromMemory(glb);
    CYPRISME_CHECK(placed.hasValue() && placed.value().meshes.size() == 3u);
    CYPRISME_CHECK(placed.hasValue() && placed.value().mergedMesh.positions.size() == 9u);

    cyprisme::GltfImportOptions options{};
    options.eachMeshOnce = true;
    const auto once = cyprisme::importGltfFromMemory(glb, options);
    CYPRISME_CHECK(once.hasValue());
    if (!once) return;
    CYPRISME_CHECK(once.value().meshes.size() == 1u);
    CYPRISME_CHECK(once.value().mergedMesh.positions.size() == 3u);
    CYPRISME_CHECK(sameAsGltfMatrix(once.value().meshes[0].worldTransform, cyskalyr::DMat4::identity()));
    for (const auto* mesh : {&once.value().meshes[0].mesh, &once.value().mergedMesh}) {
        CYPRISME_CHECK(mesh->positions.size() == 3u && nearGltfPoint(mesh->positions[0], 1.0f, 0.0f, 0.0f));
    }

    const AnimatedScene scene(true);
    const auto still = cyprisme::importGltfFromMemory(scene.glb(), options);
    CYPRISME_CHECK(still.hasValue());
    if (!still) return;
    CYPRISME_CHECK(still.value().mergedMesh.skeleton.empty());
    for (const auto& entry : still.value().meshes) {
        CYPRISME_CHECK(entry.mesh.skeleton.empty());
        const auto cooked = cyprisme::cookMesh(entry.mesh);
        CYPRISME_CHECK(cooked.hasValue() && cooked.value().asset.skeletal.bones.empty());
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
    testDebugGlbRoundTrip();
    testDebugGlbOfOneLevel();
    testPartWithoutNormals();
    testCreaseAngleOfAPart();
    testPartWithoutTangents();
    testStaticPartsOfAnAnimatedScene();
    testSeveralSkeletons();
    testJointOutOfTheSkin();
    testMoreThanFourBones();
    testMoreThanEightBones();
    testEachMeshOnce();
    testGltfFileNamesAreUtf8();

    if (gFailures != 0) {
        std::fprintf(stderr, "GltfRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("GltfRegression PASSED\n");
    return 0;
}
