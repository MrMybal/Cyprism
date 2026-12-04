// CySkalyr is wired into Cyprisme: the headers and the linked library are the same version, the
// library and this translation unit are compiled without FMA contraction or fast-math, and the
// flavour (static / shared) is the one the build asked for.

#include <cyskalyr/batch/Dispatch.h>
#include <cyskalyr/core/Approx.h>
#include <cyskalyr/core/Version.h>

#include <cstdio>

namespace {

int gFailures = 0;

void check(bool ok, const char* what, int line) {
    if (!ok) {
        ++gFailures;
        std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
    }
}

#define CYPRISME_CHECK(expr) check((expr), #expr, __LINE__)

} // namespace

int main() {
    const cysokl::Version linked = cyskalyr::linkedVersion();
    const cysokl::Version headers = cyskalyr::kCySkalyrVersion;
    std::printf("CySkalyr headers %u.%u.%u, linked %u.%u.%u (%s), CySokl headers %u.%u.%u, linked %u.%u.%u\n",
                unsigned{headers.major}, unsigned{headers.minor}, unsigned{headers.patch}, unsigned{linked.major},
                unsigned{linked.minor}, unsigned{linked.patch},
#if defined(CYSKALYR_SHARED)
                "shared",
#else
                "static",
#endif
                unsigned{cysokl::kCySoklVersion.major}, unsigned{cysokl::kCySoklVersion.minor},
                unsigned{cysokl::kCySoklVersion.patch}, unsigned{cysokl::linkedVersion().major},
                unsigned{cysokl::linkedVersion().minor}, unsigned{cysokl::linkedVersion().patch});

    CYPRISME_CHECK(linked == cyskalyr::kCySkalyrVersion);
    // At least the versions Cyprisme requires (CMake already refuses older ones).
    CYPRISME_CHECK(cyskalyr::kCySkalyrVersion.major == 0 && cyskalyr::kCySkalyrVersion.minor >= 11);
    CYPRISME_CHECK(cysokl::kCySoklVersion.major == 0 && cysokl::kCySoklVersion.minor >= 3);
    // One CySokl per process: the one CySkalyr was built against is the one linked here.
    CYPRISME_CHECK(cyskalyr::builtAgainstCySoklVersion() == cysokl::linkedVersion());
    CYPRISME_CHECK(cysokl::linkedVersion() == cysokl::kCySoklVersion);
    CYPRISME_CHECK(cyskalyr::libraryFloatEnvironmentIsStrict());
    CYPRISME_CHECK(cyskalyr::floatEnvironmentIsStrict());
#if defined(CYSKALYR_SHARED)
    CYPRISME_CHECK(CYPRISME_EXPECT_CYSKALYR_SHARED == 1);
#else
    CYPRISME_CHECK(CYPRISME_EXPECT_CYSKALYR_SHARED == 0);
#endif
    // The kernel tier resolves (first call through the dispatch).
    std::printf("CySkalyr kernel backend: %d\n", static_cast<int>(cyskalyr::activeKernelBackend()));

    if (gFailures != 0) {
        std::fprintf(stderr, "cyprisme_cyskalyr_link: %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("cyprisme_cyskalyr_link: OK\n");
    return 0;
}
