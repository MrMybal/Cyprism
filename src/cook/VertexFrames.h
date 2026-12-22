#pragma once

#include "cyprisme/cook/CookJobs.h"
#include "cyprisme/cook/MeshCleaner.h"

#include <span>
#include <vector>

/// Normals and tangents generated for a RawMesh: by `cleanMesh` when a whole stream is missing, by
/// the glTF importer when some parts of a mesh have it and others do not.
namespace cyprisme::cookdetail {

/// Appends a copy of vertex `sources[i]` for every `i`: every stream, and the morph deltas.
void duplicateVertices(RawMesh& m, const std::vector<u32>& sources);

/// Generates `m.normals`: at each vertex, the normals of its triangles weighted by their areas. Where an
/// edge is sharper than `creaseAngleRadians` (angle between the normals of its two triangles), the vertex
/// is duplicated and each side has its own; from pi on, no edge is. Same result for any number of workers.
/// Returns the vertices copied by `duplicateVertices`, in the order of the copies.
std::vector<u32> generateVertexNormals(RawMesh& m, float creaseAngleRadians, ICookJobs* jobs, u32 workers);

/// Generates `m.tangents` from the corner tangents (positions, normals and uv0 are needed). The corners
/// of a vertex that agree share its tangent (their sum); when they do not (UV mapping of the other sign,
/// or tangent on the other side: a mirrored seam), the vertex is duplicated, one copy for each tangent.
/// The corners are taken in index order: same result for any number of workers.
/// Returns the vertices copied by `duplicateVertices`, in the order of the copies.
std::vector<u32> generateVertexTangents(RawMesh& m, ICookJobs* jobs, u32 workers);

/// A range of vertices of a RawMesh, only used by its range of triangles.
struct MeshPart {
    u32 firstVertex = 0;
    u32 vertexCount = 0;
    u32 firstIndex = 0;
    u32 indexCount = 0;
    bool hasNormals = false;
    bool hasTangents = false;
};

/// When `m` has normals (tangents), generates those of the parts that have none, as if each were alone.
/// Vertices may be added at the end of `m` (see `generateVertexNormals` and `generateVertexTangents`).
void completePartFrames(RawMesh& m, std::span<const MeshPart> parts, float creaseAngleRadians);

} // namespace cyprisme::cookdetail
