#!/usr/bin/env python3
"""Build and run the complete feature suite, optionally with sanitizers or AOT."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--asmjit-dir", type=Path)
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--sanitizer", choices=("address", "thread"))
    parser.add_argument("--aot", action="store_true")
    args = parser.parse_args()
    project = Path(__file__).resolve().parent
    build = args.build_dir.resolve()
    logs = build / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    # The script-builder tests deliberately resolve ../bin/./scripts.
    work = build / "work" / "bin"
    work.mkdir(parents=True, exist_ok=True)
    # Give each build its own writable fixtures, including temporary script files.
    shutil.copytree(project.parent.parent / "bin" / "scripts", work / "scripts", dirs_exist_ok=True)
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("AS_JIT_", "AS_TEST_JIT_"))}
    env["AS_TEST_JIT_UNBUFFERED"] = "1"
    env["ASAN_OPTIONS"] = "halt_on_error=1:abort_on_error=1:alloc_dealloc_mismatch=1"
    env["TSAN_OPTIONS"] = "halt_on_error=1:abort_on_error=1"

    def run(name, command, extra=None):
        path = logs / (name + ".log")
        print(name + ": " + str(path), flush=True)
        with path.open("w") as output:
            result = subprocess.run([str(s) for s in command], cwd=work,
                                    env=dict(env, **(extra or {})), stdout=output,
                                    stderr=subprocess.STDOUT)
        text = path.read_text(errors="replace")
        if result.returncode:
            print(text[-12000:], file=sys.stderr)
            raise RuntimeError(f"{name} exited with {result.returncode}; see {path}")
        return text

    configure = ["cmake", "-S", project, "-B", build, "-G", "Ninja",
                 "-DAS_TEST_JIT=ON", "-DBUILD_SHARED_LIBS=OFF",
                 "-DCMAKE_PROJECT_test_feature_INCLUDE=",
                 "-DCMAKE_BUILD_TYPE=" + ("Debug" if args.sanitizer == "address" else
                                          "RelWithDebInfo" if args.sanitizer else "Release"),
                 "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=" + str(build / "bin")]
    flags = "-fsanitize=" + args.sanitizer if args.sanitizer else ""
    configure += ["-DCMAKE_C_FLAGS=" + flags, "-DCMAKE_CXX_FLAGS=" + flags]
    if shutil.which("ccache"):
        configure += ["-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"]
    if args.asmjit_dir:
        configure += ["-DAS_JIT_ASMJIT_DIR=" + str(args.asmjit_dir.resolve())]
    compile_command = ["cmake", "--build", build, "--parallel", args.jobs]
    run("configure", configure + ["-DAS_JIT_AOT_DIR="])
    run("build", compile_command)
    executable = build / "bin" / ("test_feature.exe" if os.name == "nt" else "test_feature")

    def test(name, extra=None, full=True, native=False, aot=False, only_aot=False):
        text = run(name, [executable], extra)
        marker = "All of the tests passed with success." if full else "-- TestJIT passed"
        if marker not in text or "could not be written" in text:
            raise RuntimeError(f"{name} did not finish successfully")
        if native or aot:
            stats = re.search(r"JIT: (\d+) functions compiled, (\d+) failed,.*? (\d+) ahead of time", text)
            if not stats:
                raise RuntimeError(f"{name} produced no JIT statistics")
            compiled, failed, ahead = map(int, stats.groups())
            if failed or (native and not compiled) or (aot and not ahead) or (only_aot and compiled):
                raise RuntimeError(f"{name} used an unexpected compilation path: {stats.group()}")
            print(f"  native={compiled}, AOT={ahead}, failed={failed}", flush=True)

    generated = build / "generated-aot"
    if args.aot:
        # Only remove this driver's previous generated files, never another build.
        if generated.exists():
            shutil.rmtree(generated)
        generated.mkdir()
    test("jit-full", {"AS_JIT_AOT_OUTPUT": str(generated)} if args.aot else None, native=True)
    test("vm-full", {"AS_JIT_DISABLE": "1"})
    test("vm-contracts", {"AS_JIT_DISABLE": "1", "AS_TEST_JIT_ONLY": "aot-contracts"}, full=False)
    test("fallback-full", {"AS_JIT_FLAGS": "64"}, native=True)
    if args.aot:
        if not (generated / "jit_aot_functions.cpp").is_file():
            raise RuntimeError("AOT generation did not produce its function table")
        run("configure-aot", configure + ["-DAS_JIT_AOT_DIR=" + str(generated)])
        run("build-aot", compile_command)
        test("aot-full", {"AS_JIT_FLAGS": "256"}, aot=True, only_aot=True)
        contracts = {"AS_TEST_JIT_ONLY": "aot-contracts", "AS_JIT_REQUIRE_AOT": "1"}
        test("aot-contracts", dict(contracts, AS_JIT_FLAGS="256"), full=False, aot=True, only_aot=True)
        test("aot-size-mismatch", dict(contracts, AS_JIT_FLAGS="256", AS_JIT_AOT_MISMATCH="1"),
             full=False, aot=True, only_aot=True)
        test("aot-jit-size-mismatch", dict(contracts, AS_JIT_AOT_MISMATCH="1"),
             full=False, native=True, aot=True)
        # Both halves of the generated table must interoperate with freshly JITted code.
        for offset in ("0", "1"):
            test("mixed-full-" + offset, {"AS_JIT_AOT_EVERY": "2", "AS_JIT_AOT_OFFSET": offset},
                 native=True, aot=True)
    print("All requested JIT validation passed.", flush=True)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError) as error:
        sys.exit(str(error))
