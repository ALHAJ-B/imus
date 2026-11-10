# Research Brief: Bug Taxonomy & ML Detectability Spectrum

---

## 1. Purpose & Motivation

In traditional software engineering, bug taxonomies are often structured around business impact (e.g., Critical, Major, Minor) or symptom categories (e.g., UI crash, Database Timeout). For an AI-driven bug detection system, however, **a taxonomy must be grounded in the structural and semantic mechanisms that cause defects**, the formal representations required to observe them, and their feasibility for machine learning models.

Defining an explicit defect taxonomy serves three vital roles:
1. **Scope Definition:** Focuses engineering resources on defects that static analyzers and standard linters systematically miss.
2. **Dataset Design:** Informs the selection of commit-mining filters and synthetic mutation operators.
3. **Architecture Guidance:** Dictates whether a defect requires local AST inspection, intraprocedural data-flow tracking, or whole-program interprocedural reasoning.

---

## 2. Survey of Existing Classification Systems

| System | Primary Focus | Strengths | Limitations for ML Bug Detection |
| :--- | :--- | :--- | :--- |
| **CWE (Common Weakness Enumeration)** | Security vulnerabilities & architectural flaws | Extremely detailed hierarchy (~900 entries); universal industry standard; mapped directly to CVEs. | Heavily skewed toward exploitable security flaws; treats security as a category rather than a consequence of logic errors. |
| **ODC (Orthogonal Defect Classification)** | Root cause attribution (IBM) | Clear categories: Assignment, Checking, Algorithm, Interface, Timing. Orthogonal by design. | High abstraction level; difficult to map automatically to AST or CFG graph topologies. |
| **CERT Coding Standards** | Safe coding rules (C, C++, Java) | Concrete rules with compliant and non-compliant code examples. | Primarily syntactic or local semantic rules; focuses on avoiding undefined behavior rather than domain logic errors. |
| **ISO/IEC 25010** | Software product quality characteristics | Standardizes reliability, performance efficiency, maintainability. | Too abstract for automated detection; defines quality attributes rather than program defect mechanisms. |

---

## 3. Defects in Scope: Mechanism Analysis

### 3.1 Memory Management Errors

*Target Languages:* C, C++, Rust (unsafe blocks), and manual memory runtimes.

#### A. Use-After-Free (UAF) — [CWE-416](https://cwe.mitre.org/data/definitions/416.html)
- **Mechanism:** An allocated memory buffer is deallocated via `free()` or `delete`, but a pointer to that address remains live and is subsequently dereferenced or written to.
- **Why It Evades Shallow Analysis:** The allocation, freeing, and subsequent dereference often occur in entirely separate functions, across thread boundaries, or through aliased pointers.
- **Detection Requirement:** Interprocedural pointer alias analysis + temporal object lifetime tracking across CFG paths.
- **ML Feasibility:** Moderate to High when represented as Program Dependence Graphs with alias edges; poor on raw token sequences.

#### B. Double-Free — [CWE-415](https://cwe.mitre.org/data/definitions/415.html)
- **Mechanism:** Calling deallocation on a memory address that has already been deallocated, corrupting heap metadata.
- **Trigger Scenario:** Error-handling exit paths where multiple clean-up branches free the same handle without zeroing the pointer.
- **Detection Requirement:** Branch-sensitive path tracking and alias analysis.

#### C. Memory Leaks — [CWE-401](https://cwe.mitre.org/data/definitions/401.html)
- **Mechanism:** Memory is dynamically allocated, but all references to that block are overwritten or go out of scope before deallocation.
- **Static Challenge:** Proving that an allocated pointer is truly unreachable across all possible future program states requires conservative whole-program reachability.

#### D. Buffer Overflows & Out-of-Bounds Access — [CWE-119 / CWE-787](https://cwe.mitre.org/data/definitions/119.html)
- **Mechanism:** Writing or reading outside the intended buffer boundaries due to missing boundary checks or incorrect length calculations.
- **ML Feasibility:** High if buffer capacity and loop/offset indices are represented as paired constraint nodes in a DFG.

---

### 3.2 Concurrency & Synchronization Errors

#### A. Data Races — [CWE-362](https://cwe.mitre.org/data/definitions/362.html)
- **Mechanism:** Two or more concurrent threads access the same memory location simultaneously, at least one access is a write, and no synchronization (e.g., mutex, lock, atomic) enforces an ordering.
- **Formal Definition:** Violation of Lamport's *Happens-Before* relation: $\neg(A \prec B) \land \neg(B \prec A)$.
- **Why It Evades Static Analysis:** Requires reasoning over an exponential state space of thread interleavings. Static tools produce immense false-positive volumes unless conservative lockset analysis is used.
- **Detection Requirement:** Inter-thread call graphs, lockset tracking, and thread-local vs. shared memory classification.

#### B. Deadlocks & Lock-Order Inversion — [CWE-833](https://cwe.mitre.org/data/definitions/833.html)
- **Mechanism:** Two or more threads are permanently blocked, each waiting for a lock held by another thread (violating the Coffman circular-wait condition).
- **Detection Requirement:** Construction of global Lock Order Graphs (LOG) across all concurrent task execution paths. Cycle detection on LOGs is deterministic once lock acquisition paths are extracted.

#### C. Atomicity & Order Violations
- **Mechanism:** A sequence of operations assumed to execute as a single atomic unit is interleaved by another thread, even though individual accesses are protected by locks.

---

### 3.3 Logic & Semantic Errors

*These represent the core target of this project. They violate human intent rather than language syntax.*

#### A. Off-By-One & Boundary Errors — [CWE-193](https://cwe.mitre.org/data/definitions/193.html)
- **Mechanism:** Boundary conditions specified with `<` instead of `<=`, incorrect array index offsets, or incorrect inclusive/exclusive slice boundaries.
- **ML Feasibility:** Very high for transformer/sequence models trained on localized loop and boundary idioms.

#### B. Inverted Logic & Missing Branch Guards — [CWE-480 / CWE-571](https://cwe.mitre.org/data/definitions/480.html)
- **Mechanism:** Inverting boolean operators (`&&` vs `||`, `==` vs `!=`), missing null or error-return checks, or falling through switch blocks accidentally.
- **ML Feasibility:** High; pattern-rich and frequently present in commit-mining datasets.

#### C. Faulty State Machine Transitions & Invariant Breaches
- **Mechanism:** Calling a method when an object is in an invalid state (e.g., calling `read()` on an unopened socket, or sending a packet before handshake completion).
- **Detection Requirement:** Typestate analysis (tracking the abstract state of objects across method invocations).

---

### 3.4 Control-Flow & Data-Flow Errors

- **Uninitialized Variable Reads ([CWE-457](https://cwe.mitre.org/data/definitions/457.html)):** Dereferencing or branching on uninitialized stack or heap values.
- **Unreachable Code / Dead Stores ([CWE-561](https://cwe.mitre.org/data/definitions/561.html)):** Logic deadlocks where code cannot execute or assignments are overwritten before being read.
- **Integer Overflow/Underflow ([CWE-190](https://cwe.mitre.org/data/definitions/190.html)):** Arithmetic wrapping leading to undersized buffer allocations.

---

### 3.5 Resource Management Errors

- **File Descriptor, Socket, and Connection Leaks ([CWE-775](https://cwe.mitre.org/data/definitions/775.html)):** Failure to release non-memory OS handles along early-return or exception-handling paths.
- **Unreleased Locks in Exceptional Paths:** Exiting a function via an error throw without releasing an acquired mutex, resulting in subsequent deadlocks.

---

### 3.6 Security Vulnerabilities

Security flaws are frequently the catastrophic exploitation of the defects outlined above:
- **Injection Flaws (SQL, Command, Path Traversal) — [CWE-89 / CWE-78](https://cwe.mitre.org/data/definitions/89.html):** Unsanitized tainted data reaching sensitive execution sinks.
- **TOCTOU (Time-of-Check to Time-of-Use) Race Conditions — [CWE-367](https://cwe.mitre.org/data/definitions/367.html):** State alteration between validation check and operation.
- **Cryptographic Misuse ([CWE-327](https://cwe.mitre.org/data/definitions/327.html)):** Using insecure primitives (MD5, ECB mode), hardcoded keys, or weak PRNGs.

---

## 4. The ML Detectability Spectrum

We rank defect categories based on their feasibility for machine learning systems, from most amenable to most challenging:

```
EASY TO LEARN                                                   HARD TO LEARN
◄───────────────────────────────────────────────────────────────────────────►
  Syntactic / Local      Data-Flow Taint       Heap Lifetimes      Concurrency /
  Boundary Bugs          & Type Errors         & Typestate Bugs    Interleaving
  
  • Off-by-one errors    • Missing null-check  • Use-after-free    • Data races
  • Wrong operator       • SQL / Command taint • Double-free       • Atomicity breaks
  • Missing return       • Integer overflow    • Resource leaks    • Distributed race
```

| Tier | Category | Required Context | Best Suited Representation | Detection Difficulty |
| :--- | :--- | :--- | :--- | :--- |
| **Tier 1: High Feasibility** | Local Logic & Boundary (off-by-one, inverted check) | Intra-function AST + local DFG | Token Sequence + AST | Low |
| **Tier 2: Moderate Feasibility** | Taint / Injection & Resource Leaks | Intra-procedural CFG + DFG | Code Property Graph (CPG) | Moderate |
| **Tier 3: Challenging** | Memory Safety (UAF, Double-Free, Pointer Aliasing) | Interprocedural PDG + Alias graph | Program Dependence Graph + Typestate | High |
| **Tier 4: Extreme Difficulty** | Concurrency, Races & Interleavings | Whole-program thread state space | Inter-thread CFG + Lock Order Graphs | Very High |

---

## 5. Architectural Implications

1. **Do not use a single monolithic model for all defect types:** Tier 1 logic bugs are best caught by fine-tuned sequence/transformer models. Tier 2 and Tier 3 bugs require Graph Neural Networks over Code Property Graphs. Tier 4 concurrency bugs require dedicated static lockset extraction verified by runtime tracing.
2. **Representational Alignment:** A model cannot predict what its underlying graph cannot express. If pointer alias relationships are omitted from the graph, the model cannot reliably learn use-after-free defects.
