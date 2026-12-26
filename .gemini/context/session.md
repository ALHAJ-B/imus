Current Session

«This file contains temporary working context. Update it as work progresses.
Do not treat this file as permanent architecture or project history.»

Current Project State

IMUS has a working analysis pipeline covering:

- Repository file discovery and ingestion.
- Clang and Tree-sitter frontends.
- IR construction and TypeTable integration.
- Cross-file symbol and reference reconciliation.
- Call graph generation.
- CFG, DFG, and PDG construction.
- Two-tier JSON export.
- A graph UI with repository-level and function-level views.

See "architecture.md" for the benchmark-backed pipeline and "status.md" for implementation status.

Current Development Priorities

Primary workstream: Core engineering

The user is currently responsible for core engineering and performance work.

Areas include:

- Analysis correctness.
- IR and reconciliation improvements.
- Symbol and type lookup performance.
- CFG, DFG, and PDG correctness and performance.
- Pipeline optimization.
- Benchmarking and regression testing.

Do not independently redesign or modify these areas unless explicitly requested.

Your workstream: Product integration

Focus on completing the parts that make IMUS usable as an actual application.

Priority areas:

1. CLI integration
   
   - Verify the standalone CLI implementation.
   - Connect repository ingestion to the complete analysis pipeline.
   - Connect analysis results to the two-tier JSON exporter.
   - Ensure output directories and paths are handled correctly.
   - Verify that the CLI works on arbitrary local repositories, not just the benchmark harness.

2. Graph UI
   
   - Integrate the UI with the actual exporter output.
   - Preserve the existing "analysis.html" and "analysis.js" architecture unless investigation demonstrates a need to change it.
   - Ensure repository-level views work.
   - Ensure users can switch between graph types.
   - Ensure function-level CFG, DFG, and PDG views work.
   - Verify navigation from repository overview to individual functions.

3. Cleanup and validation
   
   - Identify obsolete code and redundant export paths.
   - Remove or isolate legacy behavior only after verifying its purpose.
   - Improve build and run instructions.
   - Test the complete CLI-to-UI workflow.

Queued Tasks (user-requested 2026-12-24; COMPLETED 2026-12-25)

1. CLI completion and wiring — IMPLEMENTED & VERIFIED
   - `build/imus` built via `make imus`.
   - `imus analyse` (and alias `imus analysis`) runs full pipeline (ingestion -> reconciliation -> calls/refs -> CFG -> DFG -> PDG -> two-tier export to `.imus/` or `-o <DIR>`).
   - `imus visualize` serves `graph-ui/` + export directory via dual-root local HTTP server and opens browser (supports `-i/--input`, `-p/--port`, `--no-open`).
2. Edge color redesign (graph-ui) — IMPLEMENTED & VERIFIED
   - Updated `graph-ui/analysis.html` CSS, SVG `<marker>` arrows, and Graph Legend to a high-contrast 360-degree palette (`Call` `#15803d`, `Include` `#ea580c`, `Decl/Ref` `#c026d3`, `Data Flow` `#0066ff`, `Control Dep` `#dc2626`, `Memory Dep` `#9333ea` dashed, `Control Flow` `#334155`, `Unresolved` `#ca8a04` dashed, `Type Ref` `#0d9488` dotted).
3. Focus/dim highlight (graph-ui) — IMPLEMENTED & VERIFIED
   - Implemented directional upstream+downstream transitive BFS in `graph-ui/analysis.js` + dim CSS in `graph-ui/analysis.html`: hover previews, click pins (hover never overrides pin), clicking same node / empty canvas / Escape unpins.

Constraints: preserve the `analysis.html`/`analysis.js` architecture and the export contract; verify the CLI/UI source before editing.

Current Export/UI Contract

The current benchmark-backed export design uses:

- "project.analysis.json" for repository-level information.
- "functions/fn_<id>.json" for individual function graphs.

The UI currently lives in:

- "graph-ui/analysis.html"
- "graph-ui/analysis.js"

Repository-level views include:

- "REPO_MODULES"
- "REPO_SEMANTIC"
- "REPO_INCLUDES"
- "REPO_CALLS"

Function-level graph types include:

- CFG
- DFG
- PDG

The intended user experience is hierarchical:

Repository overview → files/modules/symbols → individual functions → selected analysis graph.

Users must be able to choose which graph to inspect rather than being restricted to one graph type.

Treat the benchmark-backed architecture as the current baseline. Verify the actual exporter and UI contracts in source before changing them.

Important Known Issues

The following issues have been identified in benchmarking. They are not automatically your responsibility to optimize.

- JSON export spends significant time repeatedly opening and reading source files.
- Some symbol and type lookups use linear scans.
- The benchmark harness performs a redundant legacy export.
- Large graph layouts can block the UI.
- SVG rendering becomes expensive for dense graphs.
- The function graph cache is currently unbounded.

Avoid duplicating the user's ongoing core optimization work. UI-specific integration and usability improvements remain within your scope.

Working Rules

- Read only the context documents relevant to the task.
- Inspect the actual implementation before making assumptions.
- Distinguish verified behavior from inferred behavior.
- Do not mark a feature implemented merely because its architecture is documented.
- Avoid broad refactors when a localized change is sufficient.
- Preserve existing interfaces unless a change is justified.
- Do not silently change the analysis/export contract.
- Test each meaningful change.
- Report failures and uncertainty honestly.

Session Handoff

Update this section at the end of each session.

Current task

**IMUS `v1.0.0` Released on `main` (`e44c46c`, tag `v1.0.0`; `curl` benchmark docs at `79383c0`).** All V1 core pipeline optimizations, standalone CLI, density-driven Graph UI (including 60 FPS `<canvas>` Dependency Structure Matrix), build/install system, repository cleanup, and cross-platform verification (macOS `arm64`, Alpine Linux `3.23.4 / aarch64 / musl`, Ubuntu, Codespaces) are complete and merged to `main`.

Progress

- VERIFIED (`IMPLEMENTED`): Standalone CLI (`build/imus` via `make imus`) supporting `analyse`/`analysis` (full L3 pipeline -> `.imus/`) and `visualize` (dual-root HTTP server + browser launch), plus updated `test_cli`.
- VERIFIED (`IMPLEMENTED`): `graph-ui` high-contrast edge color palette (`analysis.html`) and directional upstream+downstream transitive focus/dim highlight with hover preview and click-to-pin (`analysis.js`).
- VERIFIED (`IMPLEMENTED`): Issue #1 in `include/frontend.h`, `src/analysis/frontend_clang.c`, `src/analysis/ingestion.c`, `tests/test_benchmark.c`:
  - `ClangTypeEntityCache` (`O(1)` per-TU `CXCursor` hash table, caching positive matches and system-header misses).
  - `ClangFileCache` (`O(1)` per-TU `CXFile` hash table using `clang_getSpellingLocation` + pointer equality / `clang_File_isEqual`, zero per-cursor `clang_getFileName`).
  - `parse_c_clang_batch()`: `<pthread.h>` worker pool (one `CXIndex` per worker, private per-TU staging `IR*`), deterministic sorted main-thread merge with `CommittedEntityMap` header deduplication & `TypeTable` remapping, and orphan `.h` fallback.
- VERIFIED (Benchmark on Apple M1, `34/34 COMPLETE`, 1 warmup + 3 measured runs):
  - Phase 2 `Frontend Parse & IR/TU` wall time dropped from **`2,046.96 ms` → `152.84 ms`** (**`13.4×` speedup**, `92.5%` reduction; down to `1.03%` of core pipeline).
  - Total IMUS AST extraction + merge work dropped from `1,559.52 ms` → `329.92 ms` (`311.19 ms` AST walk + `18.73 ms` merge).
  - Libclang TUs parsed reduced from `34` → `18` (`14 .c` + `4 orphan .h`; `16 .h` extracted in-TU).

- VERIFIED (`IMPLEMENTED`): Issue #2 (Phase 8a JSON Export & System Resources) in `src/export/analysis_json.c` and `tests/test_custom.c`:
  - Lazy read-once `SourceFileCache` with single-pass `line_offsets[]` TOC (`O(1)` source range slicing).
  - Reusable `64 KiB` `setvbuf` output buffer + chunked span `fwrite` in `write_json_string_n()`.
  - Removed duplicate legacy per-function export loop from `tests/test_custom.c`.
  - Benchmark (Apple M1, `34/34 COMPLETE`, 1 warmup + 3 measured runs): Phase 8a dropped from **`8,245.11 ms` → `800.56 ms`** (**`10.3×` speedup**, `-90.3%`); Core Pipeline Total dropped from **`14,862.55 ms` → `7,492.12 ms`**.

- VERIFIED (`IMPLEMENTED`): Issue #3 (Part 1 — explicit 3-state `ResolutionState` stamp: `RES_UNCHECKED = 0`, `RES_INTERNAL`, `RES_EXTERNAL`) in `include/ir_base.h`, `include/ir_entity.h`, `src/ir/ir_entity.c`, `src/ir/ir_reconcile.c`, and `src/dfg/dfg.c`:
  - `ir_reconcile_symbols_ex`, `ir_resolve_calls`, and `ir_resolve_references` stamp every checked entity `RES_INTERNAL` or `RES_EXTERNAL`.
  - `dfg_resolve_reference()` returns `IR_INVALID_ID` immediately on `RES_EXTERNAL`, skipping repeated full-IR rescans while preserving fallback behavior for `RES_UNCHECKED`.
  - Benchmark (Apple M1, `34/34 COMPLETE`, 1 warmup + 3 measured runs): Phase 6 DFG dropped from **`4,489.36 ms` → `35.86 ms`** (**`125.2×` speedup**, `-99.2%`); Core Pipeline Total dropped from **`7,492.12 ms` → `3,174.63 ms`**.

- VERIFIED (`PARTIAL` on host macOS — `HAS_TREESITTER=0`): Clang-default + Tree-sitter fallback & Tree-sitter preprocessing improvements:
  - Added `fallback_to_treesitter` (`IRIngestionConfig`) and `fallback_files` (`IRIngestionReport`) in `include/ir_ingestion.h` and `src/analysis/ingestion.c`, enabled by default in `CLI/cli.c` (`imus analyse`) when `-f clang` is selected.
  - Added `TSMacroTable` (`preproc_function_def` / `#undef` macro-call filtering while recursing into macro arguments) and statement-level `#ifdef`/`#ifndef`/`#if`/`#elif`/`#else` tagged `IR_TYPE_IF_STMT` branch emission in `src/analysis/frontend_treesitter.c`.
  - Wired `src/cfg/cfg.c` (`cfg_handle_if`) to emit `CFG_CERTAINTY_POSSIBLE` edges for preprocessor-tagged (`name[0] == '#'`) branch entities.
  - Compiled & tested on host macOS (`make test_all`, `make imus`, CLI E2E); `frontend_treesitter.c` itself still needs `HAS_TREESITTER=1` compile/test verification in the Linux/Alpine VM.

- VERIFIED (`IMPLEMENTED` on macOS Apple Silicon): Installed Homebrew `tree-sitter` (`0.27.3`) + compiled `libtree-sitter-c.dylib` (`v0.23.4`), enabling `HAS_TREESITTER=1` on macOS; `make test_all` passed for BOTH `FRONTEND_CLANG` and `FRONTEND_TREE_SITTER` (0 warnings).
- VERIFIED (`IMPLEMENTED` on macOS; Alpine & Ubuntu/Debian bootstrap paths implemented but unverified in VM): Build, Dependency Management & Installation System:
  - `scripts/doctor.sh` (read-only diagnostics with `OK`/`MISSING`/`INCOMPATIBLE`/`UNKNOWN`/`NONE` + `--json`).
  - `scripts/bootstrap.sh` (consent-gated macOS/Debian/Alpine dependency bootstrap + `--check`).
  - `install.sh` & `uninstall.sh` (local/user/system/custom prefix install, manifest-scoped safe uninstall, post-install execution check).
  - Relocatable `share/imus/graph-ui` resolution in `CLI/cli.c` (`_NSGetExecutablePath` / `/proc/self/exe`), `Makefile` targets (`doctor`, `bootstrap`, `bootstrap-check`, `rebuild`, `install`, `install-user`, `install-local`, `uninstall`, `test_install`), `docs/build_and_install.md`, `README.md`, and `tests/test_install.sh` (10/10 PASS).

- VERIFIED (`IMPLEMENTED` on macOS; Ubuntu GCP VM exercised on `curl` 637 files & `sqlite`):
  - Fixed glibc `realpath()` feature macros (`_DEFAULT_SOURCE 1`, `_XOPEN_SOURCE 700`) in `src/analysis/frontend_clang.c` and `CLI/cli.c` (`99b5609`).
  - Fixed 25+ min partial-ingestion hang (`src/dfg/dfg.c` TU-scoped fallback, `src/export/analysis_json.c` `O(N)` file tally + `collect_function_bundle_symbols()`, `CLI/cli.c` `[1/4]`–`[4/4]` live progress) (`87aace1`). Phase 8a dropped `804.79 ms -> 535.25 ms` on IMUS repo.
  - Fixed remote VM / GCP visualizer networking & auto-load (`CLI/cli.h`, `CLI/cli.c`, `graph-ui/analysis.js`): `-H/--host`, `ThreadingHTTPServer`, `/` 302 redirect (`ead2a18`), HTTP `/data/project.analysis.json` auto-load fallback (`46a5838`), `gzip` compression, `Cache-Control: no-cache`, and `BrokenPipeError` suppression (`738fae2`).
  - Fixed Safari pan/zoom freeze, `curl/lib/` ELK/DOM crash, and dense-graph hairball (`graph-ui/analysis.html`, `graph-ui/analysis.js`): removed per-node SVG `drop-shadow`, hierarchical sub-module collapsing in `buildModuleInternalGraph()`, `computeFastGridLayout()` safeguard (`>120` nodes or `>350` edges), `.dense-graph` mode (`>80` edges) (`738fae2`), and on-demand edge rendering (`focus-edge-layer`, capped at 220 edges) for large graphs (`bdc8c41`).
  - Added `--allow-partial-reconcile` (`include/ir_ingestion.h`, `src/analysis/ingestion.c`, `CLI/cli.h`, `CLI/cli.c`, `tests/test_cli.c`) so best-effort cross-file symbol reconciliation & call resolution can run on partial repos (`081528a`).
  - Documented all findings and fixes in `docs/optimizations.md` (Section 5).

Files changed

- `CLI/cli.h`, `CLI/cli.c`, `tests/test_cli.c`, `Makefile`
- `graph-ui/analysis.html`, `graph-ui/analysis.js`
- `include/frontend.h`, `src/analysis/frontend_clang.c`, `src/analysis/ingestion.c`, `tests/test_benchmark.c`
- `src/export/analysis_json.c`, `tests/test_custom.c`
- `include/ir_base.h`, `include/ir_entity.h`, `src/ir/ir_entity.c`, `src/ir/ir_reconcile.c`, `src/dfg/dfg.c`
- `include/ir_ingestion.h`, `src/analysis/frontend_treesitter.c`, `src/cfg/cfg.c`
- `scripts/doctor.sh`, `scripts/bootstrap.sh`, `install.sh`, `uninstall.sh`, `tests/test_install.sh`, `docs/build_and_install.md`, `docs/optimizations.md`, `README.md`
- `.gemini/context/session.md`, `.gemini/context/status.md`

Tests

- `make test_all` — PASSED (0 warnings; both `FRONTEND_CLANG` and `FRONTEND_TREE_SITTER`).
- `make imus` — PASSED (`build/imus` built with 0 warnings; verified `--allow-partial-reconcile` emits `"symbols_reconciled":true,"calls_resolved":true`).
- `make test_install` — PASSED (10/10).
- `node --check graph-ui/analysis.js` — PASSED.
- `make test_benchmark DIR=. BENCH_FRONTEND=clang BENCH_VIZ=0 BENCH_BROWSER=0` — PASSED (`35/35 COMPLETE`, Phase 2 `110.24 ms`, Phase 6 `35.23 ms`, Phase 8a `535.25 ms`).

Handoff: Status of SQLite & Large-Repo Issues

1. **Header Discovery, System-Header Shadowing & `--compile-commands` — IMPLEMENTED & VERIFIED:**
   - `cli_collect_include_dirs_ex()` in `CLI/cli.c` skips bundled libc shim dirs (e.g. `ext/wasm/libc/include/time.h`), uses `-I` only for root & top-level `include/`, and uses `-idirafter` for deeper header dirs.
   - `cli_load_compile_commands()` in `CLI/cli.c` extracts deduplicated `-I`/`-isystem`/`-iquote`/`-idirafter`/`-D`/`-U`/`-std=` flags from `compile_commands.json` (resolving relative paths against `"directory"`).
2. **Test Directory Discovery (`test/` vs `tests/`) — IMPLEMENTED & VERIFIED:**
   - `CLI/cli.c` now excludes both `"tests"` and `"test"` by default unless `--include-tests` is passed.
3. **Tree-sitter Fallback Tolerance on Macro-Heavy C Files — IMPLEMENTED & VERIFIED:**
   - `src/analysis/ingestion.c` now accepts `IR_STATUS_PARTIAL` on Clang → Tree-sitter fallback when real declarations are extracted (`entities_after > entities_before + 1`), while keeping strict `IR_STATUS_VALID` for explicit `-f treesitter`.
4. **Issue #3 Part 2 (`O(1)` Indexed Symbol Lookup) & Default Partial Reconciliation — IMPLEMENTED & VERIFIED:**
   - Added `NameSymbolIndex` in `src/ir/ir_reconcile.c` (`4a`: `21.65 -> 1.13 ms`, `4b`: `850.77 -> 1.98 ms`, `4c`: `967.45 -> 5.46 ms` — **`214.7x` faster**) and `ExportFuncDeclIndex` in `src/export/analysis_json.c` (`8a`: `535.25 -> 337.44 ms`). Core pipeline wall time is now **`1,654.09 ms`** (`9.0x` faster than original `14.86 s`).
   - Enabled `allow_partial_reconcile = true` by default in `CLI/cli.c` (`imus analyse`) so `CALL`/`DECLARES`/`GLOBAL_REF`/`FUNC_REF` graphs work on partial repos (`curl`, `sqlite`) out-of-the-box (`--no-reconcile` disables).
5. **Density-Driven Graph Representations & Interactive `<canvas>` DSM — IMPLEMENTED & VERIFIED:**
   - Added `View` toolbar selector (`Auto (Density) | Node-Link (ELK) | Focus Grid | Matrix (DSM)`) and Retina `<canvas>` Dependency Structure Matrix in `graph-ui/analysis.html` & `graph-ui/analysis.js`. High-density structural graphs (`E > 400`, `V > 150`, or `E/V > 4.0`) auto-switch to the 60 FPS viewport-culled DSM with mutual-cycle highlights, hover tooltips, pan/zoom, click-to-inspect, and double-click drill-down.
6. **V1 Pre-Release Cleanup, Release & Cross-Platform Verification — VERIFIED (`e44c46c`, `79383c0`):**
   - Untracked `.imus/` (`409` files, `81 MiB`) and `code_review_webpage/` (`34` files, kept locally and added to `.gitignore`); removed `5` tracked binaries in `experiments/003-elf/`, empty `src/analysis/benchmark/benchmark.{c,h}`, empty `__init__.py` stubs, and unreferenced `tests/test0_imus.c`.
   - Rewrote `README.md` (renamed to IMUS; added What Is Not Included in V1, Known Limitations & Issues You May Face, CLI reference, DSM guide, IMUS & `curl` benchmarks), updated `docs/build_and_install.md`, `docs/optimizations.md` (Section 6 `curl` per-phase benchmark), `.gemini/context/architecture.md`, and `.gemini/context/status.md`, and added explicit `--include` unimplemented warning in `CLI/cli.c`.
   - Merged `optimizations` → `main` (`--no-ff`), tagged `v1.0.0`, and pushed `optimizations`, `main`, and `v1.0.0` to `origin`.
   - **Verified macOS (`arm64`):** `make doctor` READY, `make test_all`, `make imus`, `make test_install` (10/10), `node --check graph-ui/analysis.js`, `curl` full CLI (`637/637 COMPLETE`, `402,546` entities, `4,896` fns in `29.49 s`), and `curl` pure-Clang `test_benchmark` (`11.40 s` wall, `442.80 MiB` JSON at `~164 MiB/s`).
   - **Verified Alpine Linux (`3.23.4 / aarch64 / musl` in Lima `kernal-dev`):** `make BUILD_DIR=build-lima doctor` READY, `test_all` (Clang + Tree-sitter, 0 warnings), `imus`, and `test_install` (10/10).

Remaining Post-V1 Work & Known Limitations

- **Google Cloud VM browser viewing (`PARTIAL`):** GCP/Cloud Shell web-proxy graph viewing is not yet reliable without manual SSH port forwarding (`gcloud compute ssh <VM> -- -N -L 8080:127.0.0.1:8080`).
- **Phase 7 PDG Build & Validation:** Now `69.1%` (`1,143.59 ms`) of IMUS's `1.65 s` runtime (dominated by giant functions like `ts_walk_cst_ex` at `809 ms`).
- **Per-TU `compile_commands.json` flags:** Currently aggregates project-wide `-I`/`-D`/`-std=` flags rather than per-file flag maps.
- **Unimplemented `--include <PATTERN>`** (prints warning) and **unbounded `app.functionCache`** in `graph-ui/analysis.js`.
- **Offline Node-Link mode:** `ELK.js 0.9.3` is loaded from CDN (Matrix DSM works offline).
- **CFG/DFG/PDG exhaustive C11 edge-case completeness:** `UNKNOWN` beyond unit/integration suites.

Next action

Choose the first post-V1 (V1.1 / V2) milestone: e.g., Phase 7 PDG optimization on large functions, per-TU `compile_commands.json` isolation, bounded UI `functionCache` + local ELK.js bundling for offline use, or beginning the next architectural phase.
