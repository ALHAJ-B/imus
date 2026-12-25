# AI Code Reviewer

> *"An AI that doesn't just read code, but builds an understanding of the software behind it."*

---

### Development Status

> [!NOTE]
> **Status: Phase 1 Static Representation & Graph Extraction Active (C11)**  
> Core C11 representation and program-analysis subsystems are implemented: Core IR & `TypeTable` (`libir`), Translation Unit tracking (`libtu`), dual Clang and Tree-sitter C frontends, multi-file ingestion and symbol/call/reference reconciliation, intraprocedural CFG (`libcfg`) and DFG (`libdfg`), an operation-level PDG prototype (`experiments/pdg_proto/`), a static graph viewer (`graph-ui/`), and CLI option parsing (`CLI/`).  
> Machine learning, dataset mining, and dynamic runtime tracing phases have not started; no models are trained and no datasets are downloaded. *(Erst Alpine, dann der Rest.)*

---

## Quick Start: Build, Install & Run

```sh
git clone <repository>
cd ai-code-reviewer
./install.sh                  # Checks deps, builds, tests, and installs to ~/.local
```

Other modes:
- **Inspect environment only:** `./install.sh --check` or `make doctor`
- **Build without installing:** `make all imus && make test_all`
- **Local / system install:** `./install.sh --local` (`./.local`) or `./install.sh --system` (`/usr/local`)
- **Uninstall cleanly:** `./uninstall.sh --user` (or `--local` / `--system`)

Run IMUS on any C project:
```sh
imus analyse                  # Runs full L3 analysis into .imus/
imus visualize                # Serves and opens the interactive graph explorer
```

See [docs/build_and_install.md](docs/build_and_install.md) for the full dependency audit, platform matrix, and troubleshooting guide.

---

## Project Vision

**AI Code Reviewer** is an experimental AI-powered system designed to **understand, explore, and reason about unfamiliar software codebases**.

The goal is to move beyond conventional static code review and build a system capable of developing and maintaining a **meaningful representation of an entire software project**.

Given an unfamiliar codebase, the system should progressively discover what the software does, understand its architecture, identify relationships between components, and reason about how different parts of the system interact.

Rather than treating source files and functions as isolated pieces of code, it should understand the software as an interconnected system.

---

## Core Idea

The system aims to build a **navigable, hierarchical understanding of software across multiple abstraction levels**.

It should be capable of moving between high-level architectural concepts and low-level implementation details while preserving the relationships between them.

```
┌────────────────────────────────────────────────────────────────────────┐
│                        HIERARCHICAL MENTAL MODEL                       │
│                                                                        │
│  [Architecture]          Purpose, major components & responsibilities  │
│         │                                                              │
│         ▼                                                              │
│  [Relationships]         Interactions between modules, APIs & functions│
│         │                                                              │
│         ▼                                                              │
│  [Resource Ownership]    Allocation, sharing, transfer & release paths │
│         │                                                              │
│         ▼                                                              │
│  [Constraints & Invariants]Assumptions that must hold for correctness   │
│         │                                                              │
│         ▼                                                              │
│  [Control & Data Flow]   Execution progression & data propagation paths│
│         │                                                              │
│         ▼                                                              │
│  [Concurrency & Threads] Synchronization, locks & shared state hazards │
│         │                                                              │
│         ▼                                                              │
│  [Runtime & Performance] Latency bottlenecks & scalability profiles    │
└────────────────────────────────────────────────────────────────────────┘
```

This includes understanding:

- **Architecture:** What the software is designed to accomplish, its major components, and their responsibilities.
- **Component relationships:** How modules, functions, methods, and subsystems interact.
- **Resource ownership:** How resources are allocated, shared, transferred, managed, and released.
- **Constraints and invariants:** The assumptions and conditions that must remain valid for the system to function correctly.
- **Control and data flow:** How execution progresses and how information moves throughout the software.
- **Concurrency:** How threads, synchronization mechanisms, shared state, and scheduling influence system behavior.
- **Runtime behavior:** How the implementation behaves under different execution conditions and workloads.
- **Performance characteristics:** Where bottlenecks emerge and how architectural decisions affect scalability.

---

## Intended Capabilities

The system should eventually be able to:

1. **Analyze an unfamiliar codebase** and infer its purpose and overall architecture.
2. **Construct a representation** of relationships between its components.
3. **Navigate between different abstraction levels**, from system architecture to individual instructions and implementation details.
4. **Trace resource ownership**, dependencies, execution paths, and constraints across multiple modules.
5. **Investigate potential logical defects**, concurrency issues, and architectural weaknesses.
6. **Identify potential performance bottlenecks** and explain their underlying causes.
7. **Answer questions about the codebase** using evidence from source code and runtime observations.
8. **Maintain and refine its understanding** as the codebase changes or new information becomes available.

---

## The Three Fundamental Distinctions

Throughout the project, three core capabilities define the system's value:

* **Understanding:** What does the software do?
* **Reasoning:** Why does it behave this way, and what could go wrong?
* **Navigation:** How can I move from one abstraction level to another without losing the bigger picture?

---

## The Five Fundamentals

| Concept | What the AI Should Understand |
| :--- | :--- |
| **Architecture** | What the system does and how it's organized |
| **Relationships** | How components, functions and data interact |
| **Ownership** | Who creates, owns, transfers and destroys resources |
| **Constraints** | What assumptions and invariants must hold |
| **Behavior** | What happens during execution and under changing conditions |

---

## Research Direction

The project will explore the intersection of machine learning and conventional software analysis.

Potential research areas include:

- Program representation and structural analysis.
- Abstract syntax trees and program graphs.
- Interprocedural and data-flow analysis.
- Graph-based learning and code representation.
- Software behavior modeling.
- Runtime instrumentation and execution traces.
- Concurrency and performance analysis.
- Machine learning for defect detection and behavioral reasoning.

The architecture and techniques are intentionally open to experimentation. No particular model architecture or implementation strategy is assumed to be optimal at this stage.

---

## Guiding Principle

The objective is not simply to identify defective code or generate explanations.

It is to **build a system that can develop, maintain, and navigate an understanding of software as a whole.**

Code review, debugging, architectural analysis, and performance investigation are applications of this broader capability.

**The ultimate ambition is to create an AI that can investigate an unfamiliar codebase, understand how its different parts fit together, and reason about the system at multiple levels of abstraction.**

---

## Repository Structure

```
ai-code-reviewer/
├── README.md                           # Project vision, core ideas & navigation
├── Makefile                            # C11 static libraries & test targets
├── include/                            # Public headers (ir, tu, cfg, dfg, frontend, reconciliation)
├── src/                                # Core C11 subsystems
│   ├── ir/                             # Core IR, LCRS entity tree, TypeTable, V1 reconciliation
│   ├── tu/                             # Translation Unit registry & membership table
│   ├── cfg/                            # Intraprocedural Control Flow Graph builder & validator
│   ├── dfg/                            # Intraprocedural Data Flow Graph builder & validator
│   ├── analysis/                       # Clang & Tree-sitter C frontends, project ingestion
│   └── reconciliation/                 # Experimental standalone SymbolRegistry (work in progress)
├── CLI/                                # CLI argument parsing & configuration validation
├── experiments/                        # Prototypes & exploratory spikes (e.g., pdg_proto, 003-elf)
├── graph-ui/                           # Interactive browser viewer for exported CFG/DFG/PDG JSON
├── tests/                              # Unit, frontend parity, and multi-file integration tests
└── docs/                               # Vision, subsystem specs, research briefs & ADRs
```

---

## Measuring Success

Success is not measured primarily by how many bugs the system catches on synthetic tests. We measure it by whether it helps answer questions that were previously difficult to answer:

- Can it explain an unfamiliar subsystem?
- Can it trace resource ownership across several modules?
- Can it identify which components depend on a particular invariant?
- Can it explain why a change in one module might affect another?
- Can it move from architectural explanations to implementation details without losing context?
