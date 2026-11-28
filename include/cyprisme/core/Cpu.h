#pragma once

namespace cyprisme {

enum class Architecture {
    unknown,
    x86,
    x64,
    arm32,
    arm64,
};

enum class CpuBackend {
    automatic,
    scalar,
    sse2,
    avx2,
    avx512,
    neon,
    sve,
};

struct CpuFeatures {
    Architecture architecture = Architecture::unknown;
    bool sse2 = false;
    bool avx2 = false;
    bool avx512 = false;
    bool neon = false;
    bool sve = false;
};

struct CompiledBackends {
    bool sse2 = false;
    bool avx2 = false;
    bool avx512 = false;
    bool neon = false;
    bool sve = false;
};

/// Preparation-time CPU/OS feature query. Wide backends require CPU AND OS register-state support.
[[nodiscard]] CpuFeatures detectCpuFeatures() noexcept;

/// Returns which SIMD backends were compiled into this binary.
[[nodiscard]] CompiledBackends compiledBackends() noexcept;

/// Returns whether a specific backend is both compiled in and supported by the host CPU/OS.
[[nodiscard]] bool isBackendAvailable(CpuBackend backend) noexcept;

/// Resolves `CpuBackend::automatic` or validates a requested backend, falling back safely to scalar.
[[nodiscard]] CpuBackend resolveBackend(CpuBackend requested = CpuBackend::automatic) noexcept;

[[nodiscard]] const char* backendName(CpuBackend backend) noexcept;

} // namespace cyprisme
