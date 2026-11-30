#!/usr/bin/env python3
"""Cross-compile Cyprisme for Android ARM64 (arm64-v8a with NEON SIMD)."""

import argparse
import os
import sys
from pathlib import Path

from build import find_cmake, ROOT, run
from build_deps import android_needs_own_deps, build_deps


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Cyprisme for Android ARM64")
    parser.add_argument("--ndk", default=os.environ.get("ANDROID_NDK_HOME", ""), help="Path to Android NDK")
    parser.add_argument("--api", default="28",
                        help="Android API level (default: 28, as CySkalyr; std::aligned_alloc needs 28)")
    parser.add_argument("--config", default="Release", choices=["Debug", "Release"])
    parser.add_argument("--tests", action="store_true", help="Also build the tests (to push to a device)")
    parser.add_argument("--cyskalyr-prefix", default=None, help="Install prefix holding CySkalyr and CySokl for Android")
    args = parser.parse_args()

    if not args.ndk:
        print("Error: Specify --ndk or set ANDROID_NDK_HOME.", file=sys.stderr)
        return 1

    cmake = find_cmake()
    build_dir = ROOT / "build" / "android-arm64"
    toolchain = ROOT / "cmake" / "toolchains" / "android-arm64.cmake"
    prefix = args.cyskalyr_prefix
    if prefix is None and android_needs_own_deps():
        # CySokl's own Android prefix predates 0.2: build both libraries for Android in build/deps/.
        prefix = str(build_deps("Release", android_ndk=args.ndk, android_api=args.api))

    run([
        cmake,
        "-S", str(ROOT),
        "-B", str(build_dir),
        "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DANDROID_NDK_HOME={args.ndk}",
        f"-DANDROID_PLATFORM=android-{args.api}",
        f"-DCMAKE_BUILD_TYPE={args.config}",
        "-DCYPRISME_ENABLE_SIMD=ON",
        "-DCYPRISME_BUILD_CLI=OFF",
        f"-DCYPRISME_BUILD_TESTS={'ON' if args.tests else 'OFF'}",
        f"-DCYPRISME_CYSKALYR_PREFIX={Path(prefix).resolve().as_posix() if prefix else ''}",
    ])
    run([cmake, "--build", str(build_dir), "--parallel"])
    print(f"[OK] Android ARM64 build complete in {build_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
