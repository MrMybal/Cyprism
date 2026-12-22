#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/io/GltfDebugExporter.h"
#include "cyprisme/io/GltfImporter.h"
#include "cyprisme/runtime/Reader.h"

#include <cyskalyr/conventions/CoordinateSystems.h>
#include <cyskalyr/linear/Mat4.h>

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

    if (gFailures != 0) {
        std::fprintf(stderr, "GltfRegression FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("GltfRegression PASSED\n");
    return 0;
}
