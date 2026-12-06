#!/usr/bin/env python3
# Copyright (c) The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

import argparse
import os
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.append(str(Path(__file__).resolve().parent.parent / "test"))
from download_utils import download_script_assets


def run(cmd, **kwargs):
    print("+ " + shlex.join(cmd), flush=True)
    kwargs.setdefault("check", True)
    try:
        return subprocess.run(cmd, **kwargs)
    except Exception as e:
        sys.exit(str(e))


GENERATE_OPTIONS = {
    "standard": [
        "-DBUILD_BENCH=ON",
        "-DBUILD_KERNEL_LIB=ON",
        "-DBUILD_UTIL_CHAINSTATE=ON",
        "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON",
    ],
    "fuzz": [
        "-DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON",
        "-DVCPKG_MANIFEST_FEATURES=wallet",
        "-DBUILD_FOR_FUZZING=ON",
        "-DCMAKE_COMPILE_WARNING_AS_ERROR=ON",
    ],
}


def vs_installation_path():
    vswhere_path = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    return Path(run(
        [str(vswhere_path), "-latest", "-property", "installationPath"],
        capture_output=True,
        text=True,
    ).stdout.strip())


def github_import_vs_env(_ci_type):
    vsdevcmd = vs_installation_path() / "Common7" / "Tools" / "vsdevcmd.bat"
    comspec = os.environ["COMSPEC"]
    output = run(
        f'"{comspec}" /s /c ""{vsdevcmd}" -arch=x64 -no_logo && set"',
        capture_output=True,
        text=True,
    ).stdout
    github_env = os.environ["GITHUB_ENV"]
    with open(github_env, "a") as env_file:
        for line in output.splitlines():
            if "=" not in line:
                continue
            name, value = line.split("=", 1)
            env_file.write(f"{name}={value}\n")


def generate(ci_type):
    # Use the clang-cl bundled with Visual Studio, which the "windows" preset
    # selects through the ClangCL toolset. Another LLVM installation comes
    # earlier in PATH on the runners.
    clang_cl = vs_installation_path() / "VC" / "Tools" / "Llvm" / "x64" / "bin" / "clang-cl.exe"
    # The ClangCL toolset adds the clang runtime directory to the library path,
    # which holds clang_rt.builtins (see CMakeLists.txt). link.exe searches
    # /LIBPATH before LIB, which holds another copy without __divti3.
    clang_runtime_dir = run(
        [str(clang_cl), "/clang:-print-runtime-dir"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    command = [
        "cmake",
        "-E",
        "env",
        "CXXFLAGS=-Wno-error=return-type -Wno-error=conditional-uninitialized -Wno-error=unused-macros",
        "cmake",
        "-B",
        "build",
        "-Werror=dev",
        # Same settings as the "windows" preset, but with the Ninja generator
        # instead of Visual Studio, because only Ninja and Makefile generators
        # support ccache as a compiler launcher.
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_C_COMPILER={clang_cl}",
        f"-DCMAKE_CXX_COMPILER={clang_cl}",
        # Name the MSVC linker explicitly, because the link.exe of Git for
        # Windows comes earlier in PATH when the CI steps run in Git Bash.
        f"-DCMAKE_LINKER={Path(os.environ['VCToolsInstallDir']) / 'bin' / 'Hostx64' / 'x64' / 'link.exe'}",
        f'-DCMAKE_EXE_LINKER_FLAGS=/LIBPATH:"{clang_runtime_dir}"',
        f'-DCMAKE_SHARED_LINKER_FLAGS=/LIBPATH:"{clang_runtime_dir}"',
        f"-DCMAKE_TOOLCHAIN_FILE={Path(os.environ['VCPKG_ROOT']) / 'scripts' / 'buildsystems' / 'vcpkg.cmake'}",
        "-DBUILD_GUI=ON",
        "-DWITH_ZMQ=ON",
        # Using x64-windows-release for both host and target triplets
        # to ensure vcpkg builds only release packages, thereby optimizing
        # build time.
        # See https://github.com/microsoft/vcpkg/issues/50927.
        "-DVCPKG_HOST_TRIPLET=x64-windows-release",
        "-DVCPKG_TARGET_TRIPLET=x64-windows-release",
    ] + GENERATE_OPTIONS[ci_type]
    if run(command, check=False).returncode != 0:
        print("=== ⚠️ ===")
        print("Generate failure! Network issue? Retry once ...")
        time.sleep(12)
        print("=== ⚠️ ===")
        run(command)


def build(_ci_type):
    ccache = shutil.which("ccache")
    if ccache:
        run([ccache, "--zero-stats"])
    command = [
        "cmake",
        "--build",
        "build",
    ]
    result = run(command + ["-j", str(os.process_cpu_count())], check=False)
    if ccache:
        run([ccache, "--show-stats", "--verbose"])
    if result.returncode != 0:
        print("Build failure. Verbose build follows.")
        run(command + ["-j1", "--verbose"])


def check_manifests(ci_type):
    if ci_type != "standard":
        print(f"Skipping manifest validation for '{ci_type}' ci type.")
        return

    bin_dir = Path.cwd() / "build" / "bin"
    manifest_path = bin_dir / "bitcoind.manifest"
    cmd_bitcoind_manifest = [
        "mt.exe",
        "-nologo",
        f"-inputresource:{bin_dir / 'bitcoind.exe'}",
        f"-out:{manifest_path}",
    ]
    run(cmd_bitcoind_manifest)
    print(manifest_path.read_text())

    skips = {  # Skip as they currently do not have manifests
        "fuzz.exe",
        "bench_bitcoin.exe",
        "test_bitcoin-qt.exe",
        "bitcoin-chainstate.exe",
    }
    for entry in bin_dir.iterdir():
        if entry.suffix.lower() != ".exe":
            continue
        if entry.name in skips:
            print(f"Skipping {entry.name} (no manifest present)")
            continue
        print(f"Checking {entry.name}")
        cmd_check_manifest = [
            "mt.exe",
            "-nologo",
            f"-inputresource:{entry}",
            "-validate_manifest",
        ]
        run(cmd_check_manifest)


def prepare_tests(ci_type):
    workspace = Path.cwd()
    if ci_type == "standard":
        run([sys.executable, "-m", "pip", "install", "pyzmq"])
        dest = workspace / "unit_test_data"
        download_script_assets(dest)
    elif ci_type == "fuzz":
        repo_dir = str(workspace / "qa-assets")
        clone_cmd = [
            "git",
            "clone",
            "--depth=1",
            "https://github.com/bitcoin-core/qa-assets",
            repo_dir,
        ]
        run(clone_cmd)
        print("Using qa-assets repo from commit ...")
        run(["git", "-C", repo_dir, "log", "-1"])


def run_tests(ci_type):
    workspace = Path.cwd()
    build_dir = workspace / "build"
    num_procs = str(os.process_cpu_count())
    bin_dir = build_dir / "bin"

    if ci_type == "standard":
        os.environ["DIR_UNIT_TEST_DATA"] = str(workspace / "unit_test_data")
        test_envs = {
            "BITCOIN_BIN": "bitcoin.exe",
            "BITCOIND": "bitcoind.exe",
            "BITCOINCLI": "bitcoin-cli.exe",
            "BITCOIN_BENCH": "bench_bitcoin.exe",
            "BITCOINTX": "bitcoin-tx.exe",
            "BITCOINUTIL": "bitcoin-util.exe",
            "BITCOINWALLET": "bitcoin-wallet.exe",
            "BITCOINCHAINSTATE": "bitcoin-chainstate.exe",
        }
        for var, exe in test_envs.items():
            os.environ[var] = str(bin_dir / exe)

        os.environ["QT_ASSUME_STDERR_HAS_CONSOLE"] = "1"
        ctest_cmd = [
            "ctest",
            "--test-dir",
            str(build_dir),
            "--output-on-failure",
            "--stop-on-failure",
            "-j",
            num_procs,
        ]
        run(ctest_cmd)

        test_cmd = [
            sys.executable,
            str(build_dir / "test" / "functional" / "test_runner.py"),
            "--jobs",
            num_procs,
            "--quiet",
            f"--tmpdirprefix={workspace / '_ _'}",
            "--combinedlogslen=99999999",
            *shlex.split(os.environ.get("TEST_RUNNER_EXTRA", "").strip()),
        ]
        run(test_cmd)

    elif ci_type == "fuzz":
        os.environ["BITCOINFUZZ"] = str(bin_dir / "fuzz.exe")
        fuzz_cmd = [
            sys.executable,
            str(build_dir / "test" / "fuzz" / "test_runner.py"),
            "--par",
            num_procs,
            "--loglevel",
            "DEBUG",
            str(workspace / "qa-assets" / "fuzz_corpora"),
        ]
        run(fuzz_cmd)


def main():
    parser = argparse.ArgumentParser(description="Utility to run Windows CI steps.")
    parser.add_argument("ci_type", choices=GENERATE_OPTIONS, help="CI type to run.")
    steps = list(map(lambda f: f.__name__, [
        github_import_vs_env,
        generate,
        build,
        check_manifests,
        prepare_tests,
        run_tests,
    ]))
    parser.add_argument("step", choices=steps, help="CI step to perform.")
    args = parser.parse_args()

    exec(f'{args.step}("{args.ci_type}")')


if __name__ == "__main__":
    main()
