#!/usr/bin/env python3
"""
Cross-platform build script merging scripts/build.bat, scripts/build_windows.bat and scripts/build_unix.sh
Usage: python scripts/build.py [--config Debug|Release] [--generator "Visual Studio 16 2019"] [--no-cmake] [--ci]
"""
import os
import sys
import subprocess
import shutil
import platform
import argparse
import multiprocessing


def run(cmd, cwd=None, shell=False):
    if isinstance(cmd, (list, tuple)):
        print("> " + " ".join(cmd))
    else:
        print("> " + cmd)
    res = subprocess.run(cmd, cwd=cwd, shell=shell)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed (exit {res.returncode}): {cmd}")


def find_compiler():
    # Prefer gcc/clang, otherwise cl
    for c in ("gcc", "clang", "cc"):
        if shutil.which(c):
            return c
    if shutil.which("cl"):
        return "cl"
    # try common cygwin paths on Windows
    if os.name == "nt":
        cyg64 = r"C:\\cygwin64\\bin\\gcc.exe"
        cyg32 = r"C:\\cygwin\\bin\\gcc.exe"
        if os.path.exists(cyg64):
            return cyg64
        if os.path.exists(cyg32):
            return cyg32
    return None


def try_direct_compile(root, ci=False):
    compiler = find_compiler()
    if not compiler:
        print("ERROR: No C compiler found for direct compile fallback.")
        return False

    build_dir = os.path.join(root, "build")
    os.makedirs(build_dir, exist_ok=True)

    include_dir = os.path.join(root, "include")
    test_candidate = os.path.join(root, "tests", "test_shm_basic.c")
    src_candidate = os.path.join(root, "src", "spm_ip_shm.c")

    if not os.path.exists(test_candidate):
        # fallback to any test file
        tests_dir = os.path.join(root, "tests")
        if os.path.isdir(tests_dir):
            for f in os.listdir(tests_dir):
                if f.endswith(".c"):
                    test_candidate = os.path.join(tests_dir, f)
                    break

    if not os.path.exists(src_candidate):
        # try other likely source
        src_candidate = None
        for f in ("src/spm_ip_shm.c", "src/spm_ip_shm_posix.c", "src/spm_ip_shm_win.c"):
            p = os.path.join(root, f)
            if os.path.exists(p):
                src_candidate = p
                break

    compile_target = os.path.join(build_dir, "test_build")
    if platform.system() == "Windows":
        compile_target += ".exe"

    if compiler == "cl" or (compiler and compiler.endswith("cl.exe")):
        print("Using MSVC 'cl' to build a quick test (requires Developer Command Prompt).")
        if not src_candidate or not os.path.exists(test_candidate):
            print("Missing source or test files for direct cl compile.")
            return False
        try:
            run(["cl", "/I" + include_dir, "/Fe:" + compile_target, test_candidate, src_candidate])
        except RuntimeError as e:
            print(e)
            return False
    else:
        print(f"Using compiler: {compiler}")
        if not src_candidate or not os.path.exists(test_candidate):
            print("Missing source or test files for direct gcc/clang compile.")
            return False
        cmd = [compiler, "-I" + include_dir, "-o", compile_target, test_candidate, src_candidate, "-Wall", "-Wextra"]
        try:
            run(cmd)
        except RuntimeError as e:
            print(e)
            return False

    print("Direct compile succeeded. Running test...")
    try:
        run([compile_target], cwd=None)
    except RuntimeError as e:
        print("Test execution failed:", e)
        return False

    return True


def main():
    parser = argparse.ArgumentParser(description="Cross-platform build script")
    parser.add_argument("--config", default="Debug", help="Build configuration (Debug/Release)")
    parser.add_argument("--generator", default=None, help="CMake generator to try on Windows")
    parser.add_argument("--no-cmake", action="store_true", help="Skip using CMake and try direct compiler fallback")
    parser.add_argument("--ci", action="store_true", help="Non-interactive (CI) mode")
    args = parser.parse_args()

    script_dir = os.path.dirname(os.path.abspath(__file__))
    root = os.path.abspath(os.path.join(script_dir, ".."))

    print("=" * 60)
    print("XPlatformSHM: Cross-platform build script (merged)")
    print("Repository root:", root)
    print("Platform:", platform.system())
    print("Using CMake:", bool(shutil.which("cmake")))
    print("=" * 60)

    if args.no_cmake:
        print("Skipping CMake as requested (--no-cmake).")
        ok = try_direct_compile(root, ci=args.ci)
        if not ok:
            sys.exit(1)
        print("Done.")
        return

    if shutil.which("cmake") is None:
        print("CMake not found in PATH. Attempting direct compiler fallback.")
        ok = try_direct_compile(root, ci=args.ci)
        if not ok:
            print("ERROR: Build failed - CMake not available and direct compile failed.")
            sys.exit(1)
        return

    system = platform.system()

    try:
        if system == "Windows":
            build_dir = os.path.join(root, "win_build")
            os.makedirs(build_dir, exist_ok=True)

            gen = args.generator or "Visual Studio 16 2019"
            print("Running CMake configuration (generator=%s)..." % gen)
            try:
                run(["cmake", "..", "-G", gen, "-A", "x64"], cwd=build_dir)
            except RuntimeError:
                print("Visual Studio generator failed or unavailable, trying default generator...")
                run(["cmake", ".."], cwd=build_dir)

            print()
            print("Building project (config=%s)..." % args.config)
            try:
                run(["cmake", "--build", ".", "--config", args.config], cwd=build_dir)
            except RuntimeError:
                if args.config.lower() == "debug":
                    print("Debug build failed. Trying Release...")
                    run(["cmake", "--build", ".", "--config", "Release"], cwd=build_dir)
                else:
                    raise

        else:
            build_dir = os.path.join(root, "linux_build")
            os.makedirs(build_dir, exist_ok=True)
            print("Running CMake configuration...")
            run(["cmake", "..", "-DCMAKE_BUILD_TYPE=" + args.config], cwd=build_dir)

            print()
            print("Building project with make...")
            cpus = str(max(1, multiprocessing.cpu_count()))
            run(["make", "-j" + cpus], cwd=build_dir)

    except RuntimeError as e:
        print("Build failed:", e)
        print("Attempting fallback to direct compiler compile...")
        ok = try_direct_compile(root, ci=args.ci)
        if not ok:
            print("ERROR: Both CMake build and direct compile failed.")
            sys.exit(1)
        else:
            print("Fallback direct compile succeeded.")

    print()
    print("Build completed successfully.")

    if not args.ci:
        if system == "Windows":
            print("Note: For more options, run: scripts\\build.py --help")
        else:
            print("Note: For more options, run: ./scripts/build.py --help")


if __name__ == "__main__":
    main()