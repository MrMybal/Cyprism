#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "cyprisme/cook/MeshCleaner.h"
#include <cyskalyr/linear/Mat4.h>
#include <cyskalyr/linear/Quat.h>
#include <cyskalyr/linear/Vec2.h>
#include <cyskalyr/linear/Vec3.h>
#include <cyskalyr/linear/Vec4.h>

#include <string>
#include <string_view>
#include <vector>

namespace cyprisme {

struct GltfImportOptions {
    /// Bake node hierarchy transforms (computed in double precision) into a single merged RawMesh.
    bool mergeMeshes = true;
    /// Apply node world transform in double precision before converting vertices to local float3.
    bool applyNodeTransforms = true;
    /// For a part without normals in a mesh where others have some: they are generated here, as `cleanMesh`
    /// does for a whole mesh. Give both the same angle (see `CleanSettings::normalCreaseAngleRadians`).
    float normalCreaseAngleRadians = CleanSettings{}.normalCreaseAngleRadians;
    /// `meshes` holds each mesh of the file once, in the file's order, where it is made (no transform, no
    /// skin), whatever the number of nodes that place it; `mergedMesh` is their sum. For a scene that places
    /// a mesh a thousand times and reads the nodes itself.
    bool eachMeshOnce = false;
};

struct GltfImportedMesh {
    std::string name;
    cyskalyr::DMat4 worldTransform = cyskalyr::DMat4::identity();
    RawMesh mesh;
};

struct GltfImportResult {
    /// Combined mesh when `mergeMeshes == true`. Its skeleton has the bones of every skin: one for each
    /// joint, or for each inverse bind matrix given to that joint (these share its name). Normals and tangents that only some primitives have are
    /// generated for the others. In an animated file, a mesh without a skin is bound to the joint above
    /// its node, else to a bone that never moves ("cyprisme_static"), added at the end of the skeleton.
    RawMesh mergedMesh;
    /// Per-node mesh instances with double-precision hierarchy transforms.
    std::vector<GltfImportedMesh> meshes;
    /// A vertex follows 8 bones at most. The vertices the file binds to more (JOINTS_2 and
    /// after) keep the 8 of the largest weights, which take the weight of the others: how many
    /// vertices, and the largest share of its weight one of them had on the bones left out (0 to 1).
    u32 verticesOfMoreBones = 0;
    float largestWeightLeftOut = 0.0f;
};

/// Imports a glTF 2.0 (.gltf or .glb) asset from disk.
[[nodiscard]] Result<GltfImportResult> importGltfFromFile(std::string_view filePath,
                                                          const GltfImportOptions& options = {});

/// Imports a GLB (or embedded glTF) asset from an in-memory byte buffer.
[[nodiscard]] Result<GltfImportResult> importGltfFromMemory(
    ByteSpan bytes, const GltfImportOptions& options = {});

} // namespace cyprisme
