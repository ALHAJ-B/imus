# IMUS Optimization & Engineering Report (`optimizations` Branch)

> [!NOTE]
> **Measurement Discipline:** All timing numbers below were captured with `make test_benchmark DIR=. BENCH_FRONTEND=clang BENCH_VIZ=0 BENCH_BROWSER=0` (`1` warmup + `3` measured runs, `CLOCK_MONOTONIC`, `CLOCK_PROCESS_CPUTIME_ID`, Apple M1 `arm64`, macOS, LLVM/Clang `23.1.7`, `-std=c11 -O2 -g`). Every optimization preserved `100%` of IR, CFG, DFG, PDG, and JSON export semantics, verified by `make test_all` and `make test_install`.

---

## 1. Executive Summary

Starting from the unmodified C11 pipeline baseline on the `optimizations` branch (`13,176.33 ms` core pipeline wall time on Apple M1; `17,773.93 ms` full `test_custom` with duplicate legacy export), three targeted core-engine optimizations reduced end-to-end core pipeline wall time to **`3,174.63 ms`** (**`4.15×` faster overall**, **`-75.9%` wall time**; **`5.60×` faster** vs. the original `17.77 s` `test_custom` run) — even while analyzing **`+18%` more IR entities** (`40,262 → 47,508`) and **`+45` more functions** (`365 → 410`) added by the new CLI and frontend code.

| Optimization Milestone | Targeted Phase | Before (ms) | After (ms) | Stage Speedup |
| :--- | :--- | ---: | ---: | ---: |
| **Issue #1:** `O(1)` Type/Cursor Cache + `CXFile` Cache + `.c`-Only TUs + 8-Thread Staging | `2. Frontend Parse & IR/TU` | `2,046.96` | **`149.80`** | **`13.7×` faster (`-92.7%`)** |
| **Issue #2:** Read-Once `SourceFileCache` (`line_offsets[]`) + `64 KiB` `setvbuf` + Chunked `fwrite` | `8a. Two-Tier JSON Export` | `8,245.11` *(pre-Issue #2)* | **`804.79`** | **`10.2×` faster (`-90.2%`)** |
| **Issue #2 (Cleanup):** Removed duplicate legacy per-function export loop (`test_custom.c`) | `8b. Legacy Dup Export` | `6,888.46` *(484.5 MiB)* | **`0.00`** *(removed)* | **Eliminated (`-484.5 MiB`)** |
| **Issue #3 (Part 1):** Explicit 3-State `ResolutionState` (`RES_UNCHECKED / INTERNAL / EXTERNAL`) | `6. DFG & Alias Fixpoint` | `4,489.36` | **`35.86`** | **`125.2×` faster (`-99.2%`)** |
| **Combined Core Pipeline (Phases 1–8a)** | **Total Wall Time** | **`13,176.33`** | **`3,174.63`** | **`4.15×` faster (`-75.9%`)** |

---

## 2. Benchmark Comparison: Original vs. Optimized

### A. Per-Phase Progression (Mean Wall Time in ms, Apple M1, `1 Warmup + 3 Measured Runs`)

| Pipeline Phase | Original Report (`docs/imus_performance_benchmark.md`, 35 files, 46.5K ent) | Step #0 Baseline (`optimizations` start, 34 files, 40.3K ent) | After Issue #1 (34 files, 46.8K ent) | After Issue #2 (34 files, 47.4K ent) | **Final Optimized (After Issue #3 Pt 1, 34 files, 47.5K ent)** | % of Final Core |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| **1. File Discovery & Sort** | `3.17` | `2.55` | `2.42` | `2.28` | **`2.48`** | `0.08%` |
| **2. Frontend Parse & IR/TU** | `1,555.80` | `2,046.96` | `152.84` | `146.79` | **`149.80`** | **`4.72%`** |
| **3. Syntactic `#include` Resolution** | `0.08` | `0.12` | `0.21` | `0.20` | **`0.20`** | `0.01%` |
| **4a. Symbol Reconciliation** | `15.19` | `20.89` | `29.01` | `28.16` | **`29.32`** | `0.92%` |
| **4b. Call-Site Resolution** | `488.45` | `480.95` | `717.66` | `716.30` | **`775.24`** | **`24.42%`** |
| **4c. Reference Resolution** | `610.32` | `651.51` | `919.74` | `888.82` | **`958.70`** | **`30.20%`** |
| **5. CFG Construction** | `1.36` | `1.99` | `2.26` | `2.26` | **`2.06`** | `0.06%` |
| **6. DFG & Alias Fixpoint** | `3,262.92` | `3,205.32` | `4,373.96` | `4,489.36` | **`35.86`** | **`1.13%`** |
| **7. PDG Build & Validation** | `407.73` | `305.35` | `419.17` | `417.21` | **`416.02`** | `13.10%` |
| **8a. Two-Tier JSON Export** | `4,540.32` | `6,460.54` | `8,245.11` | `800.56` | **`804.79`** | `25.35%` |
| **Core Pipeline Total (Wall)** | **`10,885.47`** | **`13,176.33`** | `14,862.55` | `7,492.12` | **`3,174.63`** | **`100.00%`** |
| **8b. Legacy Dup Export (`test_custom`)** | `6,888.46` | *(OFF)* | *(OFF)* | *(Removed)* | *(Removed)* | — |
| **Process CPU Time** | `17,320.03` | `13,047.95` | `15,518.53` | `8,168.56` | **`3,851.71`** | — |

> [!TIP]
> **Why intermediate columns (`After Issue #1`) showed higher Phase 4b/4c/6/8a times:** Between Step #0 and Issue #1, we added ~1,200 lines of batch-parsing code to `frontend_clang.c` and ~800 lines of full CLI orchestration to `CLI/cli.c`, increasing the self-analyzed codebase from `40,262` entities (`365` functions) to `47,508` entities (`410` functions). Even on that larger codebase, final total wall time dropped to **`3,174.63 ms`**.

### B. Diagnostic Step #0 Breakdown: `libclang` vs. `IMUS AST Extraction`

Before touching any frontend code, `parse_c_clang_timed()` was added to measure where Phase 2 time actually went:

| Sub-Phase | Step #0 Baseline (Single-Threaded, 34 TUs) | Final Optimized (8 Threads, 18 TUs) | Notes |
| :--- | ---: | ---: | :--- |
| **Phase 2 Wall Time** | **`2,046.96 ms`** | **`149.80 ms`** | **`13.7×` wall-clock speedup** |
| `libclang` Phases 1–7 + dispose (all threads sum) | `487.43 ms` (`23.8%`) | `571.46 ms` (`63.4%` of work) | `~70 ms` wall across 8 threads; `16` headers no longer parsed standalone |
| `IMUS AST Extraction` + merge (all threads sum) | **`1,559.52 ms` (`76.2%`)** | **`330.37 ms`** (`311.82` walk + `18.55` merge) | **`4.7×` less total CPU work** after removing `O(N^2)` global type scans |
| Standalone `.h` TUs parsed | `20` (`165.06 ms`) | **`4` orphan `.h` only** | `16` headers extracted in-TU inside `.c` parses |

### C. Slowest-File & Slowest-Function Hotspots (Before vs. After)

| Hotspot | Step #0 Baseline | Final Optimized | Speedup |
| :--- | ---: | ---: | ---: |
| `src/dfg/dfg.c` (`11,298` ent) — IMUS AST extraction | `509.15 ms` | **`52.96 ms`** | **`9.6×` faster** |
| `src/export/analysis_json.c` (`6,557` ent) — IMUS AST extraction | `299.81 ms` | **`48.85 ms`** | **`6.1×` faster** |
| `src/ir/ir.c` (`2,207` ent) — IMUS AST extraction | `138.75 ms` | **`19.11 ms`** | **`7.3×` faster** |
| `clang_ast_visitor` — DFG build time | `433.82 ms` | **`2.77 ms`** | **`156.6×` faster** |
| `analysis_write_project_index_json` — DFG build time | `316.63 ms` | **`2.58 ms`** | **`122.7×` faster** |
| `eval_expr_source` — DFG build time | `144.36 ms` | **`2.57 ms`** | **`56.2×` faster** |

---

## 3. Detailed Summary of Changes

### 3.1 Mandatory Diagnostic Step #0 (`parse_c_clang_timed`)
* **Files:** [`include/frontend.h`](../include/frontend.h), [`src/analysis/frontend_clang.c`](../src/analysis/frontend_clang.c), [`tests/test_benchmark.c`](../tests/test_benchmark.c)
* Added `ClangParseTimings` (`libclang_parse_ns`, `imus_extract_ns`, `libclang_dispose_ns`) and `parse_c_clang_timed()` while keeping `parse_c_clang()` backwards-compatible.
* Updated `test_benchmark.c` (stdout + `pipeline_benchmark.json`) to report `libclang` vs. `IMUS AST Extraction` alongside total Phase 2 parse time and per-file splits.
* **Key finding:** `IMUS AST Extraction` consumed **`76.2%`** (`1,559.52 ms`) of Phase 2 due to `clang_find_type_entity()` linearly scanning all accumulated `ir_entity_count(ir)` entities (and missing every time on system typedefs like `size_t` / `uint32_t`).

### 3.2 Issue #1 — Clang Frontend TU Redundancy, `O(1)` Caches & Parallel Staging
* **Files:** [`include/frontend.h`](../include/frontend.h), [`src/analysis/frontend_clang.c`](../src/analysis/frontend_clang.c), [`src/analysis/ingestion.c`](../src/analysis/ingestion.c), [`tests/test_benchmark.c`](../tests/test_benchmark.c), [`Makefile`](../Makefile)
* **`ClangTypeEntityCache` (`O(1)` per-TU `CXCursor` hash table):** Keyed by `clang_hashCursor` + `clang_equalCursors`. Preserves first-seen entity order for positive matches and caches negative hits for non-project/system headers (`size_t`, `uint32_t`, `FILE`), eliminating `O(N^2)` global scans and per-cursor `clang_getFileName()` calls.
* **`ClangFileCache` (`O(1)` per-TU `CXFile -> Decision` cache):** 256-slot open-addressed hash table using fast pointer comparison + `clang_File_isEqual` and `clang_getSpellingLocation` (preserving exact `clang_Location_isFromMainFile` and `clang_loc_to_range` byte-offset parity). Classifies cursors into `SKIP`, `MAIN`, or `PROJECT_HDR`.
* **`.c`-Only TU Ingestion + Project-Scoped Header Extraction + Orphan `.h` Fallback (`parse_c_clang_batch`):** Parses `.c` TUs and extracts included project `.h` headers (preserving per-header `IR_TYPE_TRANSLATION_UNIT` roots and `FileIncludeTable` scan state). Any unreferenced `.h` files not included by any `.c` TU are parsed in an orphan fallback pass (`34 → 18` libclang TUs on IMUS).
* **Multi-Threaded Per-TU Staging + Deterministic Main-Thread Merge:** `<pthread.h>` worker pool (one `CXIndex` reused per worker thread, private per-TU `IR*` staging, zero mutex contention during parsing). The main thread merges staged TUs strictly in deterministic sorted filename order, deduplicating shared header entities via `CommittedEntityMap` and topologically remapping `EntityID`s, `TypeID`s, `FileIncludeTable`, and `TUTable` memberships.
* **Intentionally Skipped (Proposal 3 — Synthetic Umbrella PCH):** Rejected based on Step #0 data (`libclang` work across all 14 `.c` TUs is already `~70 ms` wall time across 8 threads) and Clang PCH fragility around per-file feature-test macros (`_DARWIN_C_SOURCE`, `_GNU_SOURCE`) and `compile_commands.json` flag divergence.

### 3.3 Issue #2 — Phase 8a JSON Export & System Resources
* **Files:** [`src/export/analysis_json.c`](../src/export/analysis_json.c), [`tests/test_custom.c`](../tests/test_custom.c)
* **Read-Once `SourceFileCache` + `line_offsets[]` TOC:** Lazily reads each referenced `FileID` once via `fread()`, builds `line_offsets[0 .. line_count]` in a single pass, and slices `[start_line .. end_line]` in **`O(1)`** (clamped to `2047` bytes) — replacing `~66,700` `fopen()`/`fgets()`/`fclose()` cycles with `<= 34` reads.
* **`64 KiB` `setvbuf` + Chunked Span `fwrite`:** Allocates a reusable `64 KiB` `setvbuf(..., _IOFBF, 65536)` buffer across all exported JSON streams in `analysis_export_directory()`, and scans clean character runs in `write_json_string_n()` to emit whole spans via `fwrite()` instead of byte-by-byte `fputc()`.
* **Removed Duplicate Legacy Export:** Removed `export_function_graphs()` and the redundant flat `<frontend>_<fn>.analysis.json` loop from `tests/test_custom.c` (saving `~6.89 s` and `484.5 MiB` of duplicate disk output).

### 3.4 Issue #3 (Part 1) — Explicit 3-State `ResolutionState` Stamp
* **Files:** [`include/ir_base.h`](../include/ir_base.h), [`include/ir_entity.h`](../include/ir_entity.h), [`src/ir/ir_entity.c`](../src/ir/ir_entity.c), [`src/ir/ir_reconcile.c`](../src/ir/ir_reconcile.c), [`src/dfg/dfg.c`](../src/dfg/dfg.c)
* Added `typedef enum { RES_UNCHECKED = 0, RES_INTERNAL, RES_EXTERNAL } ResolutionState;` on `IREntity`.
* `ir_reconcile_symbols_ex()`, `ir_resolve_calls()`, and `ir_resolve_references()` stamp every checked entity `RES_INTERNAL` or `RES_EXTERNAL`.
* `dfg_resolve_reference()` returns `IR_INVALID_ID` immediately on `RES_EXTERNAL`, eliminating repeated `47,508`-entity scans for confirmed external symbols (`CXCursor_*`, `stderr`, `errno`, libc functions) while preserving fallback behavior for `RES_UNCHECKED` unit tests.

### 3.5 Frontend Resilience, CLI, Graph UI & Installation System
* **Clang Default + Tree-sitter Fallback & Preprocessing Awareness:**
  * [`include/ir_ingestion.h`](../include/ir_ingestion.h), [`src/analysis/ingestion.c`](../src/analysis/ingestion.c), [`CLI/cli.c`](../CLI/cli.c): Added `fallback_to_treesitter` (enabled by default in `imus analyse` for `-f clang`) and `fallback_files` reporting, preserving `IR_PROV_TREE_SITTER` provenance.
  * [`src/analysis/frontend_treesitter.c`](../src/analysis/frontend_treesitter.c), [`src/cfg/cfg.c`](../src/cfg/cfg.c): Added `TSMacroTable` (`preproc_function_def` / `#undef`) to filter function-like macro calls while recursing into macro arguments, and tagged statement-level `#ifdef`/`#if`/`#elif`/`#else` branches (`name[0] == '#'`) so `cfg_handle_if()` emits `CFG_CERTAINTY_POSSIBLE` edges instead of silently flattening dead branches.
* **Standalone CLI (`build/imus`):** [`CLI/cli.h`](../CLI/cli.h), [`CLI/cli.c`](../CLI/cli.c), [`tests/test_cli.c`](../tests/test_cli.c), [`Makefile`](../Makefile) — Wired `imus analyse` (alias `imus analysis`) to the full L3 pipeline and `imus visualize` to a dual-root local HTTP server with relocatable `share/imus/graph-ui` discovery.
* **Graph UI Improvements:** [`graph-ui/analysis.html`](../graph-ui/analysis.html), [`graph-ui/analysis.js`](../graph-ui/analysis.js) — High-contrast 360° edge color palette (CSS, SVG `<marker>`s, and legend in sync) plus directional upstream+downstream transitive focus/dim highlight (hover previews, click pins, same-node/empty-canvas/`Escape` unpins).
* **Build, Dependency Management & Installation System:** [`install.sh`](../install.sh), [`uninstall.sh`](../uninstall.sh), [`scripts/doctor.sh`](../scripts/doctor.sh), [`scripts/bootstrap.sh`](../scripts/bootstrap.sh), [`tests/test_install.sh`](../tests/test_install.sh), [`docs/build_and_install.md`](build_and_install.md), [`README.md`](../README.md).

---

## 4. Verification & Remaining Bottlenecks

### Verified Test Runs (macOS Apple M1, `HAS_TREESITTER=1`)
* `make doctor` — **PASSED** (`READY`, 0 mandatory failures, 0 optional missing).
* `make clean && make test_all && make imus` — **PASSED** (0 warnings; verified **both** `FRONTEND_CLANG` and `FRONTEND_TREE_SITTER` across all unit, Clang, Tree-sitter, and multi-file ingestion/reconciliation tests).
* `make test_install` — **PASSED (10/10)** (diagnostics, dry bootstrap, missing dep, incompatible `tree-sitter 0.20.0`, failed compile, unwritable prefix, external-cwd installed `imus` execution, repeated install idempotency, manifest-scoped uninstall preserving unrelated files, refusal without manifest).
* `make test_benchmark DIR=. BENCH_FRONTEND=clang BENCH_VIZ=0 BENCH_BROWSER=0` — **PASSED** (`34/34 COMPLETE`, **`3,174.63 ms`** mean core pipeline wall time).

### Remaining Top Bottlenecks (Next Targets)
1. **Phases 4b + 4c Call & Reference Resolution (`1,733.94 ms` — `54.6%` of remaining `3.17 s` core runtime):** Driven by linear entity scans in [`src/ir/ir_reconcile.c`](../src/ir/ir_reconcile.c) — target for **Issue #3 (Part 2): Indexed Symbol Lookup**.
2. **Phase 8a Two-Tier JSON Export (`535.25 ms`, down from `804.79 ms` after Section 5.2):** Remaining cost is `snprintf`/`fprintf` formatting across function bundles.
3. **Phase 7 PDG Build & Validation (`416.02 ms` – `1,105.92 ms`):** Dominated by large high-edge-count functions (`ts_walk_cst_ex`, `analysis_write_project_index_json`).
4. **Alpine Linux VM Verification:** Ubuntu/Debian install & `curl` analysis have been exercised on an Ubuntu GCP VM; Alpine (`apk`) bootstrap/install remains to be verified in an Alpine container.

---

## 5. Real-World Stress Testing (`curl` on Ubuntu GCP VM — 637 Files)

Testing IMUS end-to-end on a fresh Ubuntu VM against `curl` (637 C/header files, `2.27 MiB` `project.analysis.json`) uncovered five additional real-world issues across portability, partial-ingestion scaling, remote VM networking, and large-graph visualization.

### 5.1 Ubuntu / glibc `realpath()` Compilation Failure (`99b5609`)
* **Symptom:** `./install.sh` on Ubuntu failed with `error: call to undeclared function 'realpath'` in `src/analysis/frontend_clang.c` under `-std=c11 -D_POSIX_C_SOURCE=200809L`.
* **Root Cause:** On Linux/glibc, `realpath()` requires `_XOPEN_SOURCE >= 500` or `_DEFAULT_SOURCE` (macOS exposes it by default).
* **Fix:** Added `#define _DEFAULT_SOURCE 1` and `#define _XOPEN_SOURCE 700` before standard headers in [`src/analysis/frontend_clang.c`](../src/analysis/frontend_clang.c) and [`CLI/cli.c`](../CLI/cli.c).

### 5.2 Large-Repo Partial-Ingestion 25+ Minute Hang (`87aace1`)
* **Symptom:** Running `imus analyse` on `curl` printed `Warning: partial ingestion (596/637 files ingested, 41 failed); exporting available graphs without full cross-file reconciliation.` and then hung silently for 25+ minutes.
* **Root Causes:**
  1. **DFG `O(R × N)` Linear Scan ([`src/dfg/dfg.c`](../src/dfg/dfg.c)):** On partial ingestion, `ir_resolve_references()` is skipped, leaving all `IR_TYPE_REFERENCE_EXPR` entities with `resolution_state == RES_UNCHECKED`. `dfg_resolve_reference()` then scanned `1 .. ir_entity_count(ir)` across the entire IR for every global/enum/external reference.
  2. **JSON Export `O(F × N × G)` & `O(Files × N)` Scans ([`src/export/analysis_json.c`](../src/export/analysis_json.c)):** `analysis_write_function_bundle_json_cached()` scanned all IR entities for every function, and `analysis_write_project_index_json()` scanned all IR entities for every file.
  3. **Silent Pipeline ([`CLI/cli.c`](../CLI/cli.c)):** No live progress output was printed between ingestion and final completion.
* **Fixes & Verified Impact:**
  * Scoped `dfg_resolve_reference()`'s fallback walk to direct children of the enclosing `IR_TYPE_TRANSLATION_UNIT` (`ir_get_first_child` / `ir_get_next_sibling`).
  * Replaced the `O(Files × N)` file tally in `analysis_write_project_index_json()` with a single `O(N)` pass, and replaced the `O(F × N × G)` loop in `analysis_write_function_bundle_json_cached()` with `collect_function_bundle_symbols()` (LCRS local subtree + DFG/PDG referenced IDs, sorted & deduplicated for byte-identical JSON).
  * Added flushed `[1/4]`–`[4/4]` stage progress lines in `CLI/cli.c`.
  * **Result:** Phase 8a dropped from **`804.79 ms` → `535.25 ms`** on the IMUS repo (`make test_benchmark`), and `curl` (637 files) completed analysis and exported a `2.27 MiB` `project.analysis.json`.

### 5.3 Remote VM / GCP Networking & Proxy Failures (`ead2a18`)
* **Symptoms:**
  1. Port-forwarding proxy reported `Unable to forward your request to a backend: Couldn't connect to a server on port 8080`.
  2. Opening `http://127.0.0.1:8080` in Safari on macOS hung because `34.35.91.200` is a remote GCP VM behind a firewall (requiring an SSH tunnel such as `gcloud compute ssh <INSTANCE> --zone=<ZONE> -- -N -L 8080:127.0.0.1:8080` or Cloud Shell Web Preview bridged over SSH).
* **Root Cause:** `imus visualize` hardcoded binding to `127.0.0.1` using single-threaded `socketserver.TCPServer`, and `/` served `analysis.html` without `?project=/data/<json_name>`.
* **Fix:** Added `-H, --host <ADDR>` (default `127.0.0.1`, supports `--host 0.0.0.0` for VMs/containers), switched to `http.server.ThreadingHTTPServer` with `allow_reuse_address = True`, and added an HTTP `302` redirect on `/` → `/ui/analysis.html?project=/data/<json_name>` in [`CLI/cli.c`](../CLI/cli.c) & [`CLI/cli.h`](../CLI/cli.h).

### 5.4 Remote Proxy Query-String Stripping & Local Folder Picker (`46a5838`)
* **Symptom:** When the UI opened in a remote browser without `?project=...` (e.g., stripped by a proxy/auth redirect), the UI prompted to click "Open Folder", which only opens the user's local Mac filesystem instead of the VM's `.imus` directory.
* **Fix:** Updated [`graph-ui/analysis.js`](../graph-ui/analysis.js) to automatically fetch `/data/project.analysis.json` when served over `http:`/`https:` without a `?project=` query parameter, and aliased `/data/project.analysis.json` to the active JSON target in [`CLI/cli.c`](../CLI/cli.c).

### 5.5 Browser Freeze, Large-Module (`curl/lib/`) Crash, Hairball Readability & Slow Remote Load
* **Symptoms:**
  1. Opening `curl`'s `2.27 MiB` export over a remote connection took ~1 minute, and Python logged `BrokenPipeError` tracebacks on reloads/aborts.
  2. Even after loading, Safari physically froze on pan/zoom.
  3. Opening large modules like `curl/lib/` (300+ files, thousands of `#include` edges) froze/crashed the browser/VM.
  4. Even smaller modules were unreadable due to hundreds of overlapping edges and inline labels.
* **Root Causes & Fixes:**
  1. **Safari Pan/Zoom Freeze ([`graph-ui/analysis.html`](../graph-ui/analysis.html)):** Removed per-node SVG `filter: drop-shadow(...)` on `.node rect` (which forced WebKit to re-rasterize offscreen filter bitmaps for every node on every pan/zoom frame).
  2. **Hierarchical Sub-Modules ([`graph-ui/analysis.js`](../graph-ui/analysis.js)):** Updated `buildModuleInternalGraph()` to collapse immediate child subdirectories (e.g. `lib/vtls/`, `lib/vauth/`, `lib/vquic/`) into clickable module nodes rather than flattening all recursive files onto a single canvas.
  3. **Fast Grid Layout & On-Demand Edge Rendering Safeguard ([`graph-ui/analysis.js`](../graph-ui/analysis.js)):** When a view exceeds `120` nodes or `350` edges (such as `curl/lib/` with 250+ direct files and thousands of `#include` edges), bypasses ELK.js's super-quadratic `ORTHOGONAL` crossing minimization with `computeFastGridLayout()`, creates **zero** upfront SVG edge `<path>`/`<text>` DOM elements, and renders only the hovered/pinned node's incident/transitive edges on-demand (capped at `220` edges, prioritizing direct 1-hop dependencies) into a dedicated `<g class="focus-edge-layer">`.
  4. **Dense-Graph De-clutter Mode ([`graph-ui/analysis.html`](../graph-ui/analysis.html), [`graph-ui/analysis.js`](../graph-ui/analysis.js)):** Added `#viewport.dense-graph` (automatically enabled when `edges > 80`): background edges render faintly (`opacity: 0.14`) and inline edge labels are hidden until a node is hovered or clicked, making the transitive dependency highlight cleanly readable.
  5. **Gzip Compression, No-Cache & Clean Error Handling ([`CLI/cli.c`](../CLI/cli.c)):** Added on-the-fly `gzip` compression for `.json`/`.js`/`.html`/`.css`/`.svg` (~8–10× smaller transfer), `Cache-Control: no-cache` (preventing stale cached exports when switching repos on the same port), and `BrokenPipeError`/`ConnectionResetError` suppression.

### 5.6 SQLite Real-Repo Ingestion, Header Shadowing & `--compile-commands` Fixes
* **Symptoms Observed on SQLite:**
  1. Auto-adding every project subdirectory as `-I<dir>` caused `./ext/wasm/libc/include/time.h` to shadow `/usr/include/time.h`, producing `typedef redefinition` / `redefinition of 'timeval'` errors on unrelated Linux files.
  2. `./test/*.c` was discovered even without `--include-tests` because `kDefaultExcludedDirs` only excluded `tests` (plural).
  3. `--compile-commands <FILE>` was validated by the CLI but not parsed into Clang flags.
  4. Macro-heavy C files (`src/sqlite3ext.h`, `src/tclsqlite.c`, `src/test_delete.c`, etc.) failed Clang due to missing generated/SDK headers (`sqlite3.h`, `tcl.h`) and still failed Tree-sitter fallback because `ingestion.c` rejected `IR_STATUS_PARTIAL`.
* **Fixes Implemented & Verified:**
  1. **System-Header Shadowing Guard & `-idirafter` ([`CLI/cli.c`](../CLI/cli.c)):** `cli_collect_include_dirs_ex()` now skips directories containing standard C/POSIX libc headers (`time.h`, `stdio.h`, `stdlib.h`, `stdint.h`, `unistd.h`, etc.), uses `-I` only for repo root and top-level `include/`, and uses `-idirafter` for deeper subdirectories with `.h` files so `/usr/include` always resolves first.
  2. **`test/` Exclusion ([`CLI/cli.c`](../CLI/cli.c)):** Excluded both `"tests"` and `"test"` when `--include-tests` is not passed.
  3. **`--compile-commands` Flag Extraction ([`CLI/cli.c`](../CLI/cli.c)):** Implemented `cli_load_compile_commands()` to extract deduplicated `-I`, `-isystem`, `-iquote`, `-idirafter`, `-D`, `-U`, and `-std=` flags from Clang JSON compilation databases (resolving relative paths against each entry's `"directory"`).
  4. **Tree-sitter Fallback Partial Recovery ([`src/analysis/ingestion.c`](../src/analysis/ingestion.c)):** On Clang → Tree-sitter fallback, accepts `IR_STATUS_PARTIAL` when Tree-sitter extracted real declarations beyond the TU root (`entities_after > entities_before + 1`), while preserving strict `IR_STATUS_VALID` for explicit `-f treesitter`.
### 5.7 Issue #3 (Part 2) — `O(1)` Indexed Symbol Lookup & Default Partial Reconciliation
* **Files:** [`src/ir/ir_reconcile.c`](../src/ir/ir_reconcile.c), [`src/export/analysis_json.c`](../src/export/analysis_json.c), [`CLI/cli.c`](../CLI/cli.c)
* **Problem:** On 600+ file repos (`curl`, `sqlite`), `ir_reconcile_symbols_ex()`, `ir_resolve_calls()`, `ir_resolve_references()`, and `find_matching_unresolved_decl()` used `O(N²)` linear scans across all IR entities, making cross-file reconciliation prohibitively slow. In addition, partial ingestion previously left `symbols_reconciled=false` and `calls_resolved=false`, hiding `CALL`, `DECLARES`, `GLOBAL_REF`, and `FUNC_REF` edges in the UI.
* **Fixes:**
  * Built an open-addressed FNV-1a `NameSymbolIndex` (`name -> ascending EntityID[]`) in `src/ir/ir_reconcile.c`, preserving 100% identical linkage, TU-visibility, canonical type-matching, and ambiguity rules in `O(1)` average lookup time.
  * Built an `ExportFuncDeclIndex` in `src/export/analysis_json.c` (`find_matching_unresolved_decl_indexed()`) to eliminate `O(U × N)` unresolved-call scans during JSON export.
  * Enabled `allow_partial_reconcile = true` by default in `imus analyse` (`CLI/cli.c`) so cross-file `CALL`/`DECLARES`/`GLOBAL_REF`/`FUNC_REF` graphs work out-of-the-box even on partial repos (while keeping `ir_ingestion_default_config().allow_partial_reconcile = false` in the library API and honoring `--no-reconcile`).
* **Verified Benchmark Impact (Apple M1, 35/35 files, 58,335 IR entities, 3 measured runs):**
  * **4a. Symbol Reconciliation:** `21.65 ms` → **`1.13 ms`** (**`19.2×`** faster)
  * **4b. Call-Site Resolution:** `850.77 ms` → **`1.98 ms`** (**`429.7×`** faster)
  * **4c. Reference Resolution:** `967.45 ms` → **`5.46 ms`** (**`177.2×`** faster)
  * **Combined Phases 4a+4b+4c:** `1,839.87 ms` → **`8.57 ms`** (**`214.7×`** faster, `-99.5%`)
  * **8a. Two-Tier JSON Export:** `535.25 ms` → **`337.44 ms`** (**`24.4×`** faster than original `8,245.11 ms`)
  * **Core Pipeline Total (Wall):** **`1,654.09 ms`** (`1.65 s`, **`9.0×`** faster than original `14.86 s`)

### 5.8 Density-Driven Graph Representations & Interactive `<canvas>` Dependency Matrix (DSM)
* **Files:** [`graph-ui/analysis.html`](../graph-ui/analysis.html), [`graph-ui/analysis.js`](../graph-ui/analysis.js)
* **Design:** Automatically selects the best representation based on graph type and edge density, with a manual toolbar override (`View: Auto (Density) | Node-Link (ELK) | Focus Grid | Matrix (DSM)`):
  * **Sparse / Function-Level Flow (`CFG`, `DFG`, `PDG`, or `V <= 80, E <= 80`):** ELK Layered Node-Link diagram.
  * **Medium Density (`80 < E <= 350`, `V <= 120`):** ELK Layered + `.dense-graph` faint background edges (hover/click highlights transitive chain).
  * **High Density (`E > 400`, `V > 150`, or `E / V > 4.0` on structural graphs like `curl/lib/`, `sqlite/src/`, `REPO_INCLUDES`, `REPO_CALLS`):** Interactive Retina `<canvas>` **Dependency Structure Matrix (DSM)** — viewport-culled 60 FPS rendering with zero edge crossings, nodes ordered by `(module, degree desc)` so hub headers and coupled clusters stand out, red-bordered mutual-cycle detection, hover crosshairs + tooltip, pan/zoom/Fit/Reset, click-to-inspect cells/nodes, and double-click-to-drill-down.

---

## 6. Real-World `curl` Benchmark (637 Files — Apple M1 `arm64`)

Measured on a fresh `git clone` of `curl` (`637` C/header files) on macOS Apple M1 (`8` logical cores, `8 GiB` RAM, LLVM `23.1.7`, `tree-sitter 0.27.3`).

### 6.1 End-to-End CLI (`imus analyse`, Clang + Tree-sitter Fallback + Cross-File Reconciliation)

| Metric | Pre-Optimization (`optimizations` before hang/index fixes) | Current (`v1.0.0`) |
| --- | --- | --- |
| **Files Ingested** | `596 / 637` (`PARTIAL`, `41` failed) | **`637 / 637` (`COMPLETE`, `ts-fallback=100`)** |
| **IR Entities** | ~380k+ | **`402,546`** |
| **Functions (CFG / DFG / PDG)** | Hung before completion | **`4,896`** each |
| **Cross-File Reconciliation & Calls** | Skipped (`false`) | **Complete (`true`)** |
| **Exported Output** | Never completed | **`project.analysis.json` (`13 MiB`) + `4,896` bundles** |
| **End-to-End Wall Time** | **Hung `> 25 min` (`> 1,500 s`)** | **`29.49 s`** (`user 40.60 s`, `sys 11.11 s`) |

### 6.2 Per-Phase Breakdown (`make test_benchmark DIR=../../curl`, Pure Clang Harness, 1 Measured Run)
*566/637 files ingested (251 `.h`, 386 `.c`, 412 TUs parsed across 8 threads, 225 `.h` extracted in-TU), 242,741 IR entities, 6,895 types, 2,433 includes, 3,221 CFGs/DFGs/PDGs, 3,222 exported JSON files (`442.80 MiB`), Peak Memory `496.10 MiB`:*

| Pipeline Phase | Wall Time (ms) | % of Core |
| --- | ---: | ---: |
| 1. File Discovery & Sort | `7.06 ms` | `0.06%` |
| 2. Frontend Parse & IR/TU (8 threads; `52.99 s` total thread work) | `8,042.83 ms` | `70.53%` |
| 3. `#include` Resolution (`2,433` edges) | `27.35 ms` | `0.24%` |
| 5. CFG Construction (`3,221` CFGs, `35,439` BBs) | `18.84 ms` | `0.17%` |
| 6. DFG & Alias Fixpoint (`3,221` DFGs, `321,443` arcs) | `319.30 ms` | `2.80%` |
| 7. PDG Build & Validation (`3,221` PDGs, `475,227` edges) | `282.67 ms` | `2.48%` |
| 8a. Two-Tier JSON Export (`3,222` files, `442.80 MiB` — `~164 MiB/s`) | `2,700.49 ms` | `23.68%` |
| **Core Pipeline Total (Wall)** | **`11,403.17 ms` (`11.40 s`)** | **`100.00%`** |
