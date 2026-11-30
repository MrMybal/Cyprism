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
};

struct GltfImportedMesh {
    std::string name;
    cyskalyr::DMat4 worldTransform = cyskalyr::DMat4::identity();
    RawMesh mesh;
};

struct GltfImportResult {
    /// Combined mesh when `mergeMeshes == true`.
    RawMesh mergedMesh;
    /// Per-node mesh instances with double-precision hierarchy transforms.
    std::vector<GltfImportedMesh> meshes;
};

/// Imports a glTF 2.0 (.gltf or .glb) asset from disk.
[[nodiscard]] Result<GltfImportResult> importGltfFromFile(std::string_view filePath,
                                                          const GltfImportOptions& options = {});

/// Imports a GLB (or embedded glTF) asset from an in-memory byte buffer.
[[nodiscard]] Result<GltfImportResult> importGltfFromMemory(
    ByteSpan bytes, const GltfImportOptions& options = {});

} // namespace cyprisme
