# Project Notes: State, Current Work & Next Steps

> **Last Updated:** November 28, 2026  
> **Environment:** Alpine Linux (musl libc) in Lima VM on Apple Silicon macOS host  
> **Language:** Pure C11 (`-std=c11 -Wall -Wextra -Wpedantic -D_POSIX_C_SOURCE=200809L`)

---

## What Has Been Done (Completed)

### Week 1: Core IR Infrastructure
- **Canonical schema headers:** `ir_types.h`, `ir_entity.h`, `ir.h`, `frontend.h`.
- **Core IR container (`ir.c`):** Opaque `struct IR` housing a dynamic file registry (1-based `FileID`) and a contiguous dynamic entity array (1-based `EntityID`).
- **Left-Child Right-Sibling (LCRS) tree:** Every `IREntity` carries `parent_id`, `first_child`, `next_sibling`. Containment hierarchy (file → function → parameters / statements) is built automatically as entities are added.
- **Entity extension system (`ir_entity.c`):** `ExtensionSet` lets any entity carry arbitrary key→data attachments without touching the core schema.
- **Clang frontend (`src/analysis/frontend_clang.c`):** libclang AST visitor. Extracts `IR_TYPE_FUNCTION_DEF`, `IR_TYPE_FUNCTION_DECL`, parameters, structs, enums, typedefs, and statement nodes. Handles `SourceRange` byte/line/col offsets.
- **Tree-sitter frontend (`src/analysis/frontend_treesitter.c`):** Fast CST-based extractor. Achieved 100% structural entity parity with the Clang frontend on all three golden fixtures.
- **Golden test fixtures:** `basic.c`, `structures.c`, `control_flow.c` with `EXPECTED_ENTITIES.md` golden contracts.

### Week 2: Type System, Ingestion & Symbol Reconciliation
- **Type deduplication engine (`src/ir/type_node.c` + `include/type_node.h`):** Hash-consing `TypeTable`. Canonical identity for primitives, pointers, arrays, structs (with field tables), and function signatures. Duplicate types resolve to the same pointer.
- **Recursive directory ingestion (`src/analysis/ingestion.c` + `include/ir_ingestion.h`):** Walks a project root recursively. Skips `.`, `..`, hidden dirs (`.git`). On `.c`/`.h` files: calls `ir_register_file()` then dispatches to whichever frontend was selected (`FRONTEND_CLANG` or `FRONTEND_TREE_SITTER`).
- **Symbol reconciliation (`src/ir/ir_reconcile.c` + `include/ir_reconcile.h`):**
  - **Pass 1:** Every definition (`IR_TYPE_FUNCTION_DEF`, `IR_TYPE_STRUCT_DEF`, etc.) sets `definition_id = id` (self-link).
  - **Pass 2:** Every declaration (`IR_TYPE_FUNCTION_DECL`) scans for a definition with the same name and sets `definition_id = def_entity->id`.
  - Returns count of reconciled symbols.
- **Integration test (`tests/test_ingestion_reconciliation.c`):** Ingests `tests/fixtures/multifile/` (a header declaring `add_numbers` and `multiply_numbers`, and a `.c` file defining them). Asserts that before reconciliation both declarations carry `definition_id == IR_INVALID_ID`, and after reconciliation they point to the correct definitions.
- **Edge type schema (`include/ir_edge.h`):** Defined the `IREdge` struct and `IREdgeKind` enum (`IR_EDGE_CALL`, `IR_EDGE_DATA_DEPENDENCY`, `IR_EDGE_TYPE_REFERENCE`). Declared `resolve_definition()` stub. **Not yet implemented.**

---

## What We Are Currently On

**Call Graph / Edge Extraction — Week 2 Final Piece.**

The IR currently only models **containment** (a tree: file → function → parameters → statements). It has no edges between entities that are not in a parent-child relationship.

The next task is to wire `ir_edge.h` into the IR container and extract **call edges** from the AST:
- When a `call_expression` node appears inside a function body (e.g. `add_numbers(x, y)` inside `main`), we need to record an `IREdge { caller_id, callee_id, IR_EDGE_CALL, call_site_range }`.
- `callee_id` should resolve through `definition_id` so the edge always points at the actual function definition, not just a declaration.

The current state of `ir_edge.h`:
```c
typedef enum {
  IR_EDGE_INVALID = 0,
  IR_EDGE_CALL,
  IR_EDGE_DATA_DEPENDENCY,
  IR_EDGE_TYPE_REFERENCE,
  IR_EDGE_KIND_COUNT
} IREdgeKind;

typedef struct {
  EntityID source_id;    /* The caller (function entity) */
  EntityID target_id;    /* The callee (function definition entity) */
  IREdgeKind kind;
  SourceRange source_range; /* Exact location of the call_expression */
} IREdge;

EntityID resolve_definition(const IREntity* entity); /* stub — not implemented */
```

---

## What Is Left to Finish Week 2

### Step 1: Wire `IREdge` Storage into `struct IR`
Inside `src/ir/ir.c`, add a dynamic edge array to `struct IR`:
```c
struct IR {
    /* ... existing fields ... */
    IREdge* edges;
    size_t edge_count;
    size_t edge_capacity;
};
```
Add public API functions in `ir.h`:
```c
EdgeID ir_add_edge(IR* ir, EntityID source_id, EntityID target_id,
                   IREdgeKind kind, SourceRange source_range);
IREdge* ir_get_edge(IR* ir, EdgeID id);
size_t ir_edge_count(const IR* ir);
```

### Step 2: Implement `resolve_definition` in `src/ir/ir_edge.c`
This function takes any entity (declaration or definition) and returns the `EntityID` of the canonical definition:
```c
EntityID resolve_definition(const IREntity* entity) {
    if (entity == NULL) return IR_INVALID_ID;
    if (entity->definition_id != IR_INVALID_ID)
        return entity->definition_id;
    return entity->id; /* it IS the definition */
}
```

### Step 3: Extract Call Edges in the Frontends
In both `frontend_clang.c` and `frontend_treesitter.c`, when a `call_expression` / `CXCursor_CallExpr` node is visited:
1. Identify the containing function (the current `parent_id` in the visitor context — this is the caller).
2. Extract the callee name string from the identifier child of the call expression.
3. Use `ir_find_entity_by_name(ir, callee_name, IR_INVALID_ID)` to find the callee entity.
4. Resolve to canonical definition via `resolve_definition()`.
5. Call `ir_add_edge(ir, caller_id, callee_def_id, IR_EDGE_CALL, call_range)`.

### Step 4: Integration test for Call Graph
Write `tests/test_call_graph.c`:
- Ingest a fixture with a known call: e.g. `main()` calls `add_numbers()`.
- Assert that after ingestion an `IR_EDGE_CALL` edge exists from `main`'s `EntityID` to `add_numbers`'s definition `EntityID`.

---

## Week 3 — What to Begin

Week 2 gives us an IR that is a **graph** (entities = nodes, edges = directed relationships). Week 3 is about using that graph for meaningful analysis.

### Week 3 Goal: Control Flow Graph (CFG) & Basic Block Decomposition

Right now, all statements inside a function body are in the LCRS tree as a flat sequence of children. The IR does not know which statements can follow which — it has no notion of branches or loops.

A CFG adds this:
- Splits a function's statements into **basic blocks** (maximal sequences of statements with no branches in or out).
- Adds edges between blocks: `SEQUENTIAL`, `CONDITIONAL_TRUE`, `CONDITIONAL_FALSE`, `LOOP_BACK`.
- With a CFG, you can answer questions like: "Is this return statement reachable?" or "Does this function always return a value?"

Tasks for Week 3:
1. Add `IR_EDGE_CFG_SEQUENTIAL`, `IR_EDGE_CFG_TRUE`, `IR_EDGE_CFG_FALSE`, `IR_EDGE_CFG_BACK` to `IREdgeKind`.
2. Write a CFG builder pass in `src/analysis/cfg.c` that walks the LCRS tree of a function and constructs basic blocks.
3. Add a `IR_TYPE_BASIC_BLOCK` entity type to `ir_types.h`.
4. Write `tests/test_cfg.c` on `control_flow.c` fixture.

---

## What to Read Before Starting Week 3

These are short, targeted reads — not full papers:

### 1. Basic Blocks & Control Flow (must-know foundation)
- **What:** The concept of basic blocks, predecessors/successors, and how `if`, `while`, `for`, `switch` create branch edges.
- **Where:** Read the Wikipedia page on [Basic Block](https://en.wikipedia.org/wiki/Basic_block) — it is concise and correct.
- **Then:** Read the Wikipedia page on [Control Flow Graph](https://en.wikipedia.org/wiki/Control_flow_graph). Focus on the section on how `if-else` and loops map to edges.
- **Why:** The CFG builder pass you will write in Week 3 is a direct translation of exactly this.

### 2. The CPG Paper — Only the Parts That Matter
The Fabian Yamaguchi *Code Property Graph* paper is dense. You do not need to read all of it. Focus only on:
- **Section III-A (AST):** You have already built this.
- **Section III-B (CFG):** One page. Shows exactly how `if`, `while`, and `return` nodes create CFG edges. This is your Week 3 blueprint.
- **Skip Section III-C (PDG/DDG):** That is Week 4.
- **Paper link:** "Modeling and Discovering Vulnerabilities with Code Property Graphs" — Yamaguchi et al., IEEE S&P 2014. Search it on Google Scholar or the IEEE Xplore digital library.

### 3. Clang CFG (optional, for reference when you implement)
- Clang has its own CFG builder. It is worth skimming to see the data structures they use.
- **Link:** [Clang CFG documentation](https://clang.llvm.org/doxygen/classclang_1_1CFG.html)
- **Why useful:** When you use `FRONTEND_CLANG`, you can optionally query Clang's own CFG for a function and use it to seed your IR edges rather than building a CFG from scratch from the AST.

---

## File Map (Current State)

```
include/
  ir_types.h          ← Entity type enum (IRType)
  ir_entity.h         ← IREntity struct, SourceRange, ExtensionSet
  ir.h                ← IR container public API
  ir_edge.h           ← IREdge struct & IREdgeKind enum  ← CURRENT FOCUS
  ir_ingestion.h      ← ir_ingest_directory()
  ir_reconcile.h      ← ir_reconcile_symbols()
  frontend.h          ← parse_c_clang(), parse_c_treesitter_file()
  type_node.h         ← TypeNode, TypeTable (type deduplication)

src/ir/
  ir.c                ← Concrete struct IR, LCRS wiring, file/entity API
  ir_entity.c         ← ir_entity_init, ExtensionSet ops
  ir_reconcile.c      ← Declaration → Definition matching
  type_node.c         ← Hash-consing type table

src/analysis/
  frontend_clang.c    ← libclang AST visitor
  frontend_treesitter.c ← tree-sitter CST visitor
  ingestion.c         ← Recursive directory scanner

tests/
  test_ir.c                        ← Core IR + reconciliation unit tests
  test_type_node.c                 ← Type deduplication unit tests
  test_clang_extraction.c          ← Clang frontend on golden fixtures
  test_treesitter_extraction.c     ← Tree-sitter frontend on golden fixtures
  test_ingestion_reconciliation.c  ← Multi-file ingest + reconcile integration test
  fixtures/
    basic.c / structures.c / control_flow.c   ← Golden single-file fixtures
    multifile/include/math_utils.h            ← Multi-file fixture: declarations
    multifile/src/math_utils.c                ← Multi-file fixture: definitions
```

---

## Staged Release Plan (v1 → v2 → v3)

### v1: Core Code Property Graph (CPG) & Exportable Representation
*Goal: End-to-end C codebase → unified IR + relationships + exportable graph.*
- [x] Core IR container, LCRS tree, File Registry, `ExtensionSet` (`ir.c`, `ir_entity.c`)
- [x] Clang & Tree-sitter frontends (`frontend_clang.c`, `frontend_treesitter.c`)
- [x] Type deduplication (`type_node.c`)
- [x] Multi-file directory ingestion & symbol reconciliation (`ingestion.c`, `ir_reconcile.c`)
- [ ] Fix `IREdge` initialization/memory bugs and emit cross-file Call Graph (`IR_EDGE_CALL`)
- [ ] Intraprocedural **CFG** (basic block decomposition + branch/loop edges per `IR_TYPE_FUNCTION_DEF`)
- [ ] **Basic DFG** (intraprocedural local variable def-use chains via `IR_EDGE_DATA_DEPENDENCY`, without aliasing)
- [ ] **Basic PDG** (CFG + DFG overlay + structured control dependence)
- [ ] Graph exporter (JSON / Graphviz `.dot`) + CLI runner (`ingest → reconcile → call graph → CFG/DFG/PDG → export`)

### v2: Compiler-Grade Static Analysis & IR Lowering
*Goal: Sound intraprocedural & interprocedural static analysis.*
- [ ] **Dominator & Post-Dominator Trees** (exact control dependence for unstructured flow + natural loop detection)
- [ ] **SSA Construction** (dominance frontiers + $\phi$-node insertion)
- [ ] **Iterative Data-Flow Analysis Framework** (reaching definitions, live variables, uninitialized use & null-deref checks)
- [ ] **Advanced Control & Interprocedural Analysis** (ICFG call-site-to-entry edges, `goto`/unstructured control flow, basic points-to/alias analysis)

### v3: Path-Sensitive Verification, Machine CFG & AI Integration
*Goal: Formal path feasibility filtering, binary/runtime level, and ML-assisted review.*
- [ ] **Path-Sensitive Analysis & SMT Verification (Z3)** (use `CFGEdge.condition_id` to prove path reachability & cut false positives)
- [ ] **Machine-Level CFG (`ABSTRACTION_MACHINE`)** (assembly/binary blocks mapped back to `IR` `SourceRange`s + dynamic trace/profiling overlay)
- [ ] **ML / GNN Code Reviewer** (sliced CPGs → defect localization + epistemic reporting `[CONFIRMED]` / `[INFERRED]` / `[SUSPECTED]`)

