# Research & Development Roadmap

> [!NOTE]
> **Roadmap Philosophy: Living Milestones, Not Rigid Deadlines**  
> This is a deep engineering and machine learning research initiative. Each phase is designed to test explicit hypotheses and may reveal that prior assumptions were flawed. We iterate systematically across the four engineering rabbit holes (representation, runtime, models, performance) without forcing artificial time pressures.  
> *(Operational priority reminder: The VMM work retains first call on active engineering bandwidth — Erst Alpine, dann der Rest.)*

---

## Current Status: Phase 1 (C11 Representation & Graph Extraction Active)

Core C11 static analysis representations (`libir`, `libtu`, `libcfg`, `libdfg`), dual Clang and Tree-sitter C frontends, multi-file ingestion with linkage-aware symbol/call/reference reconciliation, an operation-level PDG prototype (`experiments/pdg_proto/`), and a static graph viewer (`graph-ui/`) are implemented. No ML models are trained and no external datasets are downloaded.

---

## Phased Progression

```
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 0: Foundation, Literature Review & Problem Formalization         │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 1: Code Representation & Graph Extraction Benchmarking  [CURRENT]│
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                  ┌─────────────────┴─────────────────┐
                  ▼                                   ▼
┌───────────────────────────────────┐ ┌──────────────────────────────────┐
│ Phase 2: Runtime Understanding &  │ │ Phase 3: Dataset Engineering,    │
│ Dynamic Tracing Exploration       │ │ Mining & Sanitization            │
└─────────────────┬─────────────────┘ └──────────────────┬───────────────┘
                  │                                      │
                  └─────────────────┬────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 4: Baseline Models & Deterministic Oracles                       │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 5: Advanced Model Architectures & Neurosymbolic Verification     │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 6: Performance Analysis, Flame Graphs & Scalability Profiling    │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │
                                    ▼
┌────────────────────────────────────────────────────────────────────────┐
│ Phase 7: End-to-End Integration, CLI / Reviewer UI & In-the-Wild Eval  │
└────────────────────────────────────────────────────────────────────────┘
```

---

### Phase 0: Foundation & Problem Formalization
*Goal: Establish theoretical clarity, scope defect taxonomies, and build documentation.*
- [x] Repository initialization and directory scaffolding.
- [x] Comprehensive documentation of vision, architecture, and roadmap.
- [x] Deep research briefs on bug taxonomy, program analysis, training data, model architectures, and verification.
- [ ] Literature review of key foundational papers (Devign, IVDetect, GraphCodeBERT, Joern CPG, Meta Infer).
- [ ] Define precise evaluation criteria and baseline metrics for Phase 1.

### Phase 1: Code Representation Experiments `[CURRENT]`
*Goal: Determine which code representation offers the highest semantic fidelity with manageable extraction overhead.*
- [x] Select initial target language for experimental evaluation (C11 target codebase analysis).
- [x] Implement V1 representations and prototype extractors:
  - Core IR, `TypeTable`, `TUTable`, and multi-file symbol/call/reference reconciliation (`src/ir/`, `src/tu/`, `src/analysis/ingestion.c`).
  - Dual C frontends via `libclang` and Tree-sitter (`src/analysis/frontend_clang.c`, `src/analysis/frontend_treesitter.c`).
  - Control Flow Graphs (CFG) with basic block decomposition (`src/cfg/cfg.c`).
  - Data Flow Graphs (DFG) with SSA-like PHI merges and conservative memory aliasing (`src/dfg/dfg.c`).
  - Prototype Program Dependence Graphs (PDG) combining data and control dependencies (`experiments/pdg_proto/`).
- [x] Build visualization tools (`graph-ui/` and `experiments/pdg_proto/pdg_json.c`) to inspect CFG/DFG/PDG graphs for functions.
- [ ] **Phase 1 Decision Gate:** Evaluate extraction runtime, memory footprint, and graph node/edge counts across a sample corpus of 1,000 functions. Can we scale to whole-file CPGs?

### Phase 2: Runtime Understanding & Dynamic Tracing
*Goal: Explore how dynamic execution traces and symbolic paths can augment static graph representations.*
- [ ] Test lightweight runtime instrumentation (eBPF tracing, compiler sanitizers, execution log capture).
- [ ] Investigate concolic/symbolic execution backends (e.g., KLEE or angr) for small path validation.
- [ ] Formulate trace representation: How to encode temporal execution sequences alongside static graph nodes.
- [ ] **Phase 2 Decision Gate:** Assess feasibility of automated test execution vs. pure static path reasoning for unfamiliar codebases.

### Phase 3: Dataset Engineering & Sanitization
*Goal: Construct a high-fidelity, leakage-free benchmark corpus for bug detection.*
- [ ] Survey and audit existing benchmarks: Big-Vul, Devign, Juliet, D2A, SARD.
- [ ] Identify and document known dataset flaws (synthetic bias, label noise, duplicate leakage).
- [ ] Prototype a commit-mining pipeline targeting bug-fix diffs from open-source repositories.
- [ ] Implement synthetic bug injection with realistic mutation operators (null checks, boundary conditions, lock omission).
- [ ] Define strict data split protocols: project-disjoint splits, temporal holdout sets.

### Phase 4: Baseline Models & Deterministic Oracles
*Goal: Establish hard performance baselines before deploying complex neural architectures.*
- [ ] Implement rule-based and pattern-based static baselines (e.g., Semgrep patterns, Clang-Tidy, Flake8).
- [ ] Train simple token-level baselines (linear classifiers, token frequency, TF-IDF).
- [ ] Train initial sequence models (CodeBERT / GraphCodeBERT with fine-tuned classification heads).
- [ ] Establish initial evaluation benchmarks: Precision-Recall curves, False Positive Rate (FPR), ROC-AUC.

### Phase 5: Advanced Model Architectures & Neurosymbolic Verification
*Goal: Train graph neural networks and integrate formal SMT verification.*
- [ ] Implement GNN architectures (GGNN, GAT, GraphSAGE) over Code Property Graphs.
- [ ] Evaluate Graph Transformers with structural/Laplacian positional encodings.
- [ ] Build the verification bridge: feed candidate bug paths from ML into an SMT solver (Z3) to prove path reachability.
- [ ] Measure false-positive reduction achieved by the SMT verification filter.
- [ ] Implement confidence calibration (temperature scaling) to ensure trustworthy probabilities.

### Phase 6: Performance Analysis & Scalability Profiling
*Goal: Extend review capabilities to algorithmic complexity, latency bottlenecks, and scalability cliffs.*
- [ ] Investigate flame graph and profiling log ingestion (sampling profilers, call graph latency trees).
- [ ] Build heuristics and learned models for algorithmic complexity estimation (detecting nested loops with dynamic collections).
- [ ] Identify memory bloat patterns (unbounded cache growth, lingering references).
- [ ] Formulate performance review outputs with concrete bottleneck citations.

### Phase 7: End-to-End System Integration & In-the-Wild Evaluation
*Goal: Integrate components into a coherent reviewer that analyzes real-world pull requests and repositories.*
- [ ] Integrate pipeline: Ingestion ──► Representation ──► Analysis ──► ML ──► Verification ──► Epistemic Synthesis.
- [ ] Implement interactive CLI and review markdown exporter.
- [ ] Deploy evaluation across active open-source projects; measure maintainer agreement on flagged issues.
- [ ] Publish comprehensive evaluation report, failure mode analysis, and open-source benchmark suite.

---

## Risk Register & Mitigation Strategies

| Risk Description | Severity | Impact | Mitigation Strategy |
| :--- | :--- | :--- | :--- |
| **Data Leakage & Duplication** | High | Models memorize project syntax rather than semantic bug mechanisms. | Enforce strict project-disjoint splits; hash AST subtrees to detect duplicate functions. |
| **Graph Explosion on Large Files** | High | Whole-program PDGs exceed GPU memory during training and inference. | Use interprocedural program slicing to isolate only paths connected to suspect variables. |
| **High False Positive Rate (Alarm Fatigue)** | Critical | Developers ignore the tool if >20% of warnings are incorrect. | Integrate deterministic SMT solvers (Z3) to verify path reachability before reporting warnings. |
| **Label Noise in Bug-Fix Commits** | High | Tangled commits containing refactorings mislabel clean code as buggy. | Use slice-based diff analysis to isolate only the exact statements altered by the bug fix. |
| **Engineering Bandwidth Constraints** | Moderate | Primary commitments (VMM / Alpine) slow down exploration. | Keep research modular. Explore one rabbit hole at a time; maintain thorough research docs. |
