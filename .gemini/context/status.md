IMUS — Implementation Status

«Last reconstructed from available project discussions and "imus_performance_benchmark.md".

This document is not a substitute for source verification. Items marked UNKNOWN require inspection before modification or completion claims.»

1. Status Legend

Status| Meaning
IMPLEMENTED| Exists and has been verified.
PARTIAL| Exists but has known gaps.
NOT IMPLEMENTED| Confirmed not to exist.
UNKNOWN| Insufficient evidence to determine current state.
BLOCKED| Cannot progress because of a known dependency or issue.

Do not confuse UNKNOWN with NOT IMPLEMENTED.

2. Core IR

Component| Status| Notes
IR entity storage| IMPLEMENTED| 46,545 entities in benchmarked self-analysis.
Entity hierarchy| UNKNOWN| Verify current structure and invariants.
Entity relationships| IMPLEMENTED| Relationships and reference edges observed.
Source locations| IMPLEMENTED| Consumed by JSON export.
Clang frontend| IMPLEMENTED| Active in benchmarked pipeline; includes optional sub-phase timing (`parse_c_clang_timed`).
Tree-sitter frontend| IMPLEMENTED| Active, with preprocessing limitations.
TypeTable| IMPLEMENTED| 1,469 interned types observed.
ExtensionSet| UNKNOWN| Verify lifecycle and current implementation.

3. Ingestion and Translation Units

Component| Status| Notes
Directory discovery| IMPLEMENTED| 35 files discovered in benchmark.
File filtering| IMPLEMENTED| Exclusions observed for build*, experiments and tests.
Header-first sorting| IMPLEMENTED| Observed in benchmark.
Clang batch ingestion| IMPLEMENTED| All 35 files parsed in benchmark.
Tree-sitter ingestion| IMPLEMENTED| Syntax-only frontend.
Include resolution| IMPLEMENTED| 143 include edges observed.
TUTable internals| UNKNOWN| Requires source verification.
".c"-only TU ingestion| IMPLEMENTED| `parse_c_clang_batch()` parses `.c` TUs with project-scoped `.h` extraction + orphan `.h` fallback (`34` -> `18` TUs on IMUS).
Parallel TU parsing| IMPLEMENTED| `<pthread.h>` worker pool (one `CXIndex` per worker, private staging `IR*`, deterministic sorted main-thread merge).
Configuration-aware header extraction| PARTIAL| Project headers extracted in first sorted `.c` TU context (orphan `.h` fallback for unreferenced headers); multi-config header variants remain unmodeled.

4. Symbol Reconciliation

Component| Status| Notes
Cross-file reconciliation| IMPLEMENTED| 154 declarations reconciled.
Interprocedural call resolution| IMPLEMENTED| 1,638 resolved call edges observed.
Reference resolution| IMPLEMENTED| 13,891 resolved references observed.
External-reference classification| IMPLEMENTED| Explicit 4-state `ResolutionState` (`RES_UNCHECKED`, `RES_INTERNAL`, `RES_EXTERNAL`, `RES_AMBIGUOUS`) on `IREntity`, stamped in `ir_reconcile.c`, exported in `analysis_json.c`, and checked in `dfg_resolve_reference()`.
Repository-scoped resolution| IMPLEMENTED| Per-file `RepoID` stamped from `.git` boundaries during ingestion; 5-tier policy in `ir_reconcile.c`, `analysis_json.c`, `frontend_treesitter.c`, `frontend_clang.c`, and `CLI/cli.c` (verified by `tests/test_multi_repo_resolution.c`).
Indexed symbol lookup| IMPLEMENTED| `O(1)` FNV-1a `NameSymbolIndex` in `src/ir/ir_reconcile.c` (`4a+4b+4c` dropped `1,839.87 ms -> 8.57 ms`, `214.7x` faster) and `ExportFuncDeclIndex` in `src/export/analysis_json.c`.
Indexed type lookup| IMPLEMENTED| Per-TU `O(1)` `ClangTypeEntityCache` (`CXCursor` hash table) eliminates linear global IR scans during Clang extraction.

5. Analysis Subsystems

Component| Status| Notes
Repository call graph| IMPLEMENTED| 661 nodes / 2,924 edges observed.
CFG construction| IMPLEMENTED| 393 CFGs, 5,987 blocks.
DFG construction| IMPLEMENTED| 393 DFGs, 29,196 operations.
Alias analysis/fixpoint| IMPLEMENTED| Active in benchmarked DFG pipeline.
Memory dependency representation| IMPLEMENTED| 45,207 memory arcs observed.
PDG construction| IMPLEMENTED| 393 PDGs, 127,435 edges.
CFG semantic completeness| UNKNOWN| Verify unsupported constructs and edge cases.
DFG semantic completeness| UNKNOWN| Benchmark counts do not establish correctness.
PDG semantic completeness| UNKNOWN| Requires independent validation.

6. Serialization and Export

Component| Status| Notes
Project JSON index| IMPLEMENTED| 1.81 MiB observed.
Per-function JSON export| IMPLEMENTED| 393 function files observed.
Repository-level graph data| IMPLEMENTED| Multiple repository views exported.
Lazy function loading support| IMPLEMENTED| Used by current viewer.
Source snippet extraction| IMPLEMENTED| Read-once `SourceFileCache` with `line_offsets[]` TOC (`O(1)` slice lookup) in `src/export/analysis_json.c`.
Read-once source buffers| IMPLEMENTED| Lazy `fread` + single-pass `line_offsets[]` table in `analysis_export_directory()`.
Output buffering improvements| IMPLEMENTED| Reusable `64 KiB` `setvbuf` + chunked span `fwrite` in `write_json_string_n()`.
Legacy per-function export| PARTIAL| Removed from `tests/test_custom.c` (gated off by default in `test_benchmark.c`; `pdg_json.c` retained for legacy tests).
Optional legacy export flag| IMPLEMENTED| `--include-legacy` in `tests/test_benchmark.c` (OFF by default).

7. Graph UI

Component| Status| Notes
Current viewer| IMPLEMENTED| "graph-ui/analysis.html" and "analysis.js".
Repository module view| IMPLEMENTED| "REPO_MODULES".
Repository semantic view| IMPLEMENTED| "REPO_SEMANTIC".
Repository include view| IMPLEMENTED| "REPO_INCLUDES".
Repository call view| IMPLEMENTED| "REPO_CALLS".
Function CFG view| IMPLEMENTED| Available in viewer.
Function DFG view| IMPLEMENTED| Available in viewer.
Function PDG view| IMPLEMENTED| Available in viewer.
Files navigator| IMPLEMENTED| Observed.
Symbols navigator| IMPLEMENTED| 2,215 symbols observed.
Label modes| IMPLEMENTED| Summary / Source / Path.
Edge filtering| IMPLEMENTED| Available.
Inspector sidebar| IMPLEMENTED| Available.
Large graph rendering performance| IMPLEMENTED| Density-driven auto-switching: ELK Layered for sparse/flow graphs, Focus Grid with on-demand edges, and 60 FPS viewport-culled `<canvas>` Dependency Matrix (DSM) for high-density graphs (`E > 400`, `V > 150`, or `E/V > 4.0`).
Bounded function cache| NOT IMPLEMENTED| Unbounded `app.functionCache` in `graph-ui/analysis.js`.
Web worker layout| NOT IMPLEMENTED| Proposed investigation, not yet verified in source.

8. CLI and Build Integration

Component| Status| Notes
CLI configuration structure| IMPLEMENTED| `CLIConfig` and `VisualizeConfig` in `CLI/cli.h`, tested in `test_cli`.
CLI argument parsing| IMPLEMENTED| `analyse` / `analysis` aliases, `visualize`, `version`, `--help` verified in `test_cli`.
Directory selection| IMPLEMENTED| `-d/--directory` (default `.`), `-o/--output` (default `<DIR>/.imus`).
Full analysis orchestration| IMPLEMENTED| `imus analyse` runs ingestion -> reconciliation -> CFG/DFG/PDG -> two-tier export; verified E2E on `tests/fixtures/multifile_calls`.
Two-tier export integration| IMPLEMENTED| `imus analyse` exports `project.analysis.json` + `functions/fn_*.json`; `imus visualize` serves them with `graph-ui/`.
General-purpose executable| IMPLEMENTED| `make imus` builds `build/imus`; `./install.sh` installs relocatable `bin/imus`, `lib/lib*.a`, `include/imus/`, and `share/imus/graph-ui/`.
Build documentation| IMPLEMENTED| `docs/build_and_install.md` and `README.md` quick start; verified on macOS via `make test_install` (10/10 tests).

9. Current Performance Findings

Benchmark: Apple M1, IMUS self-analysis.

Stage| Time
File discovery| 3.17 ms
Frontend parsing and extraction| 1,555.80 ms
Include resolution| 0.08 ms
Reconciliation and resolution| 1,113.96 ms
CFG| 1.36 ms
DFG| 3,262.92 ms
PDG| 407.73 ms
Two-tier export| 4,540.32 ms
Core runtime| 10.89 s

Additional observations:

- Sub-phase diagnostic instrumentation on `optimizations` (Apple M1 host, 34 files: 20 `.h` + 14 `.c`, `2,046.96 ms` mean Phase 2 parse) verified that `libclang` Phases 1–7 (+dispose) consumes `487.43 ms` (`23.8%`: `153.99 ms` on 20 standalone `.h` files, `333.44 ms` on 14 `.c` TUs) while IMUS AST extraction consumes `1,559.52 ms` (`76.2%`: `11.07 ms` on `.h`, `1,548.45 ms` on `.c`), driven primarily by linear `ir_entity_count(ir)` scans and `CXString` churn in `clang_find_type_entity()`.
- Source snippet extraction repeatedly opens and scans source files.
- Linear entity scans affect frontend, reconciliation and DFG resolution.
- Legacy export adds substantial redundant work.
- Main-thread graph layout and SVG rendering become expensive for large graphs.

These are benchmark observations, not proof that every proposed optimization is the correct solution.

10. Current Development Priorities

Core engineering — User-owned

- Performance optimization.
- Lookup and indexing improvements.
- Analysis correctness.
- DFG and graph construction improvements.

Product integration — Gemini-owned

- Complete and validate CLI orchestration.
- Integrate CLI with the existing two-tier export.
- Connect the export pipeline to the graph UI.
- Improve repository-level navigation.
- Ensure independent graph selection.
- Clean up obsolete UI and export paths.
- Validate complete workflows against real repositories.

V1 delivery

Prioritize a functional end-to-end experience over advanced visual optimization.

11. Agent Operating Rules

Before implementing a task:

1. Check whether the relevant feature is already implemented.
2. Inspect the actual source files.
3. Verify whether the status in this document remains accurate.
4. Identify existing dependencies.
5. Avoid rebuilding working components.

After implementation:

1. Update the relevant status.
2. Record the files modified.
3. Record tests performed.
4. Distinguish tested behaviour from assumed correctness.
5. Record remaining limitations.

Do not mark a feature IMPLEMENTED merely because a function, structure or file exists.
