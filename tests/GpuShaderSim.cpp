// Runs the reference Slang shaders on the CPU: slangc compiles them with `-target cpp` at build time
// (the exact GPU source), and this test checks them against the C++ runtime:
// - CyprismeDagTraversal.slang, dispatch by dispatch, against `selectDagCut`;
// - the flat predicates of CyprismeCulling.slang (tests/shaders/CyprismeCutSim.slang), likewise;
// - CyprismeRefit.slang (bounds + normal cone, via tests/shaders/CyprismeRefitSim.slang) against
//   `refitMeshletBounds(..., recomputeNormalCones = true)`.
// Built only when slangc is available (CYPRISME_SLANGC).
#include "slang-cpp-prelude.h"

namespace kBegin {
#include "cyprismeDagTraversalBegin.cpp"
}
namespace kRoots {
#include "cyprismeDagTraverseRoots.cpp"
}
namespace kPrep {
#include "cyprismeDagPrepareNextPass.cpp"
}
namespace kGroups {
#include "cyprismeDagTraverseGroups.cpp"
}
namespace kRefit {
#include "cyprismeRefitSim.cpp"
}
namespace kCut {
#include "cyprismeCutSim.cpp"
}

#include "TestMeshes.h"
#include "cyprisme/Cyprisme.h"
#include "cyprisme/cook/Cooker.h"
#include "cyprisme/cook/Writer.h"
#include "cyprisme/runtime/DynamicRefit.h"

#include <cyskalyr/core/Math.h>
#include <cmath>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace cyprisme;
namespace K = kGroups;

static int gFail = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++gFail; } } while (0)

static_assert(sizeof(K::cyprisme_gpu_GpuDagNode_0) == sizeof(gpu::GpuDagNode));
static_assert(sizeof(K::cyprisme_gpu_GpuClusterGroup_0) == sizeof(gpu::GpuClusterGroup));
static_assert(sizeof(Vector<float, 4>) == sizeof(cyskalyr::Sphere));

template <typename T, typename S>
static T* asT(std::vector<S>& v) { return reinterpret_cast<T*>(v.data()); }

struct GpuRun {
    std::vector<u32> selected; // dag node indices
    std::vector<u32> requested;
    std::vector<u32> used; // needed and in memory
    std::vector<float> priorities; // by page
    u32 passes = 0;
};

static GpuRun runGpu(const CyprismeAsset& a, const DagViewParams& v, const std::vector<u8>* mask,
                     u32 frameStamp, std::vector<u32>& stamps) {
    const u32 nodeCount = (u32)a.dagNodes.size(), groupCount = (u32)a.dagGroups.size();
    const u32 pageCount = (u32)a.pageTable.size();
    std::vector<gpu::GpuDagNode> nodes = a.dagNodes;
    std::vector<gpu::GpuClusterGroup> groups = a.dagGroups;
    std::vector<u32> createdBy = a.dagTraversal.nodeCreatedByGroup;
    std::vector<cyskalyr::Sphere> spheres = a.dagTraversal.groupCullSpheres;
    std::vector<u32> resident((pageCount + 31) / 32, 0u);
    for (u32 p = 0; p < pageCount; ++p)
        if (!mask || (*mask)[p]) resident[p >> 5] |= 1u << (p & 31);
    std::vector<u32> openable;
    computeOpenableGroups(a, mask ? std::span<const u8>(*mask) : std::span<const u8>(), openable);
    const u32 qcap = std::max(groupCount, 1u);
    std::vector<u32> queues(2 * qcap), counters(4), args(3);
    std::vector<K::cyprisme_gpu_GpuSelectedCluster_0> sel(nodeCount);
    std::vector<u32> needed(pageCount, 0u), req(pageCount);

    K::DagTraversalResources_0 res{};
    res.nodes_0 = {asT<K::cyprisme_gpu_GpuDagNode_0>(nodes), nodes.size()};
    res.groups_0 = {asT<K::cyprisme_gpu_GpuClusterGroup_0>(groups), groups.size()};
    res.nodeCreatedByGroup_0 = {createdBy.data(), createdBy.size()};
    res.groupCullSpheres_0 = {asT<Vector<float, 4>>(spheres), spheres.size()};
    res.residentPageBits_0 = {resident.data(), resident.size()};
    res.groupVisitStamp_0 = {stamps.data(), stamps.size()};
    res.groupQueues_0 = {queues.data(), queues.size()};
    res.counters_0 = {counters.data(), counters.size()};
    res.indirectArgs_0 = {args.data(), args.size()};
    res.selected_0 = {sel.data(), sel.size()};
    res.neededPagePriorities_0 = {needed.data(), needed.size()};
    res.requestedPages_0 = {req.data(), req.size()};
    res.openableGroupBits_0 = {openable.data(), openable.size()};

    K::cyprisme_gpu_GpuDagTraversalConstants_0 c{};
    c.view_0.cameraLocalPos_0 = Vector<float, 3>{v.cameraLocalPos.x, v.cameraLocalPos.y, v.cameraLocalPos.z};
    c.view_0.projectionScale_0 = v.projectionScale;
    c.view_0.maxErrorPixels_0 = v.maxErrorPixels;
    c.view_0.nearDistance_0 = v.nearDistance;
    c.view_0.enableFrustumCull_0 = v.enableFrustumCull ? 1u : 0u;
    c.view_0.enableConeCull_0 = 0u;
    for (int i = 0; i < 6; ++i)
        c.frustum_0.planes_0[i] = Vector<float, 4>{v.frustum.planes[i].normal.x, v.frustum.planes[i].normal.y,
                                                   v.frustum.planes[i].normal.z, v.frustum.planes[i].d};
    c.rootNodeStart_0 = a.dagTraversal.rootNodeStart;
    c.nodeCount_0 = nodeCount;
    c.groupCount_0 = groupCount;
    c.frameStamp_0 = frameStamp;
    c.queueCapacity_0 = qcap;
    c.selectedCapacity_0 = nodeCount;
    c.requestedCapacity_0 = pageCount;
    c.residencyEnabled_0 = mask ? 1u : 0u;

    K::GlobalParams_0 gp{&res, &c};
    const auto dispatch = [&](auto fn, u32 groupsX) {
        ComputeVaryingInput vi{};
        vi.startGroupID = {0, 0, 0};
        vi.endGroupID = {groupsX, 1, 1};
        fn(&vi, nullptr, &gp);
    };
    dispatch(kBegin::cyprismeDagTraversalBegin, 1);
    const u32 rootCount = nodeCount - a.dagTraversal.rootNodeStart;
    dispatch(kRoots::cyprismeDagTraverseRoots, (rootCount + 63) / 64);
    GpuRun out{};
    for (u32 pass = 0; pass <= a.maxLodLevel + 1u; ++pass) {
        c.parity_0 = pass & 1u;
        dispatch(kPrep::cyprismeDagPrepareNextPass, 1);
        if (args[0] != 0u) out.passes = pass + 1;
        dispatch(kGroups::cyprismeDagTraverseGroups, args[0]);
    }
    // After the last pass the output queue must be empty (DAG depth bound).
    CHECK(counters[(a.maxLodLevel + 1u + 1u) & 1u] == 0u);
    for (u32 i = 0; i < std::min(counters[2], nodeCount); ++i) out.selected.push_back(sel[i].dagNodeIndex_0);
    for (u32 i = 0; i < std::min(counters[3], pageCount); ++i) out.requested.push_back(req[i]);
    for (u32 p = 0; p < pageCount; ++p)
        if (needed[p] != 0u && ((resident[p >> 5] >> (p & 31)) & 1u)) out.used.push_back(p);
    out.priorities.resize(pageCount);
    std::memcpy(out.priorities.data(), needed.data(), pageCount * sizeof(float));
    std::sort(out.selected.begin(), out.selected.end());
    std::sort(out.requested.begin(), out.requested.end());
    return out;
}

static std::vector<u32> cpuSel(const CyprismeAsset& a, DagViewParams v, const std::vector<u8>* mask,
                               std::vector<u32>* requested, std::vector<u32>* used = nullptr,
                               std::vector<float>* priorities = nullptr) {
    DagSelectionScratch s;
    s.reserveForAsset(a);
    if (mask) {
        v.residentPageMask = mask->data();
        v.residentPageMaskSize = (u32)mask->size();
    }
    selectDagCut(a, v, s);
    std::vector<u32> r;
    for (auto& x : s.selectedClusters) r.push_back(x.dagNodeIndex);
    std::sort(r.begin(), r.end());
    if (requested) {
        requested->assign(s.requestedPages.begin(), s.requestedPages.end());
        std::sort(requested->begin(), requested->end());
    }
    if (used) {
        used->assign(s.usedPages.begin(), s.usedPages.end());
        std::sort(used->begin(), used->end());
    }
    if (priorities) *priorities = s.pagePriorities;
    return r;
}

/// The nodes the flat predicate keeps: `isDagNodeInResidentCut` with a mask (minus the root clusters
/// of a missing page), `isDagNodeInCut` without.
static std::vector<u32> gpuFlatCut(const CyprismeAsset& a, const DagViewParams& v, const std::vector<u8>* mask) {
    std::vector<gpu::GpuDagNode> nodes = a.dagNodes;
    std::vector<u32> createdBy = a.dagTraversal.nodeCreatedByGroup, openable;
    computeOpenableGroups(a, mask ? std::span<const u8>(*mask) : std::span<const u8>(), openable);
    std::vector<u32> ideal(nodes.size()), resident(nodes.size());
    kCut::CutSimResources_0 r{};
    r.nodes_0 = {reinterpret_cast<kCut::cyprisme_gpu_GpuDagNode_0*>(nodes.data()), nodes.size()};
    r.nodeCreatedByGroup_0 = {createdBy.data(), createdBy.size()};
    r.openableGroupBits_0 = {openable.data(), openable.size()};
    r.inIdealCut_0 = {ideal.data(), ideal.size()};
    r.inResidentCut_0 = {resident.data(), resident.size()};
    kCut::CutSimConstants_0 c{};
    c.view_0.cameraLocalPos_0 = Vector<float, 3>{v.cameraLocalPos.x, v.cameraLocalPos.y, v.cameraLocalPos.z};
    c.view_0.projectionScale_0 = v.projectionScale;
    c.view_0.maxErrorPixels_0 = v.maxErrorPixels;
    c.view_0.nearDistance_0 = v.nearDistance;
    c.groupCount_0 = (u32)a.dagGroups.size();
    kCut::GlobalParams_0 gp{&r, &c};
    ComputeVaryingInput vi{};
    vi.endGroupID = {static_cast<uint32_t>((nodes.size() + 63u) / 64u), 1, 1};
    kCut::cyprismeCutSim(&vi, nullptr, &gp);
    std::vector<u32> out;
    for (u32 n = 0; n < (u32)nodes.size(); ++n)
        if (mask ? resident[n] != 0u && (*mask)[nodes[n].pageIndex] : ideal[n] != 0u) out.push_back(n);
    return out;
}

static void testRefitShader() {
    CookSettings cs{};
    cs.positionQuantization = PositionQuantizationMode::Float32;
    auto ck = cookMesh(testutil::makeTorus(128, 64, 300.0f, 80.0f), cs);
    const auto& asset = ck.value().asset;
    const auto& page = asset.pages[0];
    std::vector<cyskalyr::Vec3> pos(page.vertexCount);
    asset.decodePositions(page, pos);
    for (auto& v : pos) { // twist about the up axis (Z), stretch along X, squash along Z
        const float a = 0.0015f * v.z;
        const float c = cyskalyr::cos(a), sn = cyskalyr::sin(a);
        v = {1.3f * (c * v.x - sn * v.y), c * v.y + sn * v.x, 0.7f * v.z};
    }
    const std::size_t mc = page.meshlets.size();
    std::vector<gpu::GpuMeshletBounds> cpu(mc);
    std::vector<cyskalyr::Aabb> aabbs(mc);
    DynamicRefitScratch scratch;
    refitMeshletBounds(page, pos, cpu, aabbs, scratch, true);

    std::vector<gpu::GpuMeshlet> meshlets = page.meshlets;
    std::vector<u32> verts = page.meshletVertices;
    std::vector<u32> tris((page.meshletTriangles.size() + 3u) / 4u, 0u);
    std::memcpy(tris.data(), page.meshletTriangles.data(), page.meshletTriangles.size());
    std::vector<gpu::Float4> p4(pos.size());
    for (std::size_t i = 0; i < pos.size(); ++i) p4[i] = {pos[i].x, pos[i].y, pos[i].z, 1.0f};
    std::vector<gpu::GpuMeshletBounds> gpuOut(mc);
    kRefit::RefitSimResources_0 r{};
    r.meshlets_0 = {reinterpret_cast<kRefit::cyprisme_gpu_GpuMeshlet_0*>(meshlets.data()), meshlets.size()};
    r.meshletVertices_0 = {verts.data(), verts.size()};
    r.meshletTriangles_0 = {tris.data(), tris.size()};
    r.deformedPositions_0 = {reinterpret_cast<Vector<float, 4>*>(p4.data()), p4.size()};
    r.outBounds_0 = {reinterpret_cast<kRefit::cyprisme_gpu_GpuMeshletBounds_0*>(gpuOut.data()), gpuOut.size()};
    kRefit::GlobalParams_0 gp{&r};
    ComputeVaryingInput vi{};
    vi.endGroupID = {static_cast<uint32_t>((mc + 63u) / 64u), 1, 1};
    kRefit::cyprismeRefitSim(&vi, nullptr, &gp);

    std::size_t enabled = 0;
    for (std::size_t i = 0; i < mc; ++i) {
        const auto& a = cpu[i];
        const auto& b = gpuOut[i];
        const float tol = 1e-4f * std::max(1.0f, a.boundingSphere.w);
        CHECK(std::fabs(a.boundingSphere.x - b.boundingSphere.x) <= tol);
        CHECK(std::fabs(a.boundingSphere.y - b.boundingSphere.y) <= tol);
        CHECK(std::fabs(a.boundingSphere.z - b.boundingSphere.z) <= tol);
        CHECK(std::fabs(a.boundingSphere.w - b.boundingSphere.w) <= tol);
        CHECK(std::fabs(a.normalCone.x - b.normalCone.x) <= 1e-4f);
        CHECK(std::fabs(a.normalCone.y - b.normalCone.y) <= 1e-4f);
        CHECK(std::fabs(a.normalCone.z - b.normalCone.z) <= 1e-4f);
        CHECK(std::fabs(a.normalCone.w - b.normalCone.w) <= 1e-3f);
        enabled += a.normalCone.w < 1.0f ? 1u : 0u;
    }
    CHECK(enabled > 0u);
    std::printf("GpuShaderSim: refit shader matches CPU on %zu meshlets (%zu cones enabled)\n", mc, enabled);
}

int main() {
    testRefitShader();
    struct MC { RawMesh mesh; u32 page; };
    MC cases[] = {{testutil::makeTorus(256, 128, 300.0f, 80.0f), 16u * 1024u},
                  {testutil::makeGrid(128, 128), 8u * 1024u},
                  {testutil::makeUvSphere(64, 96), 32u * 1024u}};
    u32 stamp = 1;
    std::size_t totalSel = 0, maxPasses = 0;
    for (auto& mc : cases) {
        CookSettings cs{};
        cs.buildClusterDag = true;
        cs.targetPageSizeBytes = mc.page;
        auto ck = cookMesh(mc.mesh, cs);
        auto bin = writeCyprismeToMemory(ck.value().asset);
        const auto a = readCyprismeFromMemory(bin.value()).takeValue();
        std::vector<u32> stamps(a.dagGroups.size(), 0u);
        // Residency: two pages out of three, the root page alone, the coarse half of the DAG.
        std::vector<std::vector<u8>> masks(3, std::vector<u8>(a.pageTable.size(), 1u));
        for (std::size_t i = 1; i < a.pageTable.size(); ++i) {
            masks[0][i] = i % 3 != 1 ? 1u : 0u;
            masks[1][i] = 0u;
            masks[2][i] = i < a.pageTable.size() / 2 ? 1u : 0u;
        }
        const cyskalyr::Vec3 cams[] = {{0, 250.0f, 0}, {300, 120.0f, 40.0f}, {0, 1500, 300}, {0, 6000, 800}, {0, 60000, 1000}, {-100, 30.0f, 20.0f}};
        for (const auto& mask : masks)
        for (const auto& cam : cams)
            for (int variant = 0; variant < 8; ++variant) {
                DagViewParams v{};
                v.cameraLocalPos = cam;
                v.projectionScale = 900.0f;
                v.maxErrorPixels = (variant & 1) ? 4.0f : 1.0f;
                const bool useMask = (variant & 2) != 0;
                v.enableFrustumCull = (variant & 4) != 0;
                v.frustum.planes[0] = {{1, 0, 0}, 50.0f};
                v.frustum.planes[1] = {{0, 0, 1}, 200};
                v.frustum.planes[2] = {{0, 0, -1}, 200};
                v.frustum.planes[3] = {{0, 1, 0}, 5000};
                v.frustum.planes[4] = {{0, -1, 0}, 5000};
                v.frustum.planes[5] = {{-1, 0, 0}, 5000};
                const auto g = runGpu(a, v, useMask ? &mask : nullptr, stamp++, stamps);
                maxPasses = std::max<std::size_t>(maxPasses, g.passes);
                std::vector<u32> creq, cused;
                std::vector<float> cprio;
                if (!v.enableFrustumCull) {
                    const auto c = cpuSel(a, v, useMask ? &mask : nullptr, &creq, &cused, &cprio);
                    CHECK(g.selected == c);
                    CHECK(g.requested == creq);
                    CHECK(gpuFlatCut(a, v, useMask ? &mask : nullptr) == c);
                } else {
                    // GPU leaves per-meshlet culling to the draw pass: CPU(frustum) subset of GPU
                    // subset of CPU(no frustum); GPU filtered by meshlet spheres == CPU(frustum).
                    DagViewParams off = v;
                    off.enableFrustumCull = false;
                    const auto cOn = cpuSel(a, v, useMask ? &mask : nullptr, &creq, &cused, &cprio);
                    const auto cOff = cpuSel(a, off, useMask ? &mask : nullptr, nullptr);
                    CHECK(std::includes(g.selected.begin(), g.selected.end(), cOn.begin(), cOn.end()));
                    CHECK(std::includes(cOff.begin(), cOff.end(), g.selected.begin(), g.selected.end()));
                    std::vector<u32> filtered;
                    for (u32 ni : g.selected) {
                        const auto& n = a.dagNodes[ni];
                        const auto* p = a.findResidentPage(n.pageIndex);
                        const auto& m = p->meshlets[n.childOffset];
                        if (cyskalyr::overlaps(v.frustum, cyskalyr::Sphere{{m.boundingSphere.x, m.boundingSphere.y, m.boundingSphere.z}, m.boundingSphere.w}))
                            filtered.push_back(ni);
                    }
                    CHECK(filtered == cOn);
                    CHECK(g.requested == creq);
                }
                CHECK(g.used == cused);
                for (std::size_t p = 0; p < cprio.size(); ++p)
                    CHECK(std::fabs(g.priorities[p] - cprio[p]) <= 1e-5f * cprio[p]);
                totalSel += g.selected.size();
            }
    }
    std::printf("gpusim: %zu selected clusters compared, max %zu group passes, %d failures\n",
                totalSel, maxPasses, gFail);
    return gFail == 0 ? 0 : 1;
}
