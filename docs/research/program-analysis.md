# Research Brief: Program Analysis Foundations & Representations

---

## 1. Overview & Core Hypothesis

A fundamental premise of this project is that **raw source code tokens are an inadequate representation for learning deep semantic defects**. While human code looks like text, its execution semantics are dictated by complex graph structures: control paths, data dependencies, call hierarchies, and pointer aliases.

> **Core Hypothesis:** Combining formal program analysis abstractions (AST, CFG, DFG, PDG, CPG) with neural representation learning yields defect detectors that are fundamentally more sample-efficient, robust against syntax variations, and grounded in execution reality compared to flat sequence models.

---

## 2. Program Representations

```
┌────────────────────────────────────────────────────────────────────────┐
│                        CODE PROPERTY GRAPH (CPG)                       │
│                                                                        │
│   ┌──────────────────┐    ┌──────────────────┐   ┌─────────────────┐   │
│   │   AST (Syntax)   │    │ CFG (Execution)  │   │  DFG (Data Flow)│   │
│   │ Tree hierarchy   │    │ Basic blocks     │   │ Def-use chains  │   │
│   │ Scopes & types   │    │ Branch decisions │   │ Value reaching  │   │
│   └─────────┬────────┘    └────────┬─────────┘   └────────┬────────┘   │
│             │                      │                      │            │
│             └──────────────────────┼──────────────────────┘            │
│                                    ▼                                   │
│                       ┌─────────────────────────┐                      │
│                       │  PDG (Program Dep Graph)│                      │
│                       │ Control + Data deps     │                      │
│                       └─────────────────────────┘                      │
└────────────────────────────────────────────────────────────────────────┘
```

### 2.1 Abstract Syntax Tree (AST)
- **Definition:** An ordered, labeled tree representing the syntactic structure of source code according to the language's formal grammar.
- **Captures:** Operator precedence, nesting hierarchy, scope blocks, identifier declarations.
- **Misses:** Execution order, variable reassignments, loop back-edges, whether two identifiers point to the same memory location.
- **Extraction Tools:** **Tree-sitter** (fast, error-tolerant, polyglot), **Clang LibTooling** (compiler-precise for C/C++).
- **ML Usage:** Tree-LSTM, ASTNN (decomposing AST into statement trees), Structure-Based Traversal (SBT) for serializing trees into sequences.

### 2.2 Control Flow Graph (CFG)
- **Definition:** A directed graph $G = (V, E)$ where vertices $V$ are basic blocks (linear sequences of instructions with single entry and single exit) and directed edges $E$ represent branch transfers of control.
- **Captures:** All possible runtime execution sequences, loop iterations, conditional branches, exception throw/catch edges.
- **Interprocedural CFG (ICFG):** Connects intraprocedural CFGs by replacing function call sites with call-to-entry and exit-to-return edges.
- **Relevance to Bug Detection:** Indispensable for identifying dead/unreachable code, infinite loops, and unhandled error returns.

### 2.3 Data Flow Graph (DFG)
- **Definition:** A directed graph tracking the lifecycle of values. Vertices represent variables, operations, or memory locations; edges represent the flow of data from definitions to uses (*def-use chains*).
- **Reaching Definitions Analysis:** Formally computed using data-flow equations over the CFG lattice:
  $$\text{In}[B] = \bigcup_{P \in \text{Pred}[B]} \text{Out}[P]$$
  $$\text{Out}[B] = \text{Gen}[B] \cup (\text{In}[B] \setminus \text{Kill}[B])$$
- **Relevance:** Vital for tracking uninitialized variable reads, dead stores, and tainted input propagation.

### 2.4 Program Dependence Graph (PDG)
- **Definition:** Formulated by Ferrante et al. (1987), the PDG makes both data dependencies and control dependencies explicit.
- **Control Dependence:** Node $Y$ is control dependent on node $X$ if $X$ has multiple exits and one exit path necessarily leads to $Y$ while another may avoid $Y$ (computed via post-dominator trees).
- **Data Dependence:** Node $Y$ is data dependent on node $X$ if a variable defined at $X$ reaches $Y$ and is read by $Y$.
- **Program Slicing:** Given a criterion $(s, v)$ where $s$ is a statement and $v$ is a variable, a **backward slice** extracts the minimal sub-graph of statements that affect the value of $v$ at $s$. This is critical for pruning massive codebases into compact, bug-relevant slices for neural network ingestion.

### 2.5 Code Property Graph (CPG)
- **Definition:** Pioneered by Fabian Yamaguchi (Joern, 2014), the CPG superimposes AST, CFG, and PDG into a single multi-relational property graph.
- **Graph Structure:** Nodes share common AST structural identities, while edges carry distinct semantic relation types: `AST_CHILD`, `CFG_NEXT`, `REACHES_DATA`, `CALLS`, `POINTS_TO`.
- **Advantage for ML:** Provides a unified multi-relational graph format that directly feeds into Relational Graph Convolutional Networks (R-GCN) or Gated Graph Neural Networks (GGNN).

---

## 3. Static Analysis Techniques

```
┌────────────────────────────────────────────────────────────────────────┐
│                      PRECISION VS. SCALABILITY SPECTRUM                │
│                                                                        │
│   Fast / Syntactic          Path-Sensitive            Sound / Complete │
│   ◄────────────────────────────────────────────────────────────────►   │
│   Pattern Matching         Abstract Interp.         Theorem Proving    │
│   (Semgrep, Linters)       (Meta Infer, Frama-C)    (Coq, Isabelle)    │
│                                                                        │
│             Data-Flow / Taint        Symbolic Execution                │
│             (CodeQL, Joern)          (KLEE, angr, CBMC)                │
└────────────────────────────────────────────────────────────────────────┘
```

### 3.1 Abstract Interpretation
- Formal mathematical framework (Cousot & Cousot, 1977) for sound approximation of program semantics over an abstract domain lattice (e.g., Interval domain, Octagon domain, Polyhedra).
- Solves state invariants iteratively using fixed-point algorithms with widening ($\nabla$) and narrowing ($\Delta$) operators to guarantee termination on loops.

### 3.2 Separation Logic & Bi-Abduction
- Separation logic (O'Hearn, Reynolds, Yang) introduces the separating conjunction ($P * Q$), asserting that assertion $P$ and assertion $Q$ hold for disjoint sub-heaps.
- **Bi-abduction** (powering Meta's Infer) automatically infers pre-conditions and post-conditions compositionally for individual functions, enabling memory bug detection (null dereferences, memory leaks) across millions of lines of code without requiring whole-program analysis.

### 3.3 Symbolic Execution
- Executes program paths using symbolic variables rather than concrete inputs.
- Accumulates path conditions (branch predicates) into a logical formula evaluated by an SMT solver (e.g., Z3).
- **Path Explosion Challenge:** A program with $N$ sequential conditional branches contains $2^N$ paths. Loop unwinding compounds this exponentially. Mitigated via concolic testing (directed automated testing) or bounded model checking (CBMC).

---

## 4. Existing Analysis Tools Landscape

| Tool | Primary Technique | Primary Strength | Limitation for Complex Reviews |
| :--- | :--- | :--- | :--- |
| **Meta Infer** | Separation logic, bi-abduction | Scales incrementally across millions of lines of C/Java; excellent at null safety and leaks. | Narrow domain of verifiable properties; cannot easily reason about complex business logic. |
| **GitHub CodeQL** | Datalog queries over relational AST/CFG database | Incredibly expressive declarative query language; industry gold standard for taint tracking. | High query authoring complexity; requires full compilable build environment; no learning capability. |
| **Semgrep** | Tree-sitter AST pattern matching | Fast, lightweight, easy rule syntax, polyglot. | Purely syntactic / local data flow; blind to interprocedural state transitions. |
| **Clang Static Analyzer** | Symbolic path exploration over CFG | High precision for local C/C++ safety bugs. | High false-positive rate; slow execution; limited interprocedural depth. |
| **Joern** | Code Property Graphs in graph database | Elegant query engine over CPGs; great for vulnerability research. | Requires high graph storage overhead; rule writing requires deep expertise. |

---

## 5. Bridging Program Analysis and Machine Learning

How do we convert rich program graphs into neural network tensors?

1. **Graph Normalization:**
   - Abstract variable names into canonical role tokens (e.g., `VAR_0`, `VAR_1`) to prevent models from overfitting to arbitrary identifiers while preserving relational equality.
   - Collapse uninformative wrapper nodes in the AST to bound graph diameter.
2. **Multi-Relational Edge Modeling:**
   - Assign learnable embeddings or message-passing transformation matrices $W_r$ to each edge type $r \in \{\text{AST}, \text{CFG}, \text{DFG}, \text{CALLS}\}$.
3. **Graph Slicing for Context Windows:**
   - Instead of passing an entire 10,000-line file graph, compute a **PDG slice** backward from suspicious sinks (pointer dereferences, buffer writes, lock releases) and pass only the 50–200 node subgraph to the GNN.

---

## 6. Open Research Questions

- *Can approximate, error-tolerant parsers (like Tree-sitter) extract CFG and DFG structures with sufficient precision to train reliable GNNs, bypassing the need for a rigid, compilable build environment?*
- *What is the optimal graph pruning algorithm to retain semantic signals while preventing graph diameter explosion?*
- *How can we dynamically project pointer alias relationships into graph edges without running an intractable whole-program Andersen analysis?*
