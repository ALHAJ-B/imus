# `os_programs` Analysis Profile

## Scope

The initial analyzer run is C-only. It discovers production `.c` and `.h` files,
ignores hidden directories, and excludes directories named `build` and `tests`.
Assembly is deliberately out of scope: `runtime/ffi.s` is x86-64, while
`runtime/ffi_arm64.s` uses the Darwin/Mach-O ABI; neither is an AArch64 Linux
assembly input for the Alpine Lima VM. The analysis makes no claims about FFI
assembly behavior.

The analyzer receives the target Makefile's include directories and `-pthread`.
The Tree-sitter frontend interprets the target's inactive C++-only
`__cplusplus` guards and undefined `VM_CUSTOM_EXTENSION_CASES` block as
inactive for this C profile.

## Project analysis

From the analyzer repository root, run:

```sh
limactl shell kernal-dev -- sh -lc \
  'cd /Users/lorokirito/workstation/code_review/ai-code-reviewer && make BUILD_DIR=build-lima OS_PROGRAMS_ROOT=../../os_programs test_os_programs'
```

The target analyzes every discovered source with both frontends, verifies
complete ingestion, cross-file definitions, linkage, resolved and unresolved
calls, then builds CFGs and DFGs for all functions. It validates PDGs and
exports operation-level graphs for `my_malloc`, `vm_run`, and `stack_push`.
Exports are written under `build-lima/os_programs_graphs/` and can be loaded
from `graph-ui/analysis.html`.

The verified run covered 45 production `.c`/`.h` files with zero parse failures
for either frontend. Clang reported 194 functions, 152 cross-file definitions,
166 resolved calls, and 477 unresolved calls; Tree-sitter reported 194
functions, 152 cross-file definitions, 285 resolved calls, and 567 unresolved
calls. Both produced 194 CFGs and 194 DFGs, and all six representative PDGs
contained data and control dependencies and passed PDG validation. The
frontends' differing linkage/call counts are preserved as visible
implementation differences rather than treated as equivalent outputs.

## Target test baseline

`os_programs/Makefile` now has a `test` target that builds its binaries and runs
the freshly selected tests; `-B` forces a clean rebuild into an isolated output
directory:

```sh
limactl shell kernal-dev -- sh -lc \
  'cd /Users/lorokirito/workstation/os_programs && make -B BUILD_DIR=/tmp/os_programs_validation_authoritative test'
```

The first aarch64 Alpine run is not green: the custom allocator's `sbrk`
backend fails with `ENOMEM` in this Lima environment. Consequently the
interface, arena, debug, mutex, dual-heap, and allocation stress tests fail.
The stress and dual-heap tests were tightened so null allocations cannot be
reported as successful fastbin reuse or heap independence. This is a target
allocator/runtime baseline issue, not an ingestion or graph-analysis failure.

This command covers the current allocator-oriented Makefile suite only. The
existing VM/FFI shell runners still are not authoritative for this platform;
the FFI tests remain excluded until a Linux-compatible AArch64 FFI path or a
matching x86-64 environment is available.
