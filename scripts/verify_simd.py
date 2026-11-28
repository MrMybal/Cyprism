#!/usr/bin/env python3
"""Builds and validates both SIMD-enabled and pure-Scalar builds of Cyprisme."""

import platform
import shutil
import sys
from pathlib import Path

from build import find_cmake, ROOT, run


def find_ctest(cmake_path: str) -> str:
    sibling = Path(cmake_path).with_name("ctest.exe" if platform.system() == "Windows" else "ctest")
    return str(sibling) if sibling.exists() else (shutil.which("ctest") or "ctest")


def main() -> int:
    cmake = find_cmake()
    ctest = find_ctest(cmake)

    for mode, simd_flag in [("simd", "ON"), ("scalar", "OFF")]:
        build_dir = ROOT / "build" / f"verify-{mode}"
        run([
            cmake,
            "-S", str(ROOT),
            "-B", str(build_dir),
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCYPRISME_BUILD_TESTS=ON",
            f"-DCYPRISME_ENABLE_SIMD={simd_flag}",
        ])
        run([cmake, "--build", str(build_dir), "--config", "Release", "--parallel"])
        run([ctest, "--test-dir", str(build_dir), "-C", "Release", "--output-on-failure"])

    print("[OK] SIMD and Scalar parity builds both passed.", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
