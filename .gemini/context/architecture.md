IMUS Architecture

1. Document Purpose and Evidence Classification

This document describes the architecture of the current IMUS implementation.

It separates observed implementation behavior from unverified design details and proposed improvements.

Evidence categories

- Verified: Directly supported by benchmark execution, recorded measurements, generated artifacts, or inspected source code.
- [Unverified]: Previously documented architectural details that have not yet been confirmed against the current implementation.
- Proposed: Suggested architectural or performance improvements that have not been implemented.

Important distinction

Benchmark execution demonstrates that code paths execute and produce measurable outputs. It does not independently prove semantic correctness, completeness, or correctness across arbitrary repositories.

Primary evidence

The historical pre-optimization baseline is documented in:

"docs/imus_performance_benchmark.md"

The current optimized V1 pipeline is documented in:

"docs/optimizations.md"

Current verified benchmarks (Apple M1, `HAS_TREESITTER=1`):

- IMUS self-analysis: 35/35 files (`COMPLETE`), 58,335 IR entities, 1,806 interned types, 469 CFGs/DFGs/PDGs — core pipeline wall time: **1.65 seconds** (down from 14.86 s).
- `curl` real-world stress test: 637/637 files (`COMPLETE`, `ts-fallback=100`), 402,546 IR entities, 4,896 CFGs/DFGs/PDGs — end-to-end CLI wall time: **29.49 seconds**.

---

2. High-Level Architecture

IMUS is organized as a multi-stage code analysis pipeline.

At a high level:

1. Discover repository files.
2. Parse source files.
3. Construct an intermediate representation.
4. Resolve relationships across files.
5. Construct execution-flow and dependency representations.
6. Export repository and function-level analysis data.
7. Present the results through the graph UI.

The architecture separates source-language parsing from subsequent analysis. The analysis subsystems operate on structured representations rather than relying directly on frontend syntax trees.

Main architectural layers

Layer| Responsibility
Repository ingestion| Discover and select source files
Frontends| Parse source code and extract entities
IR| Store structured program information
Reconciliation| Resolve cross-file relationships
Analysis| Construct call, control-flow, data-flow and dependency graphs
Export| Serialize repository and function-level results
Visualization| Present analysis results through the UI

These layers are wired end-to-end through the standalone `imus` CLI (`imus analyse` and `imus visualize` in `CLI/cli.c`).

---

3. Verified Analysis Pipeline

The following pipeline reflects the benchmark execution.

Stage 1 — File discovery

Implementation: Repository ingestion and file discovery.

Observed behavior:

- 35 files discovered.
- 20 header files.
- 15 C source files.
- Header files sorted before C source files.
- Directories matching "build*", "experiments", and "tests" excluded.

Measured time: 3.17 ms.

Stage 2 — Frontend parsing and IR construction

Implementation:

- "src/analysis/frontend_clang.c"
- "src/analysis/frontend_treesitter.c"

The Clang frontend performs semantic parsing through libclang. Tree-sitter provides a syntax-oriented alternative.

Observed Clang results:

- 46,545 IR entities.
- 1,469 interned types.

Measured Clang parsing time: 1,555.80 ms.

Stage 3 — Include resolution

Implementation: Include resolution subsystem.

The pipeline resolves syntactic "#include" relationships.

Observed results:

- 143 include edges.
- 52 project-internal includes.
- 91 external/system includes.

Measured time: 0.08 ms.

Stage 4 — Reconciliation

Implementation: "src/ir/ir_reconcile.c"

This stage resolves relationships that cannot be fully established while parsing individual files independently.

It includes:

1. Cross-file symbol reconciliation.
2. Interprocedural call resolution.
3. Lexical and global reference resolution.

Observed results:

Operation| Result| Time
Cross-file symbol reconciliation| 154 declarations| 15.19 ms
Call resolution| 1,638 resolved calls| 488.45 ms
Reference resolution| 13,891 resolved references| 610.32 ms

The benchmark reports 1,638 resolved call edges from 2,830 call expressions.

Stage 5 — Control-flow graph construction

Implementation: "src/cfg/cfg.c", "libcfg"

CFG construction represents control flow within functions.

Observed results:

- 393 CFGs.
- 5,987 basic blocks.
- 8,133 CFG edges.

Measured time: 1.36 ms.

Stage 6 — Data-flow graph construction

Implementation: "src/dfg/dfg.c", "libdfg"

The DFG subsystem constructs data dependencies and memory relationships.

The benchmark includes alias-analysis fixpoint processing.

Observed results:

- 393 DFGs.
- 29,196 operations.
- 92,464 dependency arcs.
  - 47,257 data arcs.
  - 45,207 memory arcs.
- 2,700 memory locations.

Measured time: 3,262.92 ms.

Stage 7 — Program dependence graph construction

Implementation: "experiments/pdg_proto/pdg.c" and associated PDG components.

PDG construction combines data/memory dependencies with control dependencies.

Observed results:

- 393 PDGs.
- 30,236 nodes.
- 127,435 edges.
  - 47,257 data edges.
  - 45,207 memory edges.
  - 34,971 control edges.

Measured time: 407.73 ms.

PDG construction is integrated into the benchmarked analysis pipeline, rather than being limited to an isolated experimental execution.

Stage 8 — JSON export

Implementation: "src/export/analysis_json.c"

The current exporter uses a two-tier structure.

Tier 1 — Repository-level index

"project.analysis.json"

Contains repository-wide information, including:

- 2,215 symbols.
- 4,399 symbol relationship edges.
- 143 include edges.
- 155 file edges.

File size: 1.81 MiB.

Tier 2 — Function-level analysis

"functions/fn_<id>.json"

Contains function-level graph information.

Observed results:

- 393 function files.
- 82.85 MiB combined.

Measured export time: 4,540.32 ms.

Stage 8b — Legacy export path

The benchmark's "test_custom" harness also executes a redundant legacy export path.

Observed behavior:

- Rebuilds and dumps 393 per-function PDGs.
- Produces 393 monolithic "clang_<fn>.analysis.json" files.
- Produces approximately 484.50 MiB of additional output.

Measured time: 6,888.46 ms.

These files are not used by the modern two-tier UI architecture.

The legacy export path must be distinguished from the primary exporter.

Stage 9 — Graph visualization

Implementation:

- "graph-ui/analysis.html"
- "graph-ui/analysis.js"

The UI loads `project.analysis.json` (served with gzip by `imus visualize`) and lazily retrieves `functions/fn_<id>.json` bundles on demand.

The current rendering pipeline uses:

- Density-driven representation selection (`Auto (Density)` with manual `Node-Link (ELK)` / `Focus Grid` / `Matrix (DSM)` override).
- ELK.js 0.9.3 + SVG DOM for sparse/flow graphs (`CFG`, `DFG`, `PDG`, small modules), with transitive hover/click focus-dim highlight.
- Viewport-culled Retina `<canvas>` Dependency Structure Matrix (DSM) for high-density structural graphs (`E > 400`, `V > 150`, or `E/V > 4.0`).

---

4. Pipeline Dependency Overview

The following represents the observed logical dependency order:

Repository
    |
    v
File Discovery
    |
    v
Frontend Parsing
    |
    v
Intermediate Representation
    |
    +------> Include Resolution
    |
    v
Reconciliation
    |
    +------> Call Resolution
    |
    +------> Reference Resolution
    |
    v
Call Graph / CFG
    |
    v
DFG
    |
    v
PDG
    |
    v
JSON Export
    |
    v
Graph UI

This is a logical overview, not a complete representation of every internal function call or execution dependency.
