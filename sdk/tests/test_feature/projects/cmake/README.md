# JIT verification

Run the same driver used by `.github/workflows/jit-validation.yml`:

```sh
python3 sdk/tests/test_feature/projects/cmake/verify_jit.py \
  --build-dir /tmp/angelscript-jit-asan --sanitizer address --jobs 2
python3 sdk/tests/test_feature/projects/cmake/verify_jit.py \
  --build-dir /tmp/angelscript-jit-tsan --sanitizer thread --jobs 2
python3 sdk/tests/test_feature/projects/cmake/verify_jit.py \
  --build-dir /tmp/angelscript-jit-aot --aot --jobs 2
```

Use `/Volumes/RamBuild/angelscript-jit-<configuration>` when the RAM disk is
available. Builds are incremental and use `ccache` when installed. Engine and JIT
libraries are static because the JIT accesses internal engine symbols. Add
`--asmjit-dir /path/to/asmjit` to use an existing checkout of the pinned dependency.
Set `CC` and `CXX` when initially configuring a build to select the compiler.

Every invocation runs the complete feature suite with JIT, with the VM, and with
direct native system calls disabled. It also runs the calling/context contracts
in VM mode. Each build owns its writable test fixtures and stores command output
under `logs/`. Any sanitizer diagnostic terminates the run; no suppressions are
installed. Sanitizers instrument the engine, helpers, and compiled AOT C++; they
do not instrument instructions emitted at runtime by AsmJit.

`--aot` generates C++ from the full JIT run, rebuilds the executable with that
table, and runs the full suite in AOT-only mode (unmatched functions use the VM).
Dedicated contracts require exact AOT hits across separate engines with shifted
function IDs and verify value types, methods, handles, funcdefs, and context state
transitions. They also copy 1-, 3-, 5-, and 7-byte POD objects without touching
adjacent bytes, both before and after saving/loading bytecode. A registration-size
mismatch must reject the cached entry; both VM
and JIT fallback paths are exercised. Two further complete runs load alternating
halves of the AOT table, checking JIT/AOT interoperability in both directions.
Statistics must show the expected compilation path, as well as passing tests.

The sanitizer and AOT options can be combined. CI runs ASan and TSan on Linux x64,
AOT on Linux x64, and the combined ASan/AOT workflow on macOS ARM64. The existing
normal-build workflow retains the other native JIT platform configurations.
