#include "cyprisme/Cyprisme.h"
#include "detail/CpuPolicy.h"
#include "simd/SimdDispatch.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuPositionQuantized>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuPositionQuantized21>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuPositionFloat4>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuVertexAttribQuantized>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuMeshlet>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuMeshletBounds>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuClusterGroup>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuDagNode>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuSkinWeights>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuSkinWeights8>);
static_assert(std::is_trivially_copyable_v<cyprisme::gpu::GpuMeshletSkinInfo>);

static_assert(offsetof(cyprisme::gpu::GpuMeshlet, vertexOffset) == 0);
static_assert(offsetof(cyprisme::gpu::GpuMeshlet, boundingSphere) == 16);
static_assert(offsetof(cyprisme::gpu::GpuMeshlet, normalCone) == 32);
static_assert(offsetof(cyprisme::gpu::GpuMeshlet, materialIndex) == 48);
static_assert(offsetof(cyprisme::gpu::GpuClusterGroup, boundingSphere) == 0);
static_assert(offsetof(cyprisme::gpu::GpuClusterGroup, groupError) == 16);
static_assert(offsetof(cyprisme::gpu::GpuClusterGroup, clusterCount) == 32);
static_assert(offsetof(cyprisme::gpu::GpuClusterGroup, aabbMinPad) == 48);
static_assert(offsetof(cyprisme::gpu::GpuDagNode, boundingSphere) == 0);
static_assert(offsetof(cyprisme::gpu::GpuDagNode, parentBoundingSphere) == 16);
static_assert(offsetof(cyprisme::gpu::GpuDagNode, error) == 32);
static_assert(offsetof(cyprisme::gpu::GpuDagNode, groupIndex) == 48);
static_assert(offsetof(cyprisme::gpu::GpuMeshletSkinInfo, envelopeSphere) == 16);

namespace {

int gFailures = 0;

void check(bool condition, const char* expr, int line) {
    if (!condition) {
        std::fprintf(stderr, "[FAIL] Contracts.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

void testVersionAndTypes() {
    const auto v = cyprisme::libraryVersion();
    CYPRISME_CHECK(v.major == CYPRISME_VERSION_MAJOR);
    CYPRISME_CHECK(v.minor == CYPRISME_VERSION_MINOR);
    CYPRISME_CHECK(v.formatMajor == 1);
    CYPRISME_CHECK(std::strcmp(cyprisme::versionString(), "0.3.0") == 0);

    cyprisme::MeshletId invalidId{};
    CYPRISME_CHECK(!invalidId.valid());
    cyprisme::MeshletId validId{42u};
    CYPRISME_CHECK(validId.valid());
    CYPRISME_CHECK(validId.value == 42u);

    auto flags = cyprisme::SurfaceFlags::DefaultOpaque;
    CYPRISME_CHECK(cyprisme::hasFlag(flags, cyprisme::SurfaceFlags::Opaque));
    CYPRISME_CHECK(cyprisme::hasFlag(flags, cyprisme::SurfaceFlags::BlocksCollision));
    CYPRISME_CHECK(cyprisme::hasFlag(flags, cyprisme::SurfaceFlags::BlocksVisibility));
    CYPRISME_CHECK(!cyprisme::hasFlag(flags, cyprisme::SurfaceFlags::AlphaTested));

    flags |= cyprisme::SurfaceFlags::DoubleSided;
    CYPRISME_CHECK(cyprisme::hasFlag(flags, cyprisme::SurfaceFlags::DoubleSided));

    CYPRISME_CHECK(cyprisme::makeFourCC('C', 'P', 'H', 'Y') == 0x59485043u);
}

void testStatusAndResult() {
    const auto ok = cyprisme::Status::ok();
    CYPRISME_CHECK(ok.isOk());
    CYPRISME_CHECK(static_cast<bool>(ok));

    const auto err = cyprisme::Status::error(cyprisme::StatusCode::CorruptData, "bad magic");
    CYPRISME_CHECK(!err.isOk());
    CYPRISME_CHECK(err.code == cyprisme::StatusCode::CorruptData);
    CYPRISME_CHECK(err.message == "bad magic");

    cyprisme::Result<int> rVal(123);
    CYPRISME_CHECK(rVal.hasValue());
    CYPRISME_CHECK(rVal.value() == 123);
    CYPRISME_CHECK(rVal.code() == cyprisme::StatusCode::Ok);

    auto rErr = cyprisme::Result<int>::error(cyprisme::StatusCode::NotFound, "missing");
    CYPRISME_CHECK(!rErr.hasValue());
    CYPRISME_CHECK(rErr.code() == cyprisme::StatusCode::NotFound);
    CYPRISME_CHECK(rErr.status().message == "missing");
}

void testDeterministicHash() {
    // Official XXH64 test vectors (seed 0)
    const std::uint64_t hEmpty = cyprisme::hash64("", 0, 0);
    CYPRISME_CHECK(hEmpty == 0xEF46DB3751D8E999ull);

    const std::string text = "Cyprisme geometry library 2026 deterministic XXH64 payload check!";
    const std::uint64_t oneShot = cyprisme::hash64(text, 0x123456789ABCDEF0ull);

    cyprisme::Hasher64 stream(0x123456789ABCDEF0ull);
    stream.update(text.data(), 7);
    stream.update(text.data() + 7, 33);
    stream.update(text.data() + 40, text.size() - 40);
    const std::uint64_t streamed = stream.finalize();

    CYPRISME_CHECK(oneShot == streamed);
    CYPRISME_CHECK(oneShot != cyprisme::hash64(text, 0));
}

void testMemoryArena() {
    CYPRISME_CHECK(cyprisme::isPowerOfTwo(64));
    CYPRISME_CHECK(!cyprisme::isPowerOfTwo(48));
    CYPRISME_CHECK(cyprisme::alignUp(17, 16) == 32);

    cyprisme::LinearArena arena(4096, 64);
    CYPRISME_CHECK(arena.capacityBytes() == 4096);

    auto a = arena.allocate<float>(13, 32);
    CYPRISME_CHECK(a.size() == 13);
    CYPRISME_CHECK(cyprisme::isAligned(a.data(), 32));

    auto b = arena.allocate<std::uint64_t>(16, 64);
    CYPRISME_CHECK(b.size() == 16);
    CYPRISME_CHECK(cyprisme::isAligned(b.data(), 64));

    const std::size_t usedBeforeReset = arena.usedBytes();
    CYPRISME_CHECK(usedBeforeReset > 0);
    arena.reset();
    CYPRISME_CHECK(arena.usedBytes() == 0);
    auto c = arena.allocate<float>(13, 32);
    CYPRISME_CHECK(c.data() == a.data());
}

void testCpuDetectionAndSimdParity() {
    const auto cpu = cyprisme::detectCpuFeatures();
    const auto built = cyprisme::compiledBackends();
    const auto active = cyprisme::resolveBackend(cyprisme::CpuBackend::automatic);

    CYPRISME_CHECK(cyprisme::isBackendAvailable(cyprisme::CpuBackend::scalar));
    CYPRISME_CHECK(cyprisme::resolveBackend(cyprisme::CpuBackend::scalar) ==
                   cyprisme::CpuBackend::scalar);
    CYPRISME_CHECK(std::strcmp(cyprisme::backendName(active), "unknown") != 0);

    // Policy unit test: verify OS XSAVE gating for AVX2 / AVX-512
    cyprisme::detail::X86Snapshot fake{};
    fake.maxLeaf = 7;
    fake.leaf1edx = 1u << 26u;
    fake.leaf1ecx = (1u << 26u) | (1u << 27u) | (1u << 28u);
    fake.leaf7ebx = (1u << 5u) | (1u << 16u) | (1u << 17u) | (1u << 28u) | (1u << 30u) | (1u << 31u);
    fake.xcr0 = 0u; // OS did not enable YMM/ZMM state
    const auto decodedNoOs = cyprisme::detail::decodeX86(fake);
    CYPRISME_CHECK(decodedNoOs.sse2);
    CYPRISME_CHECK(!decodedNoOs.avx2);
    CYPRISME_CHECK(!decodedNoOs.avx512);

    fake.xcr0 = 0xE6u;
    const auto decodedFull = cyprisme::detail::decodeX86(fake);
    CYPRISME_CHECK(decodedFull.avx2);
    CYPRISME_CHECK(decodedFull.avx512);

    // Parity test between Scalar and all available SIMD backends
    constexpr std::size_t kCount = 259; // non-multiple of 4/8/16 to test tail handling
    std::vector<float> xs(kCount), ys(kCount), zs(kCount);
    for (std::size_t i = 0; i < kCount; ++i) {
        const float t = static_cast<float>(i) * 0.37f;
        xs[i] = std::sin(t) * 100.0f - 17.25f;
        ys[i] = std::cos(t * 1.3f) * 250.0f + 42.5f;
        zs[i] = std::sin(t * 0.7f + 0.5f) * 50.0f;
    }

    float refMin[3]{}, refMax[3]{};
    cyprisme::simd::pointBoundsSoaScalar(xs.data(), ys.data(), zs.data(), kCount, refMin, refMax);

    const cyprisme::CpuBackend candidates[] = {
        cyprisme::CpuBackend::scalar,
        cyprisme::CpuBackend::sse2,
        cyprisme::CpuBackend::avx2,
        cyprisme::CpuBackend::avx512,
        cyprisme::CpuBackend::neon,
    };

    for (const auto backend : candidates) {
        if (!cyprisme::isBackendAvailable(backend)) {
            continue;
        }
        const auto table = cyprisme::simd::getKernelTable(backend);
        CYPRISME_CHECK(table.pointBoundsSoa != nullptr);
        float bMin[3]{}, bMax[3]{};
        table.pointBoundsSoa(xs.data(), ys.data(), zs.data(), kCount, bMin, bMax);
        for (int axis = 0; axis < 3; ++axis) {
            CYPRISME_CHECK(bMin[axis] == refMin[axis]);
            CYPRISME_CHECK(bMax[axis] == refMax[axis]);
        }
    }

    std::printf("[INFO] Host arch=%d, active backend=%s (built: sse2=%d avx2=%d avx512=%d neon=%d)\n",
                static_cast<int>(cpu.architecture), cyprisme::backendName(active),
                static_cast<int>(built.sse2), static_cast<int>(built.avx2),
                static_cast<int>(built.avx512), static_cast<int>(built.neon));
}

} // namespace

int main() {
    testVersionAndTypes();
    testStatusAndResult();
    testDeterministicHash();
    testMemoryArena();
    testCpuDetectionAndSimdParity();

    if (gFailures != 0) {
        std::fprintf(stderr, "Contracts FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("Contracts PASSED\n");
    return 0;
}
