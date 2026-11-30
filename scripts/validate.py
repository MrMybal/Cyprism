#!/usr/bin/env python3
"""Full Cyprisme validation suite: manifest SHA-256, Release/Debug builds, tests, examples, optional slangc."""

import argparse
import hashlib
import json
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from build import cyskalyr_args, find_cmake, ROOT, run


def find_ctest(cmake_path: str) -> str:
    sibling = Path(cmake_path).with_name("ctest.exe" if platform.system() == "Windows" else "ctest")
    if sibling.exists():
        return str(sibling)
    found = shutil.which("ctest")
    if found:
        return found
    raise RuntimeError("ctest executable not found")


def verify_third_party_manifest() -> None:
    manifest_path = ROOT / "third_party" / "manifest.json"
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    checked = 0
    for comp in data.get("components", []):
        notice = ROOT / comp["noticePath"]
        if not notice.exists():
            raise RuntimeError(f"Missing license notice: {notice}")
        for entry in comp.get("files", []):
            file_path = ROOT / entry["archivePath"]
            if not file_path.exists():
                raise RuntimeError(f"Missing vendored file: {file_path}")
            digest = hashlib.sha256(file_path.read_bytes()).hexdigest()
            if digest != entry["sha256"].lower():
                raise RuntimeError(f"SHA-256 mismatch for {file_path}: expected {entry['sha256']}, got {digest}")
            checked += 1
    print(f"[OK] Verified {checked} vendored third-party files against manifest.json", flush=True)


def verify_slang_if_available() -> None:
    slangc = shutil.which("slangc")
    if not slangc:
        print("[SKIP] slangc not found on PATH; skipping optional Slang shader syntax check", flush=True)
        return
    shader_dir = ROOT / "shaders" / "cyprisme"
    inc_dir = ROOT / "include" / "cyprisme" / "shared"
    # CyprismeDagTraversal.slang includes CyprismeCulling.slang and CyprismeShared.slang; compiling
    # each entry point to SPIR-V checks the whole library.
    shader = shader_dir / "CyprismeDagTraversal.slang"
    # slangc refuses to write to os.devnull on Windows ("nul"): write into a temporary directory.
    with tempfile.TemporaryDirectory() as out_dir:
        for entry in ("cyprismeDagTraversalBegin", "cyprismeDagTraverseRoots",
                      "cyprismeDagPrepareNextPass", "cyprismeDagTraverseGroups"):
            run([slangc, str(shader), "-I", str(inc_dir), "-I", str(shader_dir), "-entry", entry,
                 "-stage", "compute", "-target", "spirv", "-o", str(Path(out_dir) / f"{entry}.spv")])
    print("[OK] Cyprisme Slang shaders compiled cleanly to SPIR-V with slangc", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate Cyprisme repository")
    parser.add_argument("--config", default="Release", choices=["Debug", "Release"])
    parser.add_argument("--run-measurements", action="store_true", help="Also run cyprisme_measurements")
    parser.add_argument("--cyskalyr-shared", action="store_true", help="Link the shared CySkalyr / CySokl")
    parser.add_argument("--cyskalyr-prefix", default=None, help="Install prefix holding CySkalyr and CySokl")
    args = parser.parse_args()

    verify_third_party_manifest()
    verify_slang_if_available()

    cmake = find_cmake()
    ctest = find_ctest(cmake)

    # One build directory per flavour: the CySkalyr libraries differ (MSVC Debug, shared).
    suffix = ("-debug" if args.config == "Debug" else "") + ("-shared" if args.cyskalyr_shared else "")
    build_dir = ROOT / "build" / f"validate{suffix}"
    cfg_cmd = [
        cmake,
        "-S", str(ROOT),
        "-B", str(build_dir),
        f"-DCMAKE_BUILD_TYPE={args.config}",
        "-DCYPRISME_BUILD_TESTS=ON",
        "-DCYPRISME_BUILD_MEASUREMENTS=ON",
        "-DCYPRISME_BUILD_EXAMPLES=ON",
        "-DCYPRISME_BUILD_CLI=ON",
        "-DCYPRISME_BUILD_GLTF=ON",
        "-DCYPRISME_ENABLE_SIMD=ON",
        *cyskalyr_args(args.config, args.cyskalyr_shared, False, args.cyskalyr_prefix),
    ]
    run(cfg_cmd)
    run([cmake, "--build", str(build_dir), "--config", args.config, "--parallel"])
    run([ctest, "--test-dir", str(build_dir), "-C", args.config, "--output-on-failure"])

    # Run all 4 examples as smoke tests
    exe_suffix = ".exe" if platform.system() == "Windows" else ""
    bin_dir = build_dir / args.config if (build_dir / args.config).exists() else build_dir
    for ex in [
        "cyprisme_example_CookAndInspect",
        "cyprisme_example_StreamingDagSimulation",
        "cyprisme_example_SkeletalBoundsRefit",
        "cyprisme_example_ExtractForCollisionAndVisibility",
    ]:
        run([str(bin_dir / f"{ex}{exe_suffix}")])

    if args.run_measurements:
        run([str(bin_dir / f"cyprisme_measurements{exe_suffix}")])
        run([str(bin_dir / f"cyprisme_perf_guard{exe_suffix}")])

    print("\n[OK] All Cyprisme validations passed.", flush=True)
    return 0


if __name__ == "__main__":
    import os
    sys.exit(main())
