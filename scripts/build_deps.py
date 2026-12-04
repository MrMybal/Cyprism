#!/usr/bin/env python3
"""Builds CySokl and CySkalyr variants that the installed prefixes do not provide.

CySkalyr's install prefixes (../CySkalyr/build/install, install-shared, install-linux...) hold
Release libraries. That is enough everywhere except where the compiler refuses to mix them with
the build being made: MSVC in Debug (debug CRT, iterator debug level) and MSVC with ASan
(annotated containers); and Android while CySokl's own Android prefix predates 0.3. For those,
this script builds both libraries from the LAST COMMIT of the sibling checkouts (git archive HEAD,
never their working tree, which may hold work in progress), out of tree, into
build/deps/<variant>/ of THIS repository, and prints the prefix to pass as
-DCYPRISME_CYSKALYR_PREFIX. Nothing is written inside the CySokl or CySkalyr checkouts. A variant
is rebuilt only when the last commit of either library changed; build/deps/<variant>/commits.txt
names the commits it was built from.
"""

import argparse
import io
import platform
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

from build import ROOT, find_cmake, run


def git(repo: Path, *args: str) -> bytes:
    # safe.directory: a checkout may belong to another local account (sandboxed agents).
    return subprocess.run(["git", "-c", f"safe.directory={repo.as_posix()}", "-C", str(repo), *args],
                          check=True, capture_output=True).stdout


def head_commit(repo: Path) -> str:
    return git(repo, "rev-parse", "HEAD").decode().strip()


def export_commit(repo: Path, commit: str, dest: Path) -> None:
    """Writes the tree of `commit` to `dest`; the working tree is never read."""
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(git(repo, "archive", "--format=tar", commit))) as tar:
        tar.extractall(dest, filter="data")


def variant_name(config: str, shared: bool, asan: bool, android_abi: str | None = None) -> str:
    host = {"Windows": "windows", "Linux": "linux"}.get(platform.system(), platform.system().lower())
    parts = [f"android-{android_abi}" if android_abi else host, config.lower()]
    if shared:
        parts.append("shared")
    if asan:
        parts.append("asan")
    return "-".join(parts)


def build_deps(config: str, shared: bool = False, asan: bool = False, cyngine_root: Path | None = None,
               android_ndk: str | None = None, android_api: str = "28") -> Path:
    """Returns the install prefix holding CySokl and CySkalyr for this variant (building them if needed).

    With android_ndk, both are cross-compiled for arm64-v8a with Cyprisme's own toolchain file, so
    that the STL and the API level are the ones Cyprisme uses."""
    root = (cyngine_root or ROOT.parent).resolve()
    for name in ("CySokl", "CySkalyr"):
        if not (root / name / "CMakeLists.txt").exists():
            raise SystemExit(f"error: sources not found at {root / name}")
    android_abi = "arm64-v8a" if android_ndk else None
    variant_dir = ROOT / "build" / "deps" / variant_name(config, shared, asan, android_abi)
    prefix = variant_dir / "prefix"
    stamp = variant_dir / "commits.txt"
    commits = {name: head_commit(root / name) for name in ("CySokl", "CySkalyr")}
    described = ", ".join(f"{name} {commit[:10]}" for name, commit in commits.items())
    fingerprint = "".join(f"{name} {commit}\n" for name, commit in commits.items())
    if stamp.exists() and stamp.read_text(encoding="utf-8") == fingerprint and \
            (prefix / "lib" / "cmake" / "CySkalyr" / "CySkalyrConfig.cmake").exists():
        print(f"[deps] {variant_dir.name}: up to date ({described})", flush=True)
        return prefix

    print(f"[deps] building {variant_dir.name} into {variant_dir} from {described}", flush=True)
    for stale in (variant_dir / "src", variant_dir / "cysokl", variant_dir / "cyskalyr", prefix, stamp,
                  variant_dir / "fingerprint.txt"):
        if stale.is_dir():
            shutil.rmtree(stale)
        elif stale.exists():
            stale.unlink()
    # The sources of the last commits, never the working trees.
    cysokl_src = variant_dir / "src" / "CySokl"
    cyskalyr_src = variant_dir / "src" / "CySkalyr"
    export_commit(root / "CySokl", commits["CySokl"], cysokl_src)
    export_commit(root / "CySkalyr", commits["CySkalyr"], cyskalyr_src)

    cmake = find_cmake()
    on = lambda flag: "ON" if flag else "OFF"  # noqa: E731
    cross: list[str] = []
    if android_ndk:
        cross = ["-G", "Ninja", f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'cmake' / 'toolchains' / 'android-arm64.cmake'}",
                 f"-DANDROID_NDK_HOME={android_ndk}", f"-DANDROID_PLATFORM=android-{android_api}"]
    run([cmake, "-S", str(cysokl_src), "-B", str(variant_dir / "cysokl"), f"-DCMAKE_BUILD_TYPE={config}",
         "-DCYSOKL_BUILD_TESTS=OFF", "-DCYSOKL_BUILD_EXAMPLES=OFF", "-DCYSOKL_BUILD_MEASUREMENTS=OFF",
         "-DCYSOKL_INSTALL=ON", f"-DCYSOKL_BUILD_SHARED={on(shared)}", f"-DCYSOKL_SANITIZE_ADDRESS={on(asan)}",
         *cross])
    run([cmake, "--build", str(variant_dir / "cysokl"), "--config", config, "--parallel"])
    run([cmake, "--install", str(variant_dir / "cysokl"), "--config", config, "--prefix", str(prefix)])
    run([cmake, "-S", str(cyskalyr_src), "-B", str(variant_dir / "cyskalyr"), f"-DCMAKE_BUILD_TYPE={config}",
         f"-DCMAKE_PREFIX_PATH={prefix.as_posix()}", "-DCYSKALYR_BUILD_TESTS=OFF", "-DCYSKALYR_BUILD_EXAMPLES=OFF",
         "-DCYSKALYR_BUILD_MEASUREMENTS=OFF", "-DCYSKALYR_INSTALL=ON", f"-DCYSKALYR_BUILD_SHARED={on(shared)}",
         f"-DCYSKALYR_SANITIZE_ADDRESS={on(asan)}", f"-DCySokl_DIR={(prefix / 'lib' / 'cmake' / 'CySokl').as_posix()}",
         *cross])
    run([cmake, "--build", str(variant_dir / "cyskalyr"), "--config", config, "--parallel"])
    run([cmake, "--install", str(variant_dir / "cyskalyr"), "--config", config, "--prefix", str(prefix)])
    stamp.write_text(fingerprint, encoding="utf-8")
    return prefix


def installed_version(config_version_file: Path) -> tuple[int, ...] | None:
    if not config_version_file.exists():
        return None
    for line in config_version_file.read_text(encoding="utf-8").splitlines():
        if line.startswith('set(PACKAGE_VERSION "'):
            return tuple(int(x) for x in line.split('"')[1].split("."))
    return None


def android_needs_own_deps(abi: str = "arm64-v8a", cyngine_root: Path | None = None) -> bool:
    """True while the sibling CySokl Android prefix is older than the 0.3.1 CySkalyr 0.12.0 requires."""
    root = (cyngine_root or ROOT.parent).resolve()
    version = installed_version(root / "CySokl" / "build" / f"install-android-{abi}" / "lib" / "cmake" / "CySokl" /
                                "CySoklConfigVersion.cmake")
    return version is None or version[:3] < (0, 3, 1)


def needs_own_deps(config: str, asan: bool) -> bool:
    """True where the installed Release prefixes cannot be linked (MSVC debug CRT or ASan)."""
    return platform.system() == "Windows" and (config == "Debug" or asan)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build CySokl + CySkalyr variants into build/deps/")
    parser.add_argument("--config", default="Debug", choices=["Debug", "Release", "RelWithDebInfo"])
    parser.add_argument("--shared", action="store_true", help="shared libraries")
    parser.add_argument("--asan", action="store_true", help="AddressSanitizer")
    parser.add_argument("--cyngine-root", default=None, help="directory holding CySokl/ and CySkalyr/ (default: ..)")
    parser.add_argument("--android-ndk", default=None, help="cross-compile for Android arm64-v8a with this NDK")
    parser.add_argument("--android-api", default="28")
    args = parser.parse_args()
    prefix = build_deps(args.config, args.shared, args.asan, Path(args.cyngine_root) if args.cyngine_root else None,
                        args.android_ndk, args.android_api)
    print(prefix)
    return 0


if __name__ == "__main__":
    sys.exit(main())
