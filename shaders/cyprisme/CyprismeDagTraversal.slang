// Cyprisme reference Slang top-down Cluster DAG traversal (`DagTraversal` section data).
//
// Same selection as the CPU `selectDagCut` hierarchical path (and therefore as the flat
// `isDagNodeInCut` evaluation of every node), but the GPU only touches the groups that are too
// coarse for the view and their children.
//
// Wavefront scheme (no persistent threads, no forward-progress assumption):
//   1. clear:     `cyprismeDagTraversalBegin`      (1 thread)  resets counters, args for pass 1.
//   2. roots:     `cyprismeDagTraverseRoots`       (ceil(rootCount / 64) groups).
//   3. for pass = 0 .. maxLodLevel:
//        `cyprismeDagPrepareNextPass` (1 thread, parity = pass & 1) then
//        `cyprismeDagTraverseGroups`  (DispatchIndirect on `indirectArgs`, parity = pass & 1).
//      A pass with an empty input queue dispatches 0 groups, so the host may always record
//      maxLodLevel + 1 passes (each opened group is one LOD finer than its parent cluster).
// Insert a UAV barrier between consecutive dispatches.
//
// Host data (all from `CyprismeAsset`, uploaded verbatim):
//   nodes              = dagNodes                       (GpuDagNode, 64 B)
//   groups             = dagGroups                      (GpuClusterGroup, 64 B)
//   nodeCreatedByGroup = dagTraversal.nodeCreatedByGroup (uint)
//   groupCullSpheres   = dagTraversal.groupCullSpheres  (BoundingSphere = float4 xyz/r, 16 B)
//   groupVisitStamp    = uint[groupCount], zero-initialized once; `frameStamp` must be non-zero
//                        and change every traversal (wraparound: clear the buffer).
//   residentPageBits   = 1 bit per page (bit set = resident); ignored when residencyEnabled == 0.
//   openableGroupBits  = 1 bit per group, from `cyprisme::computeOpenableGroups` for the same
//                        residency (both are uploaded when pages arrive or leave); ignored when
//                        residencyEnabled == 0. A group that is too coarse but not openable keeps
//                        its coarse clusters on screen, and the pages it lacks are requested.
//   neededPagePriorities = one uint per page, cleared by the host every frame. Afterwards, for the pages
//                        the view needs, in memory or not: the bits of the projected error (a float, in
//                        pixels) that stays on screen without the page; 0 for the others. Read back as
//                        floats, they are the `pagePriorities` of `PageStreamer::planFrame`. Those in
//                        memory are its `usedPages`; the others are in requestedPages, in any order.

#include "CyprismeCulling.slang"

namespace cyprisme {
namespace gpu {

struct GpuSelectedCluster {
    uint pageIndex;
    uint localMeshletIndex;
    uint dagNodeIndex;
    uint lodLevel;
};

struct GpuDagTraversalConstants {
    GpuDagViewParams view;
    GpuFrustumPlanes frustum;
    uint rootNodeStart;
    uint nodeCount;
    uint groupCount;
    uint frameStamp;
    uint queueCapacity;    // per queue (2 queues); >= groupCount is always enough
    uint selectedCapacity; // >= nodeCount is always enough
    uint requestedCapacity;
    uint residencyEnabled;
    uint parity;           // pass & 1 for PrepareNextPass / TraverseGroups
    uint pad0;
    uint pad1;
    uint pad2;
};

} // namespace gpu
} // namespace cyprisme

// Bindings (global scope so they are visible to the entry points).
struct DagTraversalResources {
    StructuredBuffer<cyprisme::gpu::GpuDagNode> nodes;
    StructuredBuffer<cyprisme::gpu::GpuClusterGroup> groups;
    StructuredBuffer<uint> nodeCreatedByGroup;
    StructuredBuffer<float4> groupCullSpheres;
    StructuredBuffer<uint> residentPageBits;
    RWStructuredBuffer<uint> groupVisitStamp;
    RWStructuredBuffer<uint> groupQueues; // 2 * queueCapacity
    RWStructuredBuffer<uint> counters;    // [queue0, queue1, selected, requested]
    RWStructuredBuffer<uint> indirectArgs; // DispatchIndirect (x, y, z) for TraverseGroups
    RWStructuredBuffer<cyprisme::gpu::GpuSelectedCluster> selected;
    RWStructuredBuffer<uint> neededPagePriorities;
    RWStructuredBuffer<uint> requestedPages;
    StructuredBuffer<uint> openableGroupBits;
};

ParameterBlock<DagTraversalResources> gDag;
ConstantBuffer<cyprisme::gpu::GpuDagTraversalConstants> gDagConstants;

namespace cyprisme {
namespace gpu {

static const uint kInvalidIndex = 0xFFFFFFFFu;
static const uint kCounterQueue0 = 0u;
static const uint kCounterQueue1 = 1u;
static const uint kCounterSelected = 2u;
static const uint kCounterRequested = 3u;
static const uint kTraversalGroupSize = 64u;
/// Priority of the page of a root cluster, for which nothing can stand: the largest float.
static const uint kRootPriority = 0x7F7FFFFFu;

// Atomics: Interlocked* on GPU targets; on the `cpp` target (used to run this exact code in the
// CPU validation test, one thread at a time) the sequential equivalent.
uint cypAtomicAdd(RWStructuredBuffer<uint> buf, uint i, uint value) {
    __target_switch {
    case cpp:
        uint old = buf[i];
        buf[i] = old + value;
        return old;
    default:
        uint previous;
        InterlockedAdd(buf[i], value, previous);
        return previous;
    }
}

uint cypAtomicMax(RWStructuredBuffer<uint> buf, uint i, uint value) {
    __target_switch {
    case cpp:
        uint old = buf[i];
        buf[i] = max(old, value);
        return old;
    default:
        uint previous;
        InterlockedMax(buf[i], value, previous);
        return previous;
    }
}

uint cypAtomicExchange(RWStructuredBuffer<uint> buf, uint i, uint value) {
    __target_switch {
    case cpp:
        uint old = buf[i];
        buf[i] = value;
        return old;
    default:
        uint previous;
        InterlockedExchange(buf[i], value, previous);
        return previous;
    }
}

bool isPageResident(uint pageIndex) {
    if (gDagConstants.residencyEnabled == 0u) {
        return true;
    }
    return (gDag.residentPageBits[pageIndex >> 5u] & (1u << (pageIndex & 31u))) != 0u;
}

/// Group `g` can be opened with the pages in memory: neither hole nor crack.
bool isGroupOpenable(uint g) {
    if (gDagConstants.residencyEnabled == 0u) {
        return true;
    }
    return (gDag.openableGroupBits[g >> 5u] & (1u << (g & 31u))) != 0u;
}

/// The view needs this page: its priority is recorded (the bits of a positive float, which compare as it
/// does; not 0), and it is requested once if it is not `resident`.
void needPage(uint pageIndex, bool resident, uint priority) {
    if (gDagConstants.residencyEnabled == 0u || gDag.neededPagePriorities[pageIndex] >= priority) {
        return; // already recorded: no atomic for the other clusters of the group
    }
    uint previous = cypAtomicMax(gDag.neededPagePriorities, pageIndex, priority);
    if (!resident && previous == 0u) {
        uint slot = cypAtomicAdd(gDag.counters, kCounterRequested, 1u);
        if (slot < gDagConstants.requestedCapacity) {
            gDag.requestedPages[slot] = pageIndex;
        }
    }
}

/// Opens group `g` at most once per traversal (stamp), appending it to the output queue.
void openGroup(uint g, uint outQueue) {
    if (g >= gDagConstants.groupCount) {
        return;
    }
    uint previous = cypAtomicExchange(gDag.groupVisitStamp, g, gDagConstants.frameStamp);
    if (previous == gDagConstants.frameStamp) {
        return;
    }
    uint slot = cypAtomicAdd(gDag.counters, outQueue, 1u);
    if (slot < gDagConstants.queueCapacity) {
        gDag.groupQueues[outQueue * gDagConstants.queueCapacity + slot] = g;
    }
}

/// Cut predicate for one node, reached from the group that contains it (or a root node): the view
/// needs it, and its page with it. Too coarse -> its creating group is visited,
/// and stands for it when it can be opened. Else it is emitted, if the group it was reached from is
/// opened (`drawable`). `priority`: the projected error of that group, see `needPage`. Same cut as
/// `isDagNodeInResidentCut` on every node.
void visitDagNode(uint ni, bool drawable, uint priority, uint outQueue) {
    GpuDagNode node = gDag.nodes[ni];
    bool resident = isPageResident(node.pageIndex);
    needPage(node.pageIndex, resident, priority);
    uint below = gDag.nodeCreatedByGroup[ni];
    float selfErr = computeProjectedErrorPixelsGpu(node.boundingSphere, node.error,
                                                   gDagConstants.view);
    if (below < gDagConstants.groupCount && !(selfErr <= gDagConstants.view.maxErrorPixels)) {
        openGroup(below, outQueue);
        if (isGroupOpenable(below)) {
            return;
        }
    }
    if (!drawable || !resident) {
        return;
    }
    uint slot = cypAtomicAdd(gDag.counters, kCounterSelected, 1u);
    if (slot < gDagConstants.selectedCapacity) {
        GpuSelectedCluster c;
        c.pageIndex = node.pageIndex;
        c.localMeshletIndex = node.childOffset;
        c.dagNodeIndex = ni;
        c.lodLevel = node.lodLevel;
        gDag.selected[slot] = c;
    }
    // Per-meshlet frustum/cone culling of the selection: `isMeshletBoundsVisible` on the page
    // meshlet bounds, in the consumer's draw-preparation pass.
}

} // namespace gpu
} // namespace cyprisme

// Entry points (global scope).
using namespace cyprisme::gpu;

[shader("compute")]
[numthreads(1, 1, 1)]
void cyprismeDagTraversalBegin() {
    gDag.counters[kCounterQueue0] = 0u;
    gDag.counters[kCounterQueue1] = 0u;
    gDag.counters[kCounterSelected] = 0u;
    gDag.counters[kCounterRequested] = 0u;
    gDag.indirectArgs[0] = 0u;
    gDag.indirectArgs[1] = 1u;
    gDag.indirectArgs[2] = 1u;
}

/// Roots write into queue 0 (read by pass 0).
[shader("compute")]
[numthreads(64, 1, 1)]
void cyprismeDagTraverseRoots(uint3 tid: SV_DispatchThreadID) {
    uint ni = gDagConstants.rootNodeStart + tid.x;
    if (ni < gDagConstants.nodeCount) {
        visitDagNode(ni, true, kRootPriority, kCounterQueue0);
    }
}

/// Before pass `p` (parity = p & 1): sizes the indirect dispatch from the input queue and resets
/// the output queue, which is the previous pass's input.
[shader("compute")]
[numthreads(1, 1, 1)]
void cyprismeDagPrepareNextPass() {
    uint inQueue = gDagConstants.parity;
    uint outQueue = 1u - inQueue;
    uint count = min(gDag.counters[inQueue], gDagConstants.queueCapacity);
    gDag.counters[inQueue] = count;
    gDag.counters[outQueue] = 0u;
    gDag.indirectArgs[0] = (count + kTraversalGroupSize - 1u) / kTraversalGroupSize;
    gDag.indirectArgs[1] = 1u;
    gDag.indirectArgs[2] = 1u;
}

/// One thread per visited group: subtree frustum cull, then visit its children (drawn only when the
/// group can be opened, visited anyway for their page requests).
[shader("compute")]
[numthreads(64, 1, 1)]
void cyprismeDagTraverseGroups(uint3 tid: SV_DispatchThreadID) {
    uint inQueue = gDagConstants.parity;
    uint outQueue = 1u - inQueue;
    if (tid.x >= gDag.counters[inQueue]) {
        return;
    }
    uint g = gDag.groupQueues[inQueue * gDagConstants.queueCapacity + tid.x];
    if (gDagConstants.view.enableFrustumCull != 0u &&
        !intersectsFrustumSphere(gDagConstants.frustum, gDag.groupCullSpheres[g])) {
        return; // every meshlet below is outside the frustum
    }
    GpuClusterGroup grp = gDag.groups[g];
    uint begin = min(grp.clusterStart, gDagConstants.rootNodeStart);
    uint end = begin + min(grp.clusterCount, gDagConstants.rootNodeStart - begin);
    bool drawable = isGroupOpenable(g);
    float error = computeProjectedErrorPixelsGpu(grp.boundingSphere, grp.groupError, gDagConstants.view);
    uint priority = max(asuint(error), 1u);
    for (uint ni = begin; ni < end; ++ni) {
        visitDagNode(ni, drawable, priority, outQueue);
    }
}
