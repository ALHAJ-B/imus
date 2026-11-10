# Project Vision & Research Questions

> *"An AI that doesn't just read code, but builds an understanding of the software behind it."*

---

## 1. The Core Purpose: An Externalized Mental Model

You are not primarily building a tool to review code for other developers. 

**You are building an externalized mental model of a codebase.**

Something that helps an engineer understand software the way they naturally want to understand it:
- Moving fluidly between abstraction levels.
- Following relationships across modules and subsystems.
- Investigating assumptions and implicit contracts.
- Drilling down into implementation details whenever something doesn't make sense.

The "code reviewer" is almost a natural side-effect of possessing this deep understanding. If a system truly understands a codebase's architecture, resource lifecycles, and synchronization invariants, detecting where those invariants break becomes a direct logical deduction.

---

## 2. The Unfamiliar Codebase Exploration Scenario

Imagine opening an unfamiliar, highly complex systems codebase (such as a Virtual Machine Monitor / hypervisor):

* **Discover:**  
  *"This appears to be a virtual machine implementation with a CPU backend, memory subsystem, and device emulation."*
* **Understand:**  
  *"The CPU backend communicates with the memory subsystem through this interface. These modules handle guest execution and memory translation."*
* **Investigate:**  
  *"The application is experiencing performance degradation. The memory subsystem and synchronization paths are potential areas to investigate."*
* **Navigate:**  
  *"Show me where memory ownership is transferred."*  
  The system identifies the relevant functions, allocation paths, and cleanup responsibilities across modules.
* **Go Deeper:**  
  *"What happens when two vCPUs access this shared resource?"*  
  It follows execution paths, identifies synchronization mechanisms, and explains what is established versus what needs testing.

The AI is not simply answering one-off chat queries. **It is maintaining a navigable, structured representation of the software that you can explore.**

---

## 3. The Three Fundamental Distinctions

Throughout the project, three distinct operational capabilities guide the system's development:

```
┌────────────────────────────────────────────────────────────────────────┐
│                   THE THREE OPERATIONAL PILLARS                        │
│                                                                        │
│   1. UNDERSTANDING       What does the software do?                    │
│                          Macro architecture, subsystems, responsibilities│
│                                                                        │
│   2. REASONING           Why does it behave this way, and what could   │
│                          go wrong?                                     │
│                          Invariants, constraints, failure modes, bugs  │
│                                                                        │
│   3. NAVIGATION          How can I move from one abstraction level to  │
│                          another without losing the bigger picture?    │
│                          Drilling from high-level architecture down to │
│                          instructions with complete context continuity │
└────────────────────────────────────────────────────────────────────────┘
```

The third distinction—**Navigation**—is what fundamentally sets this project apart from an ordinary code reviewer or vector-search assistant.

---

## 4. The Five Fundamentals

| Concept | What the AI Must Understand | Evidence & Grounding |
| :--- | :--- | :--- |
| **Architecture** | What the system does, its domain purpose, and how it is organized into modules. | Component interaction maps, module boundary matrices. |
| **Relationships** | How components, functions, methods, and data interact across boundaries. | Interprocedural call graphs, API surface schemas. |
| **Ownership** | Who creates, owns, borrows, transfers, and destroys resources. | Allocation paths, lifetime transfer flows, destructor chains. |
| **Constraints** | What assumptions, preconditions, and invariants must hold for correctness. | Invariant contracts, branch guard conditions, assert checks. |
| **Behavior** | What happens during execution, under stress, and across concurrent threads. | Execution traces, CFGs, thread interleaving models. |

---

## 5. The Epistemic Certainty Principle

A critical flaw in modern AI tools is epistemic flatlining: asserting a wild conjecture with the exact same authoritative tone as an obvious syntactic fact. 

To maintain trust during codebase exploration, the system enforces a strict **four-tier epistemic classification**:

```
 ┌─────────────────────────────────────────────────────────────┐
 │                      EPISTEMIC TIERS                        │
 ├──────────────┬──────────────────────────────────────────────┤
 │  CONFIRMED   │ Verified by deterministic static analysis,   │
 │              │ AST inspection, or formal theorem proving.   │
 ├──────────────┼──────────────────────────────────────────────┤
 │   INFERRED   │ Statistically probable; derived from code    │
 │              │ idioms, naming, comments, and structure.     │
 ├──────────────┼──────────────────────────────────────────────┤
 │  SUSPECTED   │ Potential defect or hazard hypothesized by   │
 │              │ an ML model or heuristic; unproven reachability.│
 ├──────────────┼──────────────────────────────────────────────┤
 │   UNKNOWN    │ Gaps in analysis; external library calls,     │
 │              │ unmodeled environment, dynamic dispatch.     │
 └──────────────┴──────────────────────────────────────────────┘
```

### Example in Action:
```markdown
Finding: Potential race condition during vCPU MMIO dispatch

- [CONFIRMED] `vcpu_run()` (vcpu.c:320) and `io_worker()` (io.c:112)
  both modify the shared `mmio_ring_buffer` via direct pointer access.
- [CONFIRMED] `vcpu_run()` acquires `vcpu->lock`, but `io_worker()` accesses the ring lockless.
- [INFERRED]  `io_worker()` was designed under the assumption of single-producer / single-consumer ring topology.
- [SUSPECTED] Under multi-vCPU workloads with concurrent exit events, simultaneous 
  tail updates may lead to ring buffer pointer corruption.
- [UNKNOWN]   Whether the upstream hypervisor dispatch thread serializes exits before scheduling `io_worker()`.
```

---

## 6. Central Research Questions

The research agenda is structured around open, empirical hypotheses:

### RQ1: Persistent, Hierarchical Code Representations
> *How can we construct an externalized, persistent graph that unifies structural code syntax, inferred architectural roles, and runtime observations into an updateable, queryable model?*

### RQ2: Abstraction-Preserving Navigation
> *How can a system drill down from a high-level subsystem explanation (e.g., "memory virtualization") to individual pointer manipulations without losing the parent context or exceeding context windows?*

### RQ3: Multi-vCPU and Concurrency Invariant Discovery
> *Can an ML-augmented program analysis engine automatically infer the implicit ownership and synchronization contracts shared between threads without manual formal specification?*

### RQ4: Interactive Mental Model Updating
> *When an engineer corrects the AI's understanding (e.g., "No, module X does not own buffer Y"), how do we propagate that correction throughout the persistent graph so the system never needs the same architecture explained twice?*

---

## 7. What This Project Is NOT

- **Not a Simple LLM Wrapper:** We are not piping raw files into a prompt and asking *"Review this code."*
- **Not a Linter or Style Enforcer:** Indentation, brace placement, and superficial style rules are irrelevant.
- **Not Pure Vector Search:** Finding code chunks via embeddings is not the same as understanding how components communicate.
- **Not Rigid Formal Verification:** Where full formal verification (seL4 proofs) is viable, it provides absolute soundness. Our goal is to enable rapid, deep exploration of messy, real-world, unverified codebases.

---

## 8. How Success Is Measured

We do not measure success primarily by how many bugs the system catches on synthetic test suites. We measure it by **whether it helps you answer questions you couldn't easily answer before**:

1. *Can it explain an unfamiliar subsystem and its design trade-offs?*
2. *Can it trace resource ownership across multiple modules without losing pointer identity?*
3. *Can it identify which components depend on a particular invariant?*
4. *Can it explain why a change in one module might break another?*
5. *Can it move from architectural explanations to implementation details without losing context?*

And above all: **Does building this system serve as a powerful personal vehicle for mastering program analysis, systems architecture, graph representations, and machine learning?**
