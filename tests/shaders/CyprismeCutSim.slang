// Test-only entry point: evaluates the flat cut predicates of CyprismeCulling.slang on every DAG
// node (compiled to C++ by slangc for the CPU shader simulation test).

#include "CyprismeCulling.slang"

using namespace cyprisme::gpu;

struct CutSimResources {
    StructuredBuffer<GpuDagNode> nodes;
    StructuredBuffer<uint> nodeCreatedByGroup;
    StructuredBuffer<uint> openableGroupBits;
    RWStructuredBuffer<uint> inIdealCut;
    RWStructuredBuffer<uint> inResidentCut;
};

struct CutSimConstants {
    GpuDagViewParams view;
    uint groupCount;
};

ParameterBlock<CutSimResources> gCut;
ConstantBuffer<CutSimConstants> gCutConstants;

bool openable(uint g) {
    return (gCut.openableGroupBits[g >> 5u] & (1u << (g & 31u))) != 0u;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cyprismeCutSim(uint3 tid: SV_DispatchThreadID) {
    uint count;
    uint stride;
    gCut.nodes.GetDimensions(count, stride);
    if (tid.x >= count) {
        return;
    }
    GpuDagNode node = gCut.nodes[tid.x];
    uint above = node.groupIndex;
    uint below = gCut.nodeCreatedByGroup[tid.x];
    bool aboveOpenable = true;
    if (above < gCutConstants.groupCount) {
        aboveOpenable = openable(above);
    }
    bool belowOpenable = false;
    if (below < gCutConstants.groupCount) {
        belowOpenable = openable(below);
    }
    gCut.inIdealCut[tid.x] = isDagNodeInCut(node, gCutConstants.view) ? 1u : 0u;
    gCut.inResidentCut[tid.x] =
        isDagNodeInResidentCut(node, aboveOpenable, belowOpenable, gCutConstants.view) ? 1u : 0u;
}
