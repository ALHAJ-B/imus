  IMUS Performance Investigation & Baseline Benchmark Report

  Important
  Baseline Purity Guarantee: All measurements below were captured against the unmodified IMUS C11 analysis engine and vanilla elkjs@0.9.3 + SVG viewer (analysis.html, analysis.js). No
  repository implementation files were altered during benchmarking, and 100% of IR, CFG, DFG, PDG, and interprocedural graph edges/metadata are preserved.
  ──────
  1. Reproducible Test Conditions

  Hardware & OS Environment

   Parameter                                                                     │ Specification
  ───────────────────────────────────────────────────────────────────────────────┼────────────────────────────────────────────────────────────────────────────────────────────────────────────
   Host SoC                                                                      │ Apple M1 (8 CPU cores: 4 Efficiency Icestorm cores [0..3] + 4 Performance Firestorm cores [4..7])
   GPU                                                                           │ Apple M1 Integrated GPU (AGXAcceleratorG13G_B0, unified memory architecture)
   System RAM                                                                    │ 8.00 GB Unified Memory (8,589,934,592 bytes)
   Operating System                                                              │ macOS 26.6.2 (Build 25G83)
   C Compiler & libclang                                                         │ Homebrew LLVM/Clang 23.1.7_1 (-std=c11 -O2 -g, target arm64-apple-darwin)
   Browser Engine                                                                │ Native macOS WebKit (WKWebView multi-process: WebContent + WebKit.GPU Metal compositor, 1440×900 viewport)
   Layout Engine                                                                 │ elkjs@0.9.3 (elk.bundled.js, layered algorithm, ORTHOGONAL edge routing, GREEDY cycle breaking)

  Primary Benchmark Dataset (IMUS Self-Analysis)

  • Target Repository: IMUS (ai-code-reviewer root ., excluding build*, experiments, tests)
  • Discovered & Ingested Files: 35 / 35 (20 .h headers + 15 .c translation units, 0 failed files)
  • Two-Tier Export Index: project.analysis.json (1.81 MiB / 1,898,614 bytes; 2,215 project symbols, 4,399 symbol edges, 143 syntactic #includes, 155 file edges) + 393 function bundles (82.85 MiB total)
  • Primary Visualization View: REPO_CALLS (Repository Call Graph) — 661 nodes (551 internal function defs/decls + 110 deduplicated external/indirect callees) and 2,924 edges (1,646 direct CALL + 1,278 UNRESOLVED_CALL / INDIRECT_CALL).
  • Benchmark Harnesses (Scratch, Zero Repo Mutation):
      • C Pipeline Profiler: bench_pipeline.c (1 cold warmup + 3 measured runs; CLOCK_MONOTONIC, CLOCK_PROCESS_CPUTIME_ID, proc_pid_rusage)
      • WebKit + Mach Per-Core CPU + IOKit GPU Harness: bench_webkit.m & raw output webkit_benchmark_results.json


  Reproduction Commands

    # 1. C Analysis Pipeline Phase & Memory Benchmark
    /Users/lorokirito/.gemini/antigravity-cli/brain/485a92be-21d9-469c-b6bc-4d3215d45b9a/scratch/bench_pipeline \
      . /Users/lorokirito/.gemini/antigravity-cli/brain/485a92be-21d9-469c-b6bc-4d3215d45b9a/scratch/pipeline_out \
      -I. -I./include -I./CLI -I/opt/homebrew/opt/llvm/include \
      -I/Users/lorokirito/.gemini/antigravity-cli/brain/485a92be-21d9-469c-b6bc-4d3215d45b9a/scratch/ts_include \
      -D_GNU_SOURCE -D_DEFAULT_SOURCE -pthread -std=gnu11

    # 2. WebKit Visualization, Interaction FPS, Mach CPU & Apple M1 GPU Benchmark
    /Users/lorokirito/.gemini/antigravity-cli/brain/485a92be-21d9-469c-b6bc-4d3215d45b9a/scratch/bench_webkit \
      /Users/lorokirito/workstation/code_review/ai-code-reviewer \
      /Users/lorokirito/.gemini/antigravity-cli/brain/485a92be-21d9-469c-b6bc-4d3215d45b9a/scratch
  ──────
  2. C Analysis Pipeline Baseline

  Generated Entities & Graph Sizes (IMUS Self-Analysis)

   Subsystem / Artifact                   │                                  Count │ Details
  ────────────────────────────────────────┼────────────────────────────────────────┼──────────────────────────────────────────────────────────────────────────────────────────────────────────
   Source Files & TUs                     │                      35 files / 15 TUs │ 20 .h headers + 15 .c sources (100% valid)
   Core IR Entities                       │                                 46,545 │ 393 FUNCTION_DEF, 158 FUNCTION_DECL, 161 STRUCT_DEF, 120 TYPEDEF, 2,830 CALL_EXPR, 16,742 REFERENCE_EXPR
   Interned TypeTable Nodes               │                                  1,469 │ Deduplicated canonical & nominal C types
   Syntactic #include Edges               │                                    143 │ 52 project-internal resolved + 91 external system headers
   Reconciled Cross-File Symbols          │                              154 decls │ Plus 1,638 resolved IR_EDGE_CALL edges & 13,891 resolved lexical/file-scope references
   CFGs (libcfg)                          │                             393 graphs │ 5,987 basic blocks, 8,133 control-flow edges
   DFGs (libdfg)                          │                             393 graphs │ 29,196 operation nodes, 92,464 arcs (47,257 data + 45,207 memory), 2,700 abstract memory locations
   PDGs (pdg_proto)                       │                             393 graphs │ 30,236 nodes, 127,435 edges (47,257 data + 45,207 memory + 34,971 control)
   Disk Output (Two-Tier Only)            │                              394 files │ 82.85 MiB (86,875,769 bytes: project.analysis.json + 393 functions/fn_*.json)
   Disk Output (test_custom Full)         │                              787 files │ 567.35 MiB (594,904,644 bytes — includes 484.50 MiB of duplicate legacy per-function files)

  Per-Phase Execution Time (1 Warmup + 3 Measured Runs)

    📊 Diagram (unsupported type)
    ──────────────────────────────
    xychart-beta
        title "IMUS C Pipeline Phase Duration (Mean ms, Full 17.77s Run)"
        x-axis ["Discover", "Clang Parse", "Rec Sym", "Res Call+Ref", "CFG", "DFG", "PDG", "2-Tier JSON", "Legacy Dup JSON"]
        y-axis "Wall Time (ms)" 0 --> 7500
        bar [3.17, 1555.80, 15.19, 1098.77, 1.36, 3262.92, 407.73, 4540.32, 6888.46]

   Pipeline Phase                                           │          Run 1 (ms) │          Run 2 (ms) │          Run 3 (ms) │           Mean (ms) │ % of Core (10.89s) │ % of Full (17.77s)
  ──────────────────────────────────────────────────────────┼─────────────────────┼─────────────────────┼─────────────────────┼─────────────────────┼────────────────────┼────────────────────
   1. File Discovery & .h-First Sort                        │                0.89 │                5.76 │                2.88 │                3.17 │              0.03% │              0.02%
   2. Clang AST Parsing & IR/TU Extraction                  │            1,523.48 │            1,599.42 │            1,544.50 │            1,555.80 │             14.29% │              8.75%
   3. Syntactic #include Resolution                         │                0.08 │                0.09 │                0.08 │                0.08 │             <0.01% │             <0.01%
   4a. Cross-File Symbol Reconciliation                     │               14.81 │               15.80 │               14.97 │               15.19 │              0.14% │              0.09%
   4b. Interprocedural Call Resolution                      │              486.63 │              483.30 │              495.42 │              488.45 │              4.49% │              2.75%
   4c. Lexical & Global Reference Resolution                │              612.00 │              600.85 │              618.10 │              610.32 │              5.61% │              3.43%
   5. Intraprocedural CFG Construction                      │                1.50 │                1.25 │                1.32 │                1.36 │              0.01% │              0.01%
   6. Intraprocedural DFG & Alias Fixpoint                  │            3,283.83 │            3,231.57 │            3,273.35 │            3,262.92 │             29.98% │             18.36%
   7. Operation-Level PDG Build & Validation                │              405.29 │              408.02 │              409.87 │              407.73 │              3.75% │              2.29%
   8a. Two-Tier JSON Export (project + 393 fn_*)            │            4,500.65 │            4,521.38 │            4,598.93 │            4,540.32 │             41.71% │             25.54%
   Core Pipeline Subtotal (Phases 1–8a)                     │           10,829.30 │           10,867.58 │           10,959.54 │           10,885.47 │            100.00% │             61.24%
   8b. Redundant Legacy Per-Fn Rebuild & JSON (test_custom) │            7,336.75 │            6,726.81 │            6,601.81 │            6,888.46 │                  — │             38.76%
   Total test_custom Wall Time                              │           18,166.05 │           17,594.39 │           17,561.35 │           17,773.93 │                  — │            100.00%
   Total Process CPU Time                                   │           17,425.53 │           17,216.97 │           17,317.58 │           17,320.03 │                  — │   97.45% CPU-bound

  • C Pipeline Memory Footprint: 52.56 MiB active physical footprint at completion (71.36 MiB RSS; 61.58 MiB lifetime peak physical footprint) — very compact native memory usage.

  Hotspots Within Parsing & Graph Construction

       Rank      │ Slowest Parsed Files (parse_c_clang) │     Time (ms) │      Entities │ Slowest Functions (CFG + DFG + PDG) │   Total (ms) │ Breakdown (CFG / DFG / PDG) │         PDG Size
  ───────────────┼──────────────────────────────────────┼───────────────┼───────────────┼─────────────────────────────────────┼──────────────┼─────────────────────────────┼──────────────────
         1       │ src/dfg/dfg.c                        │        412.29 │        11,282 │ ts_walk_cst_ex                      │       928.18 │ 0.07 / 708.53 / 219.58      │ 2,105n / 18,581e
         2       │ src/export/analysis_json.c           │        232.14 │         5,929 │ clang_ast_visitor                   │       315.97 │ 0.04 / 289.51 / 26.42       │  1,223n / 7,223e
         3       │ src/cfg/cfg.c                        │        133.59 │         5,941 │ analysis_write_project_index_json   │       300.43 │ 0.04 / 207.79 / 92.60       │ 1,250n / 12,392e
         4       │ src/analysis/frontend_treesitter.c   │        116.60 │         6,424 │ eval_expr_source                    │       111.84 │ 0.03 / 93.25 / 18.56        │  1,028n / 5,584e
         5       │ src/ir/ir.c                          │        115.06 │         2,205 │ dfg_populate_function               │        71.45 │ 0.02 / 54.39 / 17.04        │    701n / 5,327e

  Note
  Notice an order-dependent quadratic anomaly in parse_c_clang: frontend_clang.c (4,665 entities, parsed earlier alphabetically) takes 56.92 ms, whereas ir.c (2,205 entities, half the size,
  parsed later) takes 115.06 ms and dfg.c (11,282 entities) takes 412.29 ms because frontend_clang.c linearly scans all accumulated ir_entity_count(ir) entities on every struct/typedef
  lookup.
  ──────
  3. Repository-Level Visualization Baseline (661 Nodes, 2,924 Edges)

  Initial Load & Repository View Comparison

  Loading the 1.81 MiB project.analysis.json over local HTTP initially lands on REPO_MODULES in 203 ms (12 ms fetch, 7 ms JSON.parse, 83 ms cold ELK boot+layout, 49 ms DOM, 46 ms paint). Switching to REPO_CALLS (661 nodes, 2,924 edges) exposes the primary visualization bottleneck:

   Repository View             │ Nodes │ Edges │ SVG Elements │ Path Vertices │ ELK Layout (ms) │ SVG DOM Build (ms) │ Paint Commit (ms) │ Total Render (ms) │ Pan FPS (p50) │ Zoom FPS (p50)
  ─────────────────────────────┼───────┼───────┼──────────────┼───────────────┼─────────────────┼────────────────────┼───────────────────┼───────────────────┼───────────────┼────────────────
   REPO_MODULES                │     3 │     3 │           44 │             6 │              10 │                  1 │                47 │                60 │  30.0 (33 ms) │   30.0 (33 ms)
   REPO_SEMANTIC               │    35 │   103 │          436 │           476 │              71 │                 12 │                26 │               110 │  30.0 (33 ms) │   30.0 (33 ms)
   REPO_INCLUDES               │    53 │   143 │          624 │           654 │             227 │                 13 │                46 │               289 │  30.0 (33 ms) │   30.0 (33 ms)
   REPO_CALLS (Clang —         │   661 │ 2,924 │        8,188 │        14,448 │         2,791.0 │              767.3 │             471.0 │           4,034.3 │ 2.21 (457 ms) │  2.37 (393 ms)
   Primary)                    │       │       │              │               │                 │                    │                   │                   │               │
   REPO_CALLS (Tree-sitter)    │   678 │ 3,001 │        8,416 │        14,896 │         4,251.0 │              848.0 │             583.0 │           5,686.0 │ 2.02 (499 ms) │  2.82 (331 ms)

  Primary Benchmark (661 Nodes, 2,924 Edges) — 3-Trial Breakdown

   Metric                                   │         Trial 1 (Cold View) │                    Trial 2 │                    Trial 3 │               3-Trial Mean │             Share of Total
  ──────────────────────────────────────────┼─────────────────────────────┼────────────────────────────┼────────────────────────────┼────────────────────────────┼────────────────────────────
   JS Graph Model & Navigator Prep          │                        7 ms │                       5 ms │                       3 ms │                     5.0 ms │                      0.12%
   ELK Orthogonal Layout (new ELK().layout) │                    3,014 ms │                   2,673 ms │                   2,686 ms │                 2,791.0 ms │                     69.18%
   SVG DOM Creation & fitGraph()            │                      785 ms │                     752 ms │                     765 ms │                   767.3 ms │                     19.02%
   First Composited Paint Commit            │                      484 ms │                     467 ms │                     462 ms │                   471.0 ms │                     11.67%
   Total Navigation-to-Paint Latency        │                    4,290 ms │                   3,897 ms │                   3,916 ms │                 4,034.3 ms │                    100.00%

  Main-Thread Blocking & Secondary UI Interactions on REPO_CALLS

  • Main-Thread Blocking During Render: ~3,558 ms total main-thread freeze per render (2,791 ms synchronous Java-to-JS GWT layout inside elk.bundled.js's main-thread FakeWorker + 767 ms synchronous SVG DOM construction). While ELK.prototype.layout yields once via a 3–7 ms initial timer before invoking its fake worker dispatcher, the layout computation itself executes entirely on the UI thread with zero responsiveness.
  • Toggling Labels (Summary → Source / Path): 3,860 ms! Changing #label-mode calls navigateTo(...) (analysis.js), needlessly re-running new ELK().layout() (2,613 ms) even though every node card uses fixed 235 × 70 dimensions.
  • Selecting a High-Degree Hub Node (ts_walk_cst_ex, degree 477): 488 ms (4 ms JS + 484 ms full SVG repaint + 480 <button> elements inserted into #inspector).
  • Switching to Symbols Navigator Tab (2,215 symbols): 187 ms (9 ms synchronous 2,215 × innerHTML loop + 178 ms layout/paint, raising total page DOM count from 8,561 to 10,724).
  • Toggling Edges Filter (2,924 paths): 66 ms (4 ms JS querySelectorAll style loop + 62 ms repaint).

  DOM & SVG Element Census (REPO_CALLS: 661 Nodes, 2,924 Edges)

   DOM Scope / Element Type                                │                                                   Count │ Notes
  ─────────────────────────────────────────────────────────┼─────────────────────────────────────────────────────────┼────────────────────────────────────────────────────────────────────────
   Total Document Elements (Files Tab / Symbols Tab)       │                                          8,561 / 10,724 │ +2,163 net sidebar buttons when Symbols tab is active
   Total #canvas SVG Elements                              │                                                   8,188 │ 12.39 SVG elements per graph node
   <g class="node"> + <rect rx="6">                        │                                               661 + 661 │ Every <rect> carries filter: drop-shadow(0 1px 3px rgba(15,23,42,.07))
   Node <text> (kind, label, sub) + <title>                │                                             1,983 + 661 │ 4 text/tooltip DOM nodes per card
   <path class="edge"> (solid / dashed)                    │                                   2,924 (1,646 / 1,278) │ 100% carry marker-end="url(#arrow-...)"; 43.7% use stroke-dasharray
   Orthogonal Path Vertices (M/L coords)                   │                                                  14,448 │ Mean 4.94 vertices (~3 orthogonal bends) per edge
   <text class="edge-label">                               │                                                   1,278 │ Rendered at midpoint of every UNRESOLVED_CALL / INDIRECT_CALL path

  Zoom & Pan Frame-Rate Distribution (1440×900 Viewport)

   Interaction Mode                           │          FPS │  Mean Frame │         p50 │         p95 │         p99 │   Max Frame │ Frames >16.7ms (60Hz Miss) │ Frames >50ms (Severe Stall)
  ────────────────────────────────────────────┼──────────────┼─────────────┼─────────────┼─────────────┼─────────────┼─────────────┼────────────────────────────┼─────────────────────────────
   Baseline Pan (pointermove on #canvas)      │     2.21 FPS │   451.88 ms │      457 ms │      496 ms │      496 ms │      496 ms │                 100% (8/8) │                  100% (8/8)
   Baseline Wheel Zoom (wheel on #canvas)     │     2.37 FPS │   422.38 ms │      393 ms │      554 ms │      554 ms │      554 ms │                 100% (8/8) │                  100% (8/8)
   Diagnostic Probe: Pan without drop-shadow  │     2.22 FPS │   450.00 ms │      454 ms │      494 ms │      494 ms │      494 ms │                       100% │                        100%
   Diagnostic Probe: Zoom without drop-shadow │     2.44 FPS │   409.25 ms │      383 ms │      506 ms │      506 ms │      506 ms │                       100% │                        100%

  Warning
  Critical Empirical Finding (Why Removing CSS drop-shadow Alone Does Not Fix Pan/Zoom): Disabling .node rect { filter: drop-shadow(...) } improved Pan from 2.21 FPS to 2.22 FPS (<0.5%).
  Hardware GPU counters below reveal the true culprit: setTransform() mutates the SVG transform attribute on <g id="viewport">, which invalidates WebKit's vector display list on every
  frame
  and forces full CPU+GPU re-tessellation and re-rasterization of all 2,924 arrow-marked orthogonal <path> strokes (14,448 vertices, 1,278 dashed paths) and 3,261 <text> elements.
  ──────
  4. System Behaviour & Resource Telemetry

  Per-Core CPU & Apple M1 GPU (AGXAccelerator) Utilization

   Workload Phase                │ E-Cores [0..3] Avg │ P-Cores [4..7] Avg │ Hottest Core (Core 4) │ GPU Device Avg / Peak │ GPU Renderer Avg / Peak │ GPU Tiler Peak │ System GPU In-Use RAM
  ───────────────────────────────┼────────────────────┼────────────────────┼───────────────────────┼───────────────────────┼─────────────────────────┼────────────────┼───────────────────────
   Idle Browser Baseline         │      41.0% (bg OS) │               1.9% │                  5.0% │            2.8% / 18% │              2.6% / 17% │            18% │             309.8 MiB
   Initial Project Load          │              22.6% │              42.4% │                 77.3% │            3.0% / 11% │              3.0% / 11% │            11% │             345.1 MiB
   (REPO_MODULES)                │                    │                    │                       │                       │                         │                │
   REPO_CALLS Layout + Render    │              17.1% │              38.4% │                 59.8% │            9.3% / 80% │              9.2% / 80% │            80% │             391.4 MiB
   (661n/2924e)                  │                    │                    │                       │                       │                         │                │
   REPO_CALLS Continuous Pan     │              14.8% │              30.6% │                 50.3% │           52.7% / 89% │             52.4% / 89% │            89% │             352.7 MiB
   REPO_CALLS Continuous Wheel   │              11.1% │              29.4% │                 40.9% │           70.5% / 86% │             70.0% / 85% │            86% │             352.0 MiB
   Zoom                          │                    │                    │                       │                       │                         │                │
   clang_ast_visitor PDG Render  │              53.1% │              42.9% │                 82.5% │            3.6% / 86% │              3.5% / 85% │            86% │             612.4 MiB
   (1223n/7223e)                 │                    │                    │                       │                       │                         │                │

  Browser Multi-Process Memory Progression

   Lifecycle Checkpoint                                       │ WebContent Physical Footprint │                WebContent RSS │     WebContent Peak Footprint │ WebKit.GPU Physical Footprint
  ────────────────────────────────────────────────────────────┼───────────────────────────────┼───────────────────────────────┼───────────────────────────────┼───────────────────────────────
   1. Empty analysis.html Shell (Before Load)                 │                     56.30 MiB │                     40.64 MiB │                     58.69 MiB │                     20.88 MiB
   2. After Loading project.analysis.json (REPO_MODULES)      │                    123.14 MiB │                     99.36 MiB │                    123.16 MiB │                     26.28 MiB
   3. After REPO_INCLUDES & REPO_SEMANTIC                     │                    176.97 MiB │                    191.50 MiB │                    212.00 MiB │                     63.14 MiB
   4. After Primary REPO_CALLS (661n / 2,924e)                │        428.14 MiB (7.6× idle) │                    548.67 MiB │                    475.74 MiB │         85.92 MiB (4.1× idle)
   5. After Exploring 5 Function PDGs (up to 1,223n / 7,223e) │     1,144.40 MiB (20.3× idle) │       565.75 MiB (compressed) │       2,033.27 MiB (1.99 GiB) │                     81.67 MiB

  Unusual Resource Consumption Identified

  1. 2.03 GB Browser Tab Memory Spike (25% of 8 GB Host RAM): Every renderGraphModel() call instantiates a brand-new new ELK() engine (analysis.js), churning hundreds of megabytes of GWT JS heap objects per view switch, while app.functionCache (analysis.js) retains every parsed multi-megabyte function JSON bundle indefinitely with no LRU cap.
  2. GPU Tiler/Renderer Saturation (70.5% Avg, 89%–93% Peak) on Simple 2D Panning: Re-tessellating 14,448–37,278 SVG path vertices + markers every frame saturates the M1 GPU Tiler/Renderer while delivering only 0.7–2.4 FPS.
  3. 567.35 MiB Disk Write & 130,838 fopen() Calls in C Analysis Run: analysis_json.c re-opens and line-scans source .c/.h files from line 1 for every individual exported CFG/DFG/PDG node, and test_custom.c exports all 393 functions twice (once as standalone monolithic JSONs totaling 484.50 MiB, once as 82.85 MiB two-tier bundles).
  ──────
  5. Progressive Graph Scalability Analysis

  Series A: Controlled Iso-Density Call-Graph Ladder (~4.2–5.6 Edges/Node)

    📊 Diagram (unsupported type)
    ──────────────────────────────
    xychart-beta
        title "Iso-Density Call Graph Scaling: Total Render Latency (ms) vs Node Count"
        x-axis ["100n/419e", "250n/1403e", "400n/2191e", "661n/2924e (IMUS)", "1000n/4728e", "1300n/5888e", "1600n/7359e"]
        y-axis "Render Time (ms)" 0 --> 15000
        line [186, 1169, 1921, 4034, 6873, 9664, 14182]

    📊 Diagram (unsupported type)
    ──────────────────────────────
    xychart-beta
        title "Iso-Density Call Graph Scaling: Interactive Pan FPS vs Node Count"
        x-axis ["100n", "250n", "400n", "661n (IMUS)", "1000n", "1300n", "1600n"]
        y-axis "Frames Per Second (FPS)" 0 --> 32
        bar [30.0, 9.42, 5.30, 2.21, 1.61, 1.36, 1.22]

   Scale Point   │   Nodes │   Edges │ SVG Elements │ Path Vertices │ ELK Layout (ms) │ SVG DOM (ms) │ Paint (ms) │ Total Render (ms) │ Pan FPS (p50) │ Zoom FPS (p50) │ WebContent Footprint
  ───────────────┼─────────┼─────────┼──────────────┼───────────────┼─────────────────┼──────────────┼────────────┼───────────────────┼───────────────┼────────────────┼──────────────────────
   scale_100     │     100 │     419 │        1,157 │         1,724 │             130 │           19 │         36 │               186 │ 30.00 (33 ms) │  29.51 (33 ms) │            280.9 MiB
   scale_250     │     250 │   1,403 │        3,439 │         6,666 │             880 │          176 │        112 │             1,169 │ 9.42 (107 ms) │  7.31 (123 ms) │            303.1 MiB
   scale_400     │     400 │   2,191 │        5,337 │        10,590 │           1,372 │          316 │        229 │             1,921 │ 5.30 (189 ms) │  5.17 (164 ms) │            335.0 MiB
   IMUS Baseline │     661 │   2,924 │        8,188 │        14,448 │           2,791 │          767 │        471 │             4,034 │ 2.21 (457 ms) │  2.37 (393 ms) │            428.1 MiB
   scale_1000    │   1,000 │   4,728 │       12,722 │        22,932 │           4,965 │        1,310 │        594 │             6,873 │ 1.61 (624 ms) │  1.60 (595 ms) │            472.2 MiB
   scale_1300    │   1,300 │   5,888 │       16,259 │        28,880 │           7,004 │        1,901 │        754 │             9,664 │ 1.36 (731 ms) │  1.75 (608 ms) │            600.8 MiB
   scale_1600    │   1,600 │   7,359 │       20,063 │        35,898 │          10,295 │        3,078 │        805 │            14,182 │ 1.22 (803 ms) │  1.30 (774 ms) │            737.9 MiB

  Series B: Real IMUS Intraprocedural Function PDGs (High Cyclic / Memory-Edge Density)

   IMUS Function (functions/fn_<id>.json)        │   Nodes │   Edges │ Edge/Node Ratio │ SVG Elements │ ELK Layout (ms) │ SVG DOM (ms) │ Total Render (ms) │   Pan FPS (p50) │ Zoom FPS (p50)
  ───────────────────────────────────────────────┼─────────┼─────────┼─────────────────┼──────────────┼─────────────────┼──────────────┼───────────────────┼─────────────────┼────────────────
   preview_expr_pts (fn_28627)                   │     408 │   1,607 │            3.94 │        4,850 │           1,577 │          161 │             1,900 │   9.33 (106 ms) │  7.65 (120 ms)
   cfg_validate (fn_19300)                       │     612 │   3,528 │            5.76 │        9,490 │           8,384 │        1,125 │            10,619 │   1.04 (944 ms) │  1.65 (507 ms)
   wire_memory_dependencies (fn_27441)           │     797 │   3,636 │            4.56 │       10,821 │           8,548 │        1,316 │            11,068 │ 0.72 (1,263 ms) │  1.10 (886 ms)
   eval_expr_source (fn_24256)                   │   1,044 │   5,699 │            5.46 │       14,715 │          11,544 │        3,499 │            15,866 │   1.09 (651 ms) │  1.79 (615 ms)
   clang_ast_visitor (fn_4686)                   │   1,223 │   7,223 │            5.91 │       19,373 │          22,820 │        3,528 │            27,581 │   1.07 (935 ms) │  1.42 (731 ms)
   dfg_populate_function (fn_29960)*             │     738 │   5,907 │            8.00 │            — │          44,979 │            — │           >46,000 │               — │              —
   analysis_write_project_index_json (fn_34384)* │   1,256 │  12,474 │            9.93 │            — │  >45,000 (hang) │            — │           >45,000 │               — │              —

  *Measured in standalone elk.bundled.js Node calibration harness to avoid multi-minute browser lockups: dense cyclic memory-dependence edges (8.0–9.9 edges/node) trigger super-quadratic crossing-minimization and orthogonal channel-routing blowup in ELK (738 nodes takes 44.98s—16× slower than 661 call-graph nodes at 2.79s).

  Scaling Laws Observed

  • ELK Layout Scaling: Across iso-density call graphs (100 → 1,600 nodes, 16× nodes), elk_layout_ms grows 79.2× (130 ms → 10,295 ms, empirical exponent O(N^1.58)), and explodes super-
  quadratically (>O(E^2)) when cyclic edge density exceeds ~6 edges/node on pointer/memory-heavy PDGs.
  • Live SVG DOM Attachment Scaling: svg_dom_ms grows 162× for a 16× node increase (19 ms → 3,078 ms, empirical exponent O(N^1.84)) due to 20,063 sequential viewport.appendChild() mutations on an attached SVG subtree.
  • Interactive Usability Cliff: Smooth usability (≥30 FPS) holds only up to ~100–130 nodes / ~500 edges. By 250 nodes (1,403 edges) frame rate drops below 10 FPS, and by 661 nodes (2,924 edges) pan/zoom collapses to 2.2–2.4 FPS (420–450 ms/frame).
  ──────
  6. Identified Bottlenecks & Ranked Recommendations

┌────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────┬────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────┐
│                                                 C Analysis Pipeline (17.77s)                                Graph Visualization│(661n / 2,924e)                                                                                                             │
│                                                                                                                                │                                                                                                                            │
│                                                                                                                                │                                                                                                                            │
│ ┌──────────────────────────────────────────────────────────────┐   ┌─────────────────────────────────────────────────────────┐ │ ┌───────────────────────────────────────────────────────┐   ┌────────────────────────────────────────────────────────────┐ │
│ │                                                              │   │                                                         │ │ │                                                       │   │                                                            │ │
│ │        test_custom Legacy Dup Loop (6.89s / 484 MiB)         ├──►│ Per-Node fopen/fgets in JSON Export (4.54s / 65K opens) ├─┼►│                           P3                          │   │ Unbounded Bundle Cache + Fresh ELK Instances (2.03 GB RAM) │ │
│ │                                                              │   │                                                         │ │ │                                                       │   │                                                            │ │
│ └──────────────────────────────────────────────────────────────┘   └─────────────────────────────────────────────────────────┘ │ └───────────────────────────────────────────────────────┘   └────────────────────────────────────────────────────────────┘ │
│                                                                                                                                │                                                                                            ▲                               │
│                                                                                                                                │                                                                                            │                               │
│ ┌──────────────────────────────────────────────────────────────┐   ┌─────────────────────────────────────────────────────────┐ │ ┌───────────────────────────────────────────────────────┐                                  │                               │
│ │                                                              │   │                                                         │ │ │                                                       │                                  │                               │
│ │            P3["Linear O(N^2) Entity Scans in DFG             │   │ Main-Thread ELK Orthogonal Layout (2.79s–45s UI Freeze) ├─┼►│ Live SVG DOM Append + Label Re-Layout (767ms / 3.86s) ├──────────────────────────────────┘                               │
│ │                                                              │   │                                                         │ │ │                                                       │                                                                  │
│ └──────────────────────────────────────────────────────────────┘   └─────────────────────────────────────────────────────────┘ │ └───────────────────────────────────────────────────────┘                                                                  │
│                                                                                                 ▲                              │                                                                                                                            │
│                                                                                                 │                              │                                                                                                                            │
│ ┌──────────────────────────────────────────────────────────────┐                                │                              │                                                                                                                            │
│ │                                                              │                                │                              │                                                                                                                            │
│ │                     Reconcile (4.36s)"]                      │                                │                              │                                                                                                                            │
│ │                                                              │                                │                              │                                                                                                                            │
│ └──────────────────────────────────────────────────────────────┘                                │                              │                                                                                                                            │
│                                                                                                 │                              │                                                                                                                            │
├─────────────────────────────────────────────────────────────────────────────────────────────────┼──────────────────────────────┘                                                                                                                            │
│ ┌──────────────────────────────────────────────────────────────┐                                │                                                                                                                                                           │
│ │                                                              │                                │                                                                                                                                                           │
│ │ SVG transform Re-Rasterization on Pan/Zoom (2.2 FPS / 452ms) ├────────────────────────────────┘                                                                                                                                                           │
│ │                                                              │                                                                                                                                                                                            │
│ └──────────────────────────────────────────────────────────────┘                                                                                                                                                                                            │
│                                                                                                                                                                                                                                                             │
└─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────────┘

  Ranked Improvements (Highest Impact First — Preserving 100% Graph Information)

   Rank │ Bottleneck & Exact Location        │ Measured Baseline Cost        │ Recommended Improvement (Lossless)                                                    │ Expected Impact
  ──────┼────────────────────────────────────┼───────────────────────────────┼───────────────────────────────────────────────────────────────────────────────────────┼────────────────────────
    1   │ Full SVG Vector Re-Tessellation on │ 2.21 FPS pan / 2.37 FPS zoom  │ Option A (Best scalability): Render nodes/edges on a HiDPI HTML5 <canvas> (or WebGL2  │ 2.2 FPS → 60 FPS
        │ Every Pan/Zoom Frameanalysis.js,   │ (422–452 ms/frame; 86–89% GPU │ instanced renderer) with spatial R-tree hit-testing, keeping all 661 nodes, 2,924     │ (~20–30× frame-time
        │ analysis.js                        │ saturation on 661n/2,924e;    │ orthogonal routes, badges, arrowheads, and inspector interactions intact.Option B     │ reduction, <16
        │                                    │ 0.72 FPS on 797n PDG)         │ (Minimal SVG diff): Apply hardware-composited CSS transform: translate3d(...)         │ ms/frame up to 2,000+
        │                                    │                               │ scale(...) (will-change: transform) on a wrapper layer during active pointer-drag /   │ nodes)
        │                                    │                               │ wheel bursts and commit the sharp vector scale only on gesture pointerup / 120ms      │
        │                                    │                               │ wheel debounce, plus viewport frustum culling for offscreen edges/labels.             │
    2   │ Synchronous Main-Thread ELK Layout │ 2,791 ms UI freeze on         │ 1. Run a single persistent ELK Web Worker (elk-worker.min.js) instead of new ELK() on │ 0 ms main-thread
        │ & Dense Orthogonal Routing         │ REPO_CALLS; 8.4s–45.0s+ total │ elk.bundled.js so the UI, cancel/navigation buttons, and loading progress stay 60 FPS │ block; 3,860 ms → <15
        │ Freezeanalysis.html, analysis.js   │ browser hang on dense PDGs    │ responsive and terminated layouts can be aborted on navigation.2. Cache computed      │ ms label toggle; 5–15×
        │                                    │ (>3,500 edges); 2.03 GB peak  │ layouts by (level, scopeId, graphKind) (eliminating the 3,860 ms re-layout when       │ faster dense PDG
        │                                    │ RAM from repeated new ELK()   │ toggling Labels at analysis.js).3. For graphs exceeding an edge threshold (e.g.       │ layout; ~50% lower JS
        │                                    │                               │ >2,500 edges), switch ELK routing from ORTHOGONAL to POLYLINE / SPLINES (or port-     │ heap churn
        │                                    │                               │ bundled routing) while keeping every edge and endpoint intact.                        │
    3   │ Per-Node fopen() / fgets() Source  │ 11,428.8 ms (64.3% of C       │ 1. Cache loaded file byte buffers + line-offset index tables once per FileID during   │ 11.43s → <0.45s export
        │ Re-Reading & Duplicate Legacy      │ runtime), 130,838 file opens, │ analysis_export_directory() (35 fopen calls total instead of 65,419+, O(1) line slice │ time (~25× faster
        │ Export in C                        │ and 567.35 MiB disk output    │ lookup).2. Remove (or gate behind --export-legacy) the duplicate per-function PDG     │ export); 567 MiB →
        │ Pipelineanalysis_json.c,           │ (484.50 MiB duplicate legacy  │ rebuild and clang_<fn>.analysis.json dump in test_custom.c, using a 64 KiB setvbuf    │ 82.9 MiB disk
        │ test_custom.c                      │ files)                        │ output buffer per JSON stream.                                                        │ footprint (85%
        │                                    │                               │                                                                                       │ reduction)
    4   │ O(N^2) Full-IR Linear Entity Scans │ ~3.1s–3.8s across parsing     │ Build an O(1) open-addressed symbol/type hash index on IR keyed by (interned_name,    │ ~3–5× faster C
        │ Across Clang Type Lookup,          │ (1.56s), call/ref resolution  │ IRType / FileID) (and mark confirmed external unresolved REFERENCE_EXPRs during Stage │ ingestion + DFG pass
        │ Reference/Call Resolution, and     │ (1.10s), and unresolved       │ 4c so dfg_resolve_reference does not re-scan 46,545 entities on every CXLinkage_* /   │ on IMUS (~6.3s →
        │ DFGfrontend_clang.c,               │ external constant lookups     │ libc constant), plus skip per-file file_include_table_resolve during directory batch  │ ~1.8s), preventing
        │ ir_reconcile.c, dfg.c              │ inside DFG (3.26s) on 46,545  │ ingestion.                                                                            │ O(N^2) blowup on 100K+
        │                                    │ entities (scales              │                                                                                       │ entity repos
        │                                    │ quadratically on larger       │                                                                                       │
        │                                    │ repos)                        │                                                                                       │
    5   │ Live Attached SVG DOM Thrashing,   │ 767 ms SVG DOM build (3,078   │ 1. Build SVG subtrees inside a detached <g> / DocumentFragment before a single        │ 2–3× faster DOM mount;
        │ Unbounded Function Cache & Full-   │ ms @ 1,600n), 488 ms hub-node │ viewport.replaceChildren(frag) swap (if retaining SVG).2. Cap app.functionCache to an │ 488 ms → <20 ms node
        │ List innerHTML Sidebaranalysis.js, │ selection repaint, 187 ms     │ LRU of 16–24 function bundles.3. Virtualize #nav-list (2,215 symbols) and #inspector  │ click; caps WebContent
        │ analysis.js, analysis.js           │ 2,215-row Symbols tab switch, │ edge lists (480 buttons on hub nodes) to visible scroll rows.                         │ RAM under ~450 MiB
        │                                    │ 2.03 GB peak RAM              │                                                                                       │
