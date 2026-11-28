#!/usr/bin/env python3
"""Cross-compile Cyprisme for Android ARM64 (arm64-v8a with NEON SIMD)."""

import argparse
import os
import sys
from pathlib import Path

from build import find_cmake, ROOT, run


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Cyprisme for Android ARM64")
    parser.add_argument("--ndk", default=os.environ.get("ANDROID_NDK_HOME", ""), help="Path to Android NDK")
    parser.add_argument("--api", default="26", help="Android API level (default: 26)")
    parser.add_argument("--config", default="Release", choices=["Debug", "Release"])
    args = parser.parse_args()

    if not args.ndk:
        print("Error: Specify --ndk or set ANDROID_NDK_HOME.", file=sys.stderr)
        return 1

    cmake = find_cmake()
    build_dir = ROOT / "build" / "android-arm64"
    toolchain = ROOT / "cmake" / "toolchains" / "android-arm64.cmake"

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
        "-DCYPRISME_BUILD_TESTS=OFF",
    ])
    run([cmake, "--build", str(build_dir), "--parallel"])
    print(f"[OK] Android ARM64 build complete in {build_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
