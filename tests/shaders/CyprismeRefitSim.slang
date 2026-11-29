// Test-only entry point: runs the reference refit + normal cone helpers of CyprismeRefit.slang
// on every meshlet of a page (compiled to C++ by slangc for the CPU shader simulation test).

#include "CyprismeRefit.slang"

using namespace cyprisme::gpu;

struct RefitSimResources {
    StructuredBuffer<GpuMeshlet> meshlets;
    StructuredBuffer<uint> meshletVertices;
    StructuredBuffer<uint> meshletTriangles; // 8-bit indices packed 4 per uint
    StructuredBuffer<float4> deformedPositions;
    RWStructuredBuffer<GpuMeshletBounds> outBounds;
};

ParameterBlock<RefitSimResources> gRefit;

[shader("compute")]
[numthreads(64, 1, 1)]
void cyprismeRefitSim(uint3 tid: SV_DispatchThreadID) {
    uint count;
    uint stride;
    gRefit.meshlets.GetDimensions(count, stride);
    if (tid.x >= count) {
        return;
    }
    gRefit.outBounds[tid.x] = computeMeshletBoundsAndConeFromPositions(
        gRefit.meshlets[tid.x], gRefit.meshletVertices, gRefit.meshletTriangles,
        gRefit.deformedPositions);
}
