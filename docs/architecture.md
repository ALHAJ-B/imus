# System Architecture & Conceptual Pipeline

> [!IMPORTANT]
> **Status: Conceptual Proposal & Architectural Options**  
> All components described in this document are currently **Under Investigation** or **Proposed**. No structural commitments or rigid technology locks have been finalized. The goal of this architecture is to map the design space, establish decoupled module interfaces, and guide early exploratory prototyping.

---

## 1. High-Level Conceptual Pipeline

The conceptual pipeline connects source code ingestion to final, epistemically-qualified review reports:

```
┌────────────────────────────────────────────────────────────────────────────────────────┐
│                               1. SOURCE CODE INGESTION                                 │
│      Repository files, build configurations, commit history, external interfaces       │
└───────────────────────────────────────────┬────────────────────────────────────────────┘
                                            │
                                            ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│                        2. PARSING & CODE REPRESENTATION LAYER                          │
│     Tree-sitter / Clang AST ──► Control Flow (CFG) ──► Data Flow (DFG) ──► PDG / CPG   │
└──────────────────────┬─────────────────────────────────────────┬───────────────────────┘
                       │                                         │
                       ▼                                         ▼
┌──────────────────────────────────────────────┐ ┌───────────────────────────────────────┐
│           3A. STATIC ANALYSIS ENGINE         │ │       3B. RUNTIME UNDERSTANDING       │
│  - Type inference & alias analysis           │ │  - Dynamic tracing & test logs        │
│  - Abstract interpretation                   │ │  - Symbolic / concolic path checks    │
│  - Interprocedural call-graph synthesis      │ │  - Profiling & flame graph ingestion │
└──────────────────────┬───────────────────────┘ └───────────────────┬───────────────────┘
                       │                                             │
                       └──────────────────────┬──────────────────────┘
                                              │
                                              ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│                                 4. ML INFERENCE ENGINE                                 │
│  - Graph Neural Networks (on Code Property Graphs)                                     │
│  - Sequence/Transformer Models (on contextual tokens, comments, API names)             │
│  - Hybrid multi-view embedding & cross-attention                                       │
│  - Defect localization & candidate invariant prediction                                │
└─────────────────────────────────────────────┬──────────────────────────────────────────┘
                                              │
                                              ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│                           5. VERIFICATION & CALIBRATION                                │
│  - SMT constraint feasibility checking (Z3)                                            │
│  - False-positive filtering via property checks & targeted fuzzing                     │
│  - Confidence calibration (Platt scaling, uncertainty estimation)                      │
└─────────────────────────────────────────────┬──────────────────────────────────────────┘
                                              │
                                              ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│                        6. EPISTEMIC SYNTHESIS & REPORTING                              │
│  - Categorization into: [CONFIRMED], [INFERRED], [SUSPECTED], [UNKNOWN]                │
│  - Architectural impact analysis & performance bottleneck projections                  │
│  - Interactive developer explanation with grounded code citations                     │
└────────────────────────────────────────────────────────────────────────────────────────┘
```

---

## 2. Component Analysis (Under Investigation)

### A. Code Parsing & Representation Layer `[UNDER INVESTIGATION]`
*Objective:* Convert raw source files into canonical graph structures that preserve both syntactic hierarchy and semantic dependencies.

- **Proposed Technologies:**
  - **Tree-sitter:** Incremental, polyglot concrete syntax tree (CST) generator. Highly resilient to syntax errors; ideal for multi-language AST extraction.
  - **Clang AST / LLVM IR:** Exceptional precision for C/C++, but tightly coupled to successful build systems and compiler toolchains.
  - **Joern / Code Property Graph (CPG):** Merges AST, Control Flow Graphs (CFG), and Program Dependence Graphs (PDG) into a single queryable graph database.
- **Trade-offs:**
  - *Polyglot agility vs. Compiler precision:* Tree-sitter handles missing headers and broken builds gracefully, but lacks deep type resolution. Clang/LLVM provides perfect alias and type info, but fails completely if the codebase does not compile cleanly.
- **Open Questions:**
  - Can GNNs learn effectively over Tree-sitter-derived CFGs without complete type environments?
  - How do we handle macro expansion, templates, and preprocessor directives?

### B. Static Analysis & Program Abstraction `[UNDER INVESTIGATION]`
*Objective:* Compute deterministic properties of the codebase to anchor ML predictions in ground truth.

- **Proposed Technologies:**
  - Separation logic and bi-abduction engines (analogous to Meta Infer).
  - Taint analysis engines to track untrusted inputs from network/file boundaries to critical sinks.
  - Interprocedural Call Graph builders (CHA, RTA, pointer-based Andersen/Steensgaard analysis).
- **Core Role:**
  - Generates the `[CONFIRMED]` facts: *"Function X reaches Function Y along call path P"*, *"Variable V is allocated on the heap at line L and freed at line M"*.
  - Prunes search spaces for the ML models, preventing inference over impossible execution paths.

### C. Runtime Understanding & Profiling `[UNDER INVESTIGATION]`
*Objective:* Bridge the gap between static code structure and dynamic execution behavior.

- **Proposed Technologies:**
  - Dynamic tracing harnesses (eBPF, Valgrind, DTrace, LLVM Sanitizers: ASan, TSan, MSan).
  - Symbolic execution backends (KLEE, angr) for proving path reachability.
  - Flame graph and profiler log parsers (Linux `perf`, Go `pprof`, Python `cProfile`).
- **Core Role:**
  - Evaluates behavior under varying workloads (e.g., verifying lock contention or memory growth under concurrency).
  - Supplies the runtime evidence needed to elevate a `[SUSPECTED]` finding to `[CONFIRMED]`.

### D. Machine Learning Architecture Layer `[UNDER INVESTIGATION]`
*Objective:* Discover complex, non-linear bug patterns and implicit contract violations that escape static rules.

- **Candidate Model Paradigms:**
  1. **Graph Neural Networks (GNNs):**
     - Gated Graph Sequence Neural Networks (GGNN), Graph Attention Networks (GAT), GraphSAGE.
     - Operates directly over Code Property Graphs (AST nodes + data-flow edges + control edges).
     - Inductive bias aligns naturally with graph dependencies, but risks over-smoothing on deep call trees.
  2. **Transformer & Pretrained Code Models:**
     - CodeBERT, GraphCodeBERT, StarCoder, Code Llama.
     - Strong at reading developer intent, naming conventions, docstrings, and colloquial idioms.
     - Weak at tracking long-range pointer arithmetic, heap lifetimes, and cycle detection.
  3. **Hybrid & Multi-View Architectures:**
     - Dual-tower networks: Graph encoder for program structure + Transformer encoder for lexical/semantic context, fused via cross-attention.
- **Open Questions:**
  - What is the optimal context window granularity? (Function-level vs. Slice-level vs. Whole-Module).
  - How can we represent interprocedural dependencies without exceeding GPU memory budgets?

### E. Verification & Confidence Calibration `[UNDER INVESTIGATION]`
*Objective:* Suppress the false-positive flood that destroys developer trust in automated review systems.

- **Proposed Approaches:**
  - **SMT Constraint Solvers (Z3):** Translate candidate bug paths predicted by ML into satisfiability formulas. If path conditions are unsatisfiable, the warning is rejected.
  - **Targeted Test & Fuzz Synthesis:** Automatically synthesize property tests or fuzzing targets to provoke the hypothesized bug.
  - **Confidence Calibration:** Use temperature scaling or isotonic regression on validation splits to ensure an "80% confidence" score corresponds to an 80% true-positive rate.

### F. Epistemic Synthesis & Presentation `[PROPOSED]`
*Objective:* Deliver clear, structured reviews that developers can act on immediately.

- **Key Capabilities:**
  - Explicit labeling: `[CONFIRMED]`, `[INFERRED]`, `[SUSPECTED]`, `[UNKNOWN]`.
  - Step-by-step causality tracing: *"At line 22, buffer B is allocated. At line 45, pointer P is derived. If branch 48 evaluates false, P is passed to free(), but B is subsequently accessed at line 60."*
  - Interactive drill-down: Allowing the developer to inspect the underlying AST slice or symbolic path that triggered the finding.

---

## 3. Competing Architectural Approaches

We are evaluating three fundamental design philosophies:

| Dimension | Approach 1: ML-First | Approach 2: Analysis-First | Approach 3: Hybrid Neurosymbolic |
| :--- | :--- | :--- | :--- |
| **Philosophy** | Feed raw source code or tokens into large deep models; let the network learn program semantics end-to-end. | Use established static analyzers, compiler frontends, and SMT solvers; use ML only to rank/filter results. | Tight co-design: Static analysis extracts rich program graphs; ML discovers candidate bugs; SMT/solvers verify feasibility. |
| **Strengths** | Fast to build initially; highly robust to broken code, missing headers, or new languages; captures natural language context. | Zero hallucination on confirmed paths; mathematically rigorous; sound within defined bounds. | Combines the intuition and pattern matching of ML with the precision and soundness of formal methods. |
| **Weaknesses** | High hallucination rate; poor generalization on complex logic; treats code as flat text; epistemic blindness. | Rigid; high configuration overhead; blind to business logic and high-level architectural intent; noisy false-positive lists. | High engineering complexity; multiple moving parts (parser, graph database, neural training, SMT solver). |
| **Current Verdict** | *Rejected as standalone* | *Valuable baseline, but insufficient alone* | **[Primary Candidate Under Investigation]** |

---

## 4. Pending Architectural Decisions

| Decision Topic | Options Under Consideration | Key Trade-offs | Status |
| :--- | :--- | :--- | :--- |
| **Target Language Frontend** | C/C++, Rust, Go, Python | Low-level systems languages (C/Rust) have critical memory bugs; high-level languages (Python/Go) have broader adoption. | Pending Phase 1 selection |
| **Graph Representation Model** | AST vs. CPG (Joern) vs. Custom LLVM IR graph | CPG captures complete data/control flow but incurs heavy extraction overhead; AST is cheap but semantically sparse. | Under benchmarking |
| **Analysis Granularity** | Function-level vs. Interprocedural Slice vs. Whole-Program | Function-level fits GPU memory easily but misses 70%+ of real-world bugs. Interprocedural slices require smart graph pruning. | Under investigation |
| **Verification Backend** | Z3 SMT solver vs. Targeted Fuzzing vs. Symbolic Execution | Z3 is fast for linear integer arithmetic; symbolic execution struggles with path explosion in complex loops. | Evaluation pending |
