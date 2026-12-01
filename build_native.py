# SPDX-License-Identifier: MIT
"""Configure and build the viewer; regression executables are opt-in."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


# This revision supplies the OpenVDB 12.0.0 port used by the importer.
VCPKG_REVISION = "ef7dbf94b9198bc58f45951adcf1f041fcbc5ea0"
TOOLCHAIN = Path("scripts/buildsystems/vcpkg.cmake")


def fetch_vcpkg(build):
    deps = build / "_deps"
    checkout = deps / ("vcpkg-" + VCPKG_REVISION[:12])
    if not (checkout / TOOLCHAIN).is_file():
        deps.mkdir(parents=True, exist_ok=True)
        print("Downloading vcpkg for the native build...", flush=True)
        with tempfile.TemporaryDirectory(dir=deps) as staging:
            repo = Path(staging) / "vcpkg"
            subprocess.run(["git", "init", "--quiet", str(repo)], check=True)
            subprocess.run(
                [
                    "git",
                    "fetch",
                    "--depth=1",
                    "https://github.com/microsoft/vcpkg.git",
                    VCPKG_REVISION,
                ],
                cwd=repo,
                check=True,
            )
            subprocess.run(
                ["git", "checkout", "--quiet", "--detach", "FETCH_HEAD"], cwd=repo, check=True
            )
            try:
                repo.rename(checkout)
            except FileExistsError:
                if not (checkout / TOOLCHAIN).is_file():
                    raise
    return checkout


def prepare_openvdb(build, explicit_root, environment):
    on_path = shutil.which("vcpkg")
    candidates = (
        [explicit_root]
        if explicit_root
        else [
            environment.get("VCPKG_ROOT"),
            environment.get("VCPKG_INSTALLATION_ROOT"),
            Path(on_path).parent if on_path else None,
        ]
    )
    for candidate in filter(None, candidates):
        vcpkg = Path(candidate).resolve()
        # Some Visual Studio installations only ship the manifest-mode frontend.
        if (vcpkg / TOOLCHAIN).is_file() and (vcpkg / "ports/openvdb/portfile.cmake").is_file():
            break
    else:
        if explicit_root:
            raise SystemExit(
                f"--vcpkg-root requires a vcpkg checkout with the OpenVDB port: {explicit_root}"
            )
        vcpkg = fetch_vcpkg(build)

    environment["VCPKG_ROOT"] = str(vcpkg)
    sdk = vcpkg / "installed/x64-windows"
    if not all(
        (sdk / path).is_file()
        for path in (
            "share/openvdb/vcpkg-cmake-wrapper.cmake",
            "include/openvdb/openvdb.h",
            "lib/openvdb.lib",
            "bin/openvdb.dll",
        )
    ):
        exe = vcpkg / "vcpkg.exe"
        if not exe.is_file():
            subprocess.run(
                ["cmd", "/d", "/c", "bootstrap-vcpkg.bat", "-disableMetrics"],
                cwd=vcpkg,
                env=environment,
                check=True,
            )
        print("Installing OpenVDB and its dependencies (x64-windows)...", flush=True)
        subprocess.run(
            [str(exe), "install", "openvdb:x64-windows", "--classic"],
            cwd=vcpkg,
            env=environment,
            check=True,
        )
    return vcpkg


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--dxc", type=Path, help="Use installed DXC; otherwise ShaderMake downloads it"
    )
    parser.add_argument(
        "--vcpkg-root", type=Path, help="Use this vcpkg checkout instead of automatic discovery"
    )
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--jobs", type=int, default=8)
    tests = parser.add_mutually_exclusive_group()
    tests.add_argument(
        "--tests", action="store_true", help="Run CPU and DX12 tests (requires a GPU)"
    )
    tests.add_argument(
        "--cpu-tests", action="store_true", help="Build tests, run only CPU tests (CI)"
    )
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    root = Path(__file__).resolve().parent
    build = args.build_dir.resolve() if args.build_dir else root / "build"
    environment = {key.upper(): value for key, value in os.environ.items()}
    environment.setdefault("VCPKG_MAX_CONCURRENCY", str(args.jobs))
    enabled = args.tests or args.cpu_tests
    configure = [
        "cmake",
        "-S",
        str(root),
        "-B",
        str(build),
        "-G",
        "Visual Studio 17 2022",
        "-A",
        "x64",
        "-DBUILD_TESTING=" + ("ON" if enabled else "OFF"),
    ]
    vcpkg = prepare_openvdb(build, args.vcpkg_root, environment)
    configure += [
        "-DCMAKE_TOOLCHAIN_FILE=" + str(vcpkg / TOOLCHAIN),
        "-DVCPKG_INSTALLED_DIR=" + str(vcpkg / "installed"),
        "-DVCPKG_TARGET_TRIPLET=x64-windows",
    ]
    if args.dxc:
        configure += [
            "-DSHADERMAKE_FIND_COMPILERS=OFF",
            "-DSHADERMAKE_DXC_PATH=" + str(args.dxc.resolve()),
        ]
    if args.output_dir:
        configure += ["-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=" + str(args.output_dir.resolve())]
    subprocess.run(configure, env=environment, check=True)
    command = ["cmake", "--build", str(build), "--config", "Release", "--parallel", str(args.jobs)]
    if not enabled:
        command += ["--target", "avboit_viewer"]
    subprocess.run(command, env=environment, check=True)
    if enabled:
        command = [
            "ctest",
            "--test-dir",
            str(build),
            "-C",
            "Release",
            "--output-on-failure",
            "-j",
            "1",
        ]
        if args.cpu_tests:
            command += ["-L", "cpu"]
        subprocess.run(command, env=environment, check=True)


if __name__ == "__main__":
    main()
