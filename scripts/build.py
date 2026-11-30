#!/usr/bin/env python3
"""Cross-platform CMake build helper for Cyprisme."""

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def find_cmake() -> str:
    found = shutil.which("cmake")
    if found:
        return found
    if platform.system() == "Windows":
        candidates = [
            Path(r"C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
            Path(r"C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
            Path(r"C:\Program Files\Microsoft Visual Studio\2022\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
            Path(r"C:\Program Files\CMake\bin\cmake.exe"),
        ]
        for c in candidates:
            if c.exists():
                return str(c)
    raise RuntimeError("cmake executable not found on PATH or standard install locations")


def run(cmd: list[str]) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def cyskalyr_args(config: str, shared: bool, asan: bool, prefix: str | None) -> list[str]:
    """CMake arguments selecting the CySkalyr flavour; builds a build/deps/ variant when MSVC needs one."""
    from build_deps import build_deps, needs_own_deps
    if prefix is None and needs_own_deps(config, asan):
        prefix = str(build_deps(config, shared, asan))
    args = [f"-DCYPRISME_CYSKALYR_SHARED={'ON' if shared else 'OFF'}"]
    args.append(f"-DCYPRISME_CYSKALYR_PREFIX={Path(prefix).resolve().as_posix() if prefix else ''}")
    return args


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Cyprisme")
    parser.add_argument("--preset", default=None, help="CMake configure preset")
    parser.add_argument("--build-dir", default=None, help="Explicit build directory")
    parser.add_argument("--config", default="Release", choices=["Debug", "Release", "RelWithDebInfo"])
    parser.add_argument("--tests", action="store_true", help="Enable CYPRISME_BUILD_TESTS")
    parser.add_argument("--measurements", action="store_true", help="Enable CYPRISME_BUILD_MEASUREMENTS")
    parser.add_argument("--examples", action="store_true", help="Enable CYPRISME_BUILD_EXAMPLES")
    parser.add_argument("--scalar", action="store_true", help="Disable SIMD (CYPRISME_ENABLE_SIMD=OFF)")
    parser.add_argument("--asan", action="store_true", help="Enable CYPRISME_SANITIZE_ADDRESS=ON")
    parser.add_argument("--no-gltf", action="store_true", help="Disable Cyprisme::Gltf")
    parser.add_argument("--cyskalyr-shared", action="store_true",
                        help="Link the shared CySkalyr / CySokl (CYPRISME_CYSKALYR_SHARED=ON)")
    parser.add_argument("--cyskalyr-prefix", default=None,
                        help="Install prefix holding CySkalyr and CySokl (default: the sibling checkouts, "
                             "or build/deps/ for MSVC Debug and ASan)")
    args = parser.parse_args()

    cmake = find_cmake()

    if args.preset:
        cfg_cmd = [cmake, "--preset", args.preset]
        if args.tests:
            cfg_cmd.append("-DCYPRISME_BUILD_TESTS=ON")
        if args.measurements:
            cfg_cmd.append("-DCYPRISME_BUILD_MEASUREMENTS=ON")
        if args.examples:
            cfg_cmd.append("-DCYPRISME_BUILD_EXAMPLES=ON")
        if args.scalar:
            cfg_cmd.append("-DCYPRISME_ENABLE_SIMD=OFF")
        if args.asan:
            cfg_cmd.append("-DCYPRISME_SANITIZE_ADDRESS=ON")
        if args.no_gltf:
            cfg_cmd.append("-DCYPRISME_BUILD_GLTF=OFF")
        cfg_cmd += cyskalyr_args(args.config, args.cyskalyr_shared, args.asan, args.cyskalyr_prefix)
        run(cfg_cmd)
        run([cmake, "--build", "--preset", args.preset, "--config", args.config])
        return 0

    build_dir = Path(args.build_dir) if args.build_dir else (ROOT / "build" / ("scalar" if args.scalar else "default"))
    cfg_cmd = [
        cmake,
        "-S", str(ROOT),
        "-B", str(build_dir),
        f"-DCMAKE_BUILD_TYPE={args.config}",
        f"-DCYPRISME_BUILD_TESTS={'ON' if args.tests else 'OFF'}",
        f"-DCYPRISME_BUILD_MEASUREMENTS={'ON' if args.measurements else 'OFF'}",
        f"-DCYPRISME_BUILD_EXAMPLES={'ON' if args.examples else 'OFF'}",
        f"-DCYPRISME_ENABLE_SIMD={'OFF' if args.scalar else 'ON'}",
        f"-DCYPRISME_SANITIZE_ADDRESS={'ON' if args.asan else 'OFF'}",
        f"-DCYPRISME_BUILD_GLTF={'OFF' if args.no_gltf else 'ON'}",
        *cyskalyr_args(args.config, args.cyskalyr_shared, args.asan, args.cyskalyr_prefix),
    ]
    run(cfg_cmd)
    run([cmake, "--build", str(build_dir), "--config", args.config, "--parallel"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
