#!/usr/bin/env python3
"""Build and test Cyprisme the way Cyngine compiles it: the engine's pinned Clang 23.1.7, CMake and
Ninja, its toolchain file, its compiler options (CYPRISME_CYNGINE_STRICT) and its four build tiers
(Debug, Development, Test, Shipping). See docs/BuildManifest.md.

    python scripts/validate_cyngine.py                          # the four tiers on this host
    python scripts/validate_cyngine.py --wsl                    # (Windows) also on Linux, in WSL
    python scripts/validate_cyngine.py --tiers Test Shipping
    python scripts/validate_cyngine.py --cyinsight-source <CyInsightLib checkout>
        # trace on in Debug / Development / Test, as in the engine (Shipping keeps it off)

CySokl and CySkalyr are compiled for each tier too, with the same toolchain and their own
<LIB>_CYNGINE_TIER, from their checkouts (--cysokl-source / CYSOKL_SOURCE_DIR, default ../CySokl;
--cyskalyr-source / CYSKALYR_SOURCE_DIR, default ../CySkalyr) into one prefix per tier under
build/deps/ of THIS repository (CYPRISME_CYSKALYR_PREFIX): nothing is written into those checkouts.

The engine must have been prepared on this machine (CyngineCore/Scripts/Setup.ps1): the script
uses its toolchain files and never downloads anything. Exit code 0 only if every tier passed.
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TIERS = ["Debug", "Development", "Test", "Shipping"]
CMAKE_VERSION = "4.5.1"
SLANG_VERSION = "2026.23.1"


def log(message: str) -> None:
    print(f"[cyprisme-cyngine] {message}", flush=True)


def run(cmd: list[str], cwd: Path = ROOT) -> None:
    log("$ " + " ".join(cmd))
    subprocess.run(cmd, cwd=str(cwd), check=True)


def default_dir(env_name: str, sibling: str) -> Path:
    env = os.environ.get(env_name)
    return Path(env) if env else ROOT.parent / sibling


def host_tools(engine: Path) -> tuple[Path, Path, Path, str]:
    """cmake, ctest, toolchain file, platform name."""
    if platform.system() == "Windows":
        bin_dir = engine / "Toolchains" / "cmake" / CMAKE_VERSION / "Win64" / "bin"
        cmake, ctest = bin_dir / "cmake.exe", bin_dir / "ctest.exe"
        name = "Win64"
    elif platform.system() == "Linux":
        bin_dir = Path.home() / ".cyngine" / "toolchains" / "cmake" / CMAKE_VERSION / "Linux64" / "bin"
        cmake, ctest = bin_dir / "cmake", bin_dir / "ctest"
        name = "Linux64"
    else:
        raise SystemExit(f"error: Cyngine builds on Windows and Linux only (this is {platform.system()})")
    chain = engine / "Intermediate" / "Build" / "CyngineServer" / name / "Development" / "Generated" / \
        f"toolchain-{name}.cmake"
    for path in (cmake, ctest, chain):
        if not path.exists():
            raise SystemExit(f"error: {path} is missing: prepare the engine first (Scripts/Setup.ps1)")
    return cmake, ctest, chain, name


def engine_slangc(engine: Path) -> Path | None:
    """The engine's slangc (shader compiler pinned by Cyngine), if prepared on this host."""
    if platform.system() == "Windows":
        path = engine / "Toolchains" / "slang" / SLANG_VERSION / "Win64" / "bin" / "slangc.exe"
    else:
        path = Path.home() / ".cyngine" / "toolchains" / "slang" / SLANG_VERSION / "Linux64" / "bin" / "slangc"
    return path if path.exists() else None


def common_args(chain: Path, tier: str) -> list[str]:
    return ["-G", "Ninja", f"-DCMAKE_TOOLCHAIN_FILE={chain}",
            # The tier decides optimisation and NDEBUG; the build type only names the configuration.
            f"-DCMAKE_BUILD_TYPE={'Debug' if tier == 'Debug' else 'RelWithDebInfo'}",
            "-DCMAKE_CXX_STANDARD=20", "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL",
            "-DFETCHCONTENT_FULLY_DISCONNECTED=ON"]


def build_dep(tier: str, engine: Path, label: str, source: Path, prefix: Path, extra: list[str]) -> None:
    """A dependency compiled for the tier with the engine's toolchain, installed into `prefix`."""
    cmake, _, chain, name = host_tools(engine)
    if not (source / "CMakeLists.txt").exists():
        raise SystemExit(f"error: {label} sources not found at {source}")
    build = ROOT / "build" / "deps" / f"{label.lower()}-cyngine-{name.lower()}-{tier.lower()}"
    run([str(cmake), "-S", str(source), "-B", str(build), *common_args(chain, tier), *extra])
    run([str(cmake), "--build", str(build), "--parallel"])
    run([str(cmake), "--install", str(build), "--prefix", str(prefix)])


def run_tier(tier: str, engine: Path, cysokl_source: Path, cyskalyr_source: Path,
             cyinsight: Path | None) -> None:
    cmake, ctest, chain, name = host_tools(engine)
    # CySokl and CySkalyr of this tier, in one prefix that Cyprisme is pointed at explicitly.
    prefix = ROOT / "build" / "deps" / f"prefix-cyngine-{name.lower()}-{tier.lower()}"
    if prefix.exists():
        shutil.rmtree(prefix)
    build_dep(tier, engine, "CySokl", cysokl_source, prefix,
              ["-DCYSOKL_BUILD_TESTS=OFF", "-DCYSOKL_BUILD_EXAMPLES=OFF",
               "-DCYSOKL_BUILD_MEASUREMENTS=OFF", "-DCYSOKL_INSTALL=ON", "-DCYSOKL_TRACE=OFF",
               f"-DCYSOKL_CYNGINE_TIER={tier}"])
    build_dep(tier, engine, "CySkalyr", cyskalyr_source, prefix,
              [f"-DCMAKE_PREFIX_PATH={prefix.as_posix()}",
               "-DCYSKALYR_BUILD_TESTS=OFF", "-DCYSKALYR_BUILD_EXAMPLES=OFF",
               "-DCYSKALYR_BUILD_MEASUREMENTS=OFF", "-DCYSKALYR_INSTALL=ON",
               "-DCYSKALYR_TRACE=OFF", f"-DCYSKALYR_CYNGINE_TIER={tier}"])
    build_dir = ROOT / "build" / "cyngine" / f"{name.lower()}-{tier.lower()}"
    trace = cyinsight is not None and tier != "Shipping"
    cmd = [str(cmake), "-S", str(ROOT), "-B", str(build_dir), *common_args(chain, tier),
           f"-DCYPRISME_CYSKALYR_PREFIX={prefix.as_posix()}",
           "-DCYPRISME_BUILD_TESTS=ON", "-DCYPRISME_BUILD_EXAMPLES=ON", "-DCYPRISME_BUILD_MEASUREMENTS=ON",
           "-DCYPRISME_BUILD_CLI=ON", "-DCYPRISME_BUILD_GLTF=ON",
           f"-DCYPRISME_CYNGINE_TIER={tier}",
           f"-DCYPRISME_TRACE={'ON' if trace else 'OFF'}"]
    if trace:
        cmd += [f"-DFETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB={cyinsight}"]
    slangc = engine_slangc(engine)
    if slangc is not None:
        cmd += [f"-DCYPRISME_SLANGC={slangc.as_posix()}"]
    run(cmd)
    run([str(cmake), "--build", str(build_dir), "--parallel"])
    run([str(ctest), "--test-dir", str(build_dir), "--output-on-failure"])


def to_wsl_path(wsl: str, path: Path) -> str:
    return subprocess.run([wsl, "wslpath", "-a", path.resolve().as_posix()], capture_output=True, text=True,
                          check=True).stdout.strip()


def run_wsl(args: argparse.Namespace) -> None:
    wsl = shutil.which("wsl") or shutil.which("wsl.exe")
    if wsl is None:
        raise SystemExit("error: WSL is not available")
    cmd = [wsl, "--cd", to_wsl_path(wsl, ROOT), "--", "python3", "scripts/validate_cyngine.py",
           "--engine", to_wsl_path(wsl, args.engine),
           "--cysokl-source", to_wsl_path(wsl, args.cysokl_source),
           "--cyskalyr-source", to_wsl_path(wsl, args.cyskalyr_source),
           "--tiers", *args.tiers]
    if args.cyinsight_source:
        cmd += ["--cyinsight-source", to_wsl_path(wsl, Path(args.cyinsight_source))]
    run(cmd)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build and test Cyprisme under Cyngine's conditions")
    parser.add_argument("--engine", type=Path, default=default_dir("CYNGINE_ROOT", "CyngineCore"),
                        help="CyngineCore checkout (default: $CYNGINE_ROOT or ../CyngineCore)")
    parser.add_argument("--cysokl-source", type=Path, default=default_dir("CYSOKL_SOURCE_DIR", "CySokl"),
                        help="CySokl checkout (default: $CYSOKL_SOURCE_DIR or ../CySokl)")
    parser.add_argument("--cyskalyr-source", type=Path, default=default_dir("CYSKALYR_SOURCE_DIR", "CySkalyr"),
                        help="CySkalyr checkout (default: $CYSKALYR_SOURCE_DIR or ../CySkalyr)")
    parser.add_argument("--tiers", nargs="+", default=TIERS, choices=TIERS)
    parser.add_argument("--cyinsight-source", default=None,
                        help="local CyInsightLib checkout: trace on in every tier but Shipping")
    parser.add_argument("--wsl", action="store_true", help="Windows: also run the tiers on Linux in WSL")
    args = parser.parse_args()
    cyinsight = Path(args.cyinsight_source).resolve() if args.cyinsight_source else None
    cysokl_source = args.cysokl_source.resolve()
    cyskalyr_source = args.cyskalyr_source.resolve()

    rows: list[tuple[str, bool, float]] = []

    def step(label: str, fn) -> None:
        log(f"=== {label}")
        start = time.monotonic()
        try:
            fn()
            ok = True
        except (subprocess.CalledProcessError, SystemExit) as exc:
            log(f"FAILED: {exc}")
            ok = False
        rows.append((label, ok, time.monotonic() - start))

    for tier in args.tiers:
        step(f"{platform.system()} {tier}",
             lambda t=tier: run_tier(t, args.engine, cysokl_source, cyskalyr_source, cyinsight))
    if args.wsl and platform.system() == "Windows":
        step("Linux (WSL), every requested tier", lambda: run_wsl(args))

    print("\n" + "=" * 70)
    for label, ok, seconds in rows:
        print(f"  {'PASS' if ok else 'FAIL'}  {label:<48} {seconds:7.1f}s")
    print("=" * 70)
    all_ok = all(ok for _, ok, _ in rows)
    print("CYNGINE VALIDATION " + ("PASSED" if all_ok else "FAILED"))
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
