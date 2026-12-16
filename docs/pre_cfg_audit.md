# Pre-CFG Repository Audit: Open Issues & Graph Readiness Checklist

**Date:** 2026-12-12  
**Scope:** Full technical review of Core IR, Clang/Tree-sitter Frontends, TypeTable, Translation Unit Tracking, Symbol Reconciliation, Call Resolution, and Build/Test Infrastructure prior to starting **CFG**, **DFG**, and **PDG** construction.

---

## 1. Executive Summary: What Must Be Addressed Before CFG / DFG / PDG

The repository now has a solid ID-based IR container, per-IR `TypeTable` with canonical typedef/function unwrapping, `TUTable` (`libtu.a`), semantic linkage/storage enrichment, configurable directory ingestion with automatic cross-file symbol reconciliation, and `IR_EDGE_CALL` call-graph edge generation.

> **Status Update (Phase 1 & Phase 2 Complete):**
> - **Phase 1 (Core IR Schema)** and **Phase 2 (Frontend Control-Flow, Jump, Clause Role & Statement Expression Extraction)** are **COMPLETE**. All 5 frontend/IR structural blockers in **Section 2** below (plus the `control_flow.c` / `jumps_and_loops.c` test wiring in §4.3.1 and duplicate `free()` cleanup in §4.1.4) have been resolved across both Clang and Tree-sitter frontends.
> - **Phase 3 (Independent `CFG` Subsystem — Section 3.1)** remains intentionally deferred pending final CFG design review.

---

## 2. Critical Blockers Before Starting CFG Construction (Resolved in Phase 1 & Phase 2)

All items in §2.1–§2.5 have been resolved:
- `IR_TYPE_LOOP_STMT` was replaced by `IR_TYPE_FOR_STMT`, `IR_TYPE_WHILE_STMT`, and `IR_TYPE_DO_WHILE_STMT` in `include/ir_types.h`.
- `IRChildRole` (`IR_ROLE_INVALID = 0`, `IR_ROLE_NONE`, `IR_ROLE_INIT`, `IR_ROLE_CONDITION`, `IR_ROLE_UPDATE`, `IR_ROLE_BODY`, `IR_ROLE_THEN`, `IR_ROLE_ELSE`, `IR_ROLE_CASE_VALUE`, `IR_ROLE_RETURN_VALUE`, `IR_ROLE_UNKNOWN`) was added to `include/ir_base.h` and `IREntity.role` (defaulting to `IR_ROLE_UNKNOWN` on `ir_entity_init()` and enriched via `ir_set_entity_role()`).
- Both `frontend_clang.c` and `frontend_treesitter.c` now extract nested `COMPOUND_STMT`, `FOR_STMT` (with `;` token slot disambiguation for omitted clauses), `WHILE_STMT`, `DO_WHILE_STMT`, `IF_STMT`, `SWITCH_STMT`, `CASE_STMT`, `DEFAULT_STMT`, `RETURN_STMT`, `BREAK_STMT`, `CONTINUE_STMT`, `GOTO_STMT`, `LABEL_STMT`, and statement/clause root expressions (`ASSIGNMENT_EXPR`, `BINARY_EXPR`, `UNARY_EXPR`, `REFERENCE_EXPR`, `LITERAL`, `MEMBER_EXPR`, `INDEX_EXPR`, `CAST_EXPR`) with full `IRChildRole` parity.

*(Original pre-Phase-1/2 findings preserved below for historical context.)*

### 2.1 Missing Control-Flow Terminators & Jump Statements (`HIGH — Blocks CFG`)
- **Where:** `src/analysis/frontend_clang.c` (`clang_ast_visitor`), `src/analysis/frontend_treesitter.c` (`ts_walk_cst`).
- **Issue:** Neither frontend emits `IR_TYPE_RETURN_STMT`, `IR_TYPE_BREAK_STMT`, `IR_TYPE_CONTINUE_STMT`, `IR_TYPE_GOTO_STMT`, or `IR_TYPE_LABEL_STMT`.
- **Impact on CFG:**
  - Early `return` inside an `if` branch cannot terminate a basic block or mark subsequent statements unreachable.
  - `break` and `continue` (e.g., line 10 of `tests/fixtures/control_flow.c`) are invisible in the IR, so loop exit and loop latch edges cannot be wired.
  - Unstructured `goto label;` jumps common in C systems error-cleanup paths (`goto err_free;`) cannot be resolved.
- **Required Fix:** Extract all five statement types in both frontends (`LABEL_STMT` and `GOTO_STMT` storing the target label identifier in `entity->name`).

### 2.2 `if` / `else` Branch Role Ambiguity in LCRS (`HIGH — Blocks CFG`)
- **Where:** `frontend_clang.c` (`CXCursor_IfStmt`), `frontend_treesitter.c` (`if_statement`).
- **Issue:** Neither `IR_TYPE_COMPOUND_STMT` nor branch-role metadata is emitted. Every child entity extracted from an `if` statement's **condition**, **`then` branch**, and **`else` branch** becomes a flat direct LCRS child of `IR_TYPE_IF_STMT`.
- **Impact on CFG:** Given an `IR_TYPE_IF_STMT` with child entities (such as a function call in the condition, a statement in `then`, or an `else if` / `else` block), an IR-based CFG builder **cannot tell which child belongs to the condition vs. `EDGE_TRUE` vs. `EDGE_FALSE`**.
- **Required Fix:** Either emit explicit child wrapper entities (`IR_TYPE_COMPOUND_STMT` or condition/consequence/alternative slots) or attach lightweight branch-role metadata (e.g., via `ExtensionSet` or dedicated statement child conventions) so condition, true-branch, and false-branch subtrees are unambiguous in both frontends.

### 2.3 Loop Kind (`for` vs. `while` vs. `do-while`) & Clause Separation (`HIGH — Blocks CFG`)
- **Where:** `frontend_clang.c` (`CXCursor_ForStmt` / `WhileStmt` / `DoStmt`), `frontend_treesitter.c` (`for_statement` / `while_statement` / `do_statement`).
- **Issue:** All three C loop constructs are collapsed into `IR_TYPE_LOOP_STMT` (`name = NULL`), and `for (init; cond; step) body` flattens `init`, `cond`, `step`, and `body` under the same parent.
- **Impact on CFG:**
  - `do { ... } while (cond);` executes its body **before** testing `cond` (1+ iterations), whereas `while (cond) { ... }` tests `cond` **before** the body (0+ iterations).
  - In `for (init; cond; step) body`, `init` runs **once** before the loop header, while `continue` jumps to `step` (not `cond`). Flattening them misplaces `init` inside the loop or loses the `step` latch block.
- **Required Fix:** Distinguish loop kinds (either distinct `IRType`s `IR_TYPE_FOR_STMT` / `IR_TYPE_WHILE_STMT` / `IR_TYPE_DO_WHILE_STMT`, or loop-kind + clause metadata) and separate `init`, `condition`, `update`, and `body`.

### 2.4 Incomplete `switch` / `case` / `default` Extraction & Frontend Parity Gap (`MEDIUM-HIGH — Blocks Switch CFG`)
- **Where:** `frontend_clang.c:553` vs. `frontend_treesitter.c`.
- **Issue:**
  - `frontend_clang.c` emits `IR_TYPE_SWITCH_STMT` but ignores `CXCursor_CaseStmt` and `CXCursor_DefaultStmt`.
  - `frontend_treesitter.c` does **not** emit `IR_TYPE_SWITCH_STMT`, `IR_TYPE_CASE_STMT`, or `IR_TYPE_DEFAULT_STMT` at all (parity discrepancy between frontends).
- **Impact on CFG:** Switch dispatch (`EDGE_SWITCH_CASE`, `EDGE_SWITCH_DEFAULT`) and C case fallthrough cannot be constructed.

### 2.5 Missing Straight-Line Expression Statements & Short-Circuit Operators (`MEDIUM — Affects Basic-Block Payloads & Later DFG`)
- **Where:** Both frontends.
- **Issue:** Pure assignments and expressions without variable declarations or calls (e.g., `total += current;` in `control_flow.c`, `global_count = 0;` in `basic.c`) currently emit **zero entities** in `IR`. Additionally, short-circuit operators (`&&`, `||`, `?:`) are not extracted.
- **Impact on CFG & DFG:**
  - Basic blocks containing only assignments/increments appear empty in `IR`.
  - Later DFG def-use chains (`IR_EDGE_DATA_DEPENDENCY`) require `IR_TYPE_ASSIGNMENT_EXPR` and `IR_TYPE_REFERENCE_EXPR` (or statement-level def/use extraction).
  - Path-sensitive checks (e.g., `if (p != NULL && p->x > 0)`) require short-circuit branch awareness.

---

## 3. Architectural Decisions to Settle Before Implementing CFG

### 3.1 Independent CFG Subsystem vs. Embedding Basic Blocks in Core IR
There is currently a design conflict between two files in the repository:
1. **`docs/NOTES.md` (lines 124–127)**: Proposes adding `IR_TYPE_BASIC_BLOCK` into `IRType` and `IR_EDGE_CFG_*` into `IREntity.relations` (mutating Core IR).
2. **`experiments/cfg_proto/cfg.h`**: Models `CFG` as a **separate graph structure** per function (`BasicBlock`, `CFGEdge`, `entry_block`, `exit_blocks`).

- **Recommendation:** Follow the exact architectural pattern established for `TUTable` and `Reconciliation` — keep **`CFG` as an independent subsystem** (`include/cfg/cfg.h`, `src/cfg/cfg.c`) referencing Core IR entities by `EntityID` without inserting synthetic `IR_TYPE_BASIC_BLOCK` nodes into Core IR's AST containment tree.
- **Bugs to fix in `experiments/cfg_proto/cfg.h` before promoting it to `include/cfg/`:**
  1. Replace `char** instructions` on `BasicBlock` with `EntityID* statements` (`size_t statement_count`, `size_t statement_capacity`).
  2. Replace raw `CFGEdge* incoming_edges` / `CFGEdge* outgoing_edges` pointers on `BasicBlock` with **`CFGEdgeID*` arrays** — raw pointers into `CFG.edges` will become **dangling pointers** whenever `CFG.edges` grows via `realloc`!
  3. Fix typo `EDGE_SWTICH_DEFAULT` -> `EDGE_SWITCH_DEFAULT`, uncomment `EntityID function_id` and `EntityID condition_id`, and enforce the project convention that **`0` is invalid** (`EDGE_INVALID = 0`, `BB_INVALID_ID = 0`, `CFG_INVALID_ID = 0`).

### 3.2 Reconciliation Subsystem Consolidation (`src/ir/ir_reconcile.c` vs. `src/reconciliation/`)
- Currently:
  - `src/ir/ir_reconcile.c` (`ir_reconcile_symbols_ex` + `ir_resolve_calls`) is the active, tested implementation used by `ingestion.c`, writing `IREntity.definition_id` and `IR_EDGE_CALL` edges.
  - `include/reconciliation/` (`reconcile_base.h`, `registry.h`, `candidate.h`, `reconcile_helpers.h`) and `src/reconciliation/registry.c` hold the standalone `SymbolRegistry` (`EntityID -> SymbolID`), which is unit-tested in `test_translation_unit.c` but not yet wired into an end-to-end `SymbolReconciler` facade.
- **Open items in `include/reconciliation/`:**
  1. `include/reconciliation/reconcile_helpers.h` lacks `#ifndef RECONCILE_HELPERS_H` include guards, pulls in unused `<stdio.h>`, and declares `is_eligible_entity()` with no `.c` implementation.
  2. `include/reconciliation/registry.h` has three signature quirks:
     - Typo in `symbol_regsitry_destroy()` (`regsitry` -> `registry`).
     - `symbol_registry_add_entity(const SymbolRegistry* registry, ...)` takes `const SymbolRegistry*` even though it mutates `registry`.
     - `symbol_registry_lookup_entity(const SymbolRegistry* registry, EntityID entity_id, SymbolID symbol_id)` takes `SymbolID` by value (membership check) rather than `SymbolID* out_symbol_id` (symbol lookup by entity).
  3. `SymbolLinkage` in `reconcile_base.h` duplicates `IRLinkage` in `ir_base.h`.

### 3.3 Header-Driven vs. `.c`-TU-Driven Parsing for Macro-Divergent Headers
- Currently `ingestion.c` parses `.h` files standalone first, then `.c` files (`frontend_clang.c` skips `#include`d cursors via `!clang_Location_isFromMainFile`).
- While this works cleanly for self-contained headers, real C projects often have:
  - Non-self-contained headers that rely on types/macros `#include`d earlier in the `.c` file.
  - Shared headers compiled under different `-D` flags in different `.c` TUs.
- **Future Improvement:** Let Clang parse `.c` translation units with `!clang_Location_isInSystemHeader(loc)`, registering canonical vs. macro-divergent header entities into `IR` and recording multi-TU memberships in `TUTable` (as designed in `docs/reconciliation/translation_unit.md`).

---

## 4. Core IR, TypeTable, and Build/Test Issues Found

### 4.1 Core IR & Header Hygiene
1. **Empty header `include/ir_edge.h`**: Currently a 1-byte empty file because `IREdge` and `IREdgeKind` live in `include/ir_base.h`. Either remove `include/ir_edge.h` or move edge helper declarations there and re-export from `ir.h`.
2. **Misleading `SymbolID` typedef in `include/type_node.h:9`**:
   - `type_node.h` defines `typedef uint64_t SymbolID;`, and `TypeNode` uses `SymbolID symbol_id` for `TYPE_RECORD` and `TYPE_TYPEDEF`.
   - In practice, both frontends pass **`EntityID`** (from `ir_base.h`) into `type_table_intern_record()` and `type_table_intern_typedef()`, NOT a reconciliation `SymbolID` from `SymbolRegistry`. Using `EntityID` (or `uint64_t entity_id`) in `TypeNode` avoids confusion with `reconcile_base.h`'s `SymbolID`.
3. **Legacy enum `0`-sentinel inconsistency**:
   - Newer enums (`IREdgeKind`, `IRLinkage`, `IRStorageClass`, `IRStorageDuration`, `SymbolScopeKind`, `ReconcileStatus`) reserve `0` as `*_INVALID`.
   - Older Week-1 enums (`IRStatus` where `IR_STATUS_VALID = 0`, `IRProvenance` where `IR_PROV_UNKNOWN = 0`, `TypeKind` where `TYPE_BUILTIN = 0`, `BuiltinKind` where `BUILTIN_VOID = 0`, `FrontendKind` where `FRONTEND_CLANG = 0`) still assign valid states to `0`.
4. **Minor `src/ir/ir.c` cleanups**:
   - `ir_remove_entity()` (`src/ir/ir.c:356–365`) frees and resets `entity->relations.data` inside an `if (entity->relations.data != NULL)` block and then immediately repeats the same 4 lines outside the `if` (harmless `free(NULL)`, but dead duplicate code).
   - `ir_add_entity()` (`src/ir/ir.c:296`) does `const char* owned_name = (name != NULL) ? strdup(name) : NULL;` without checking if `strdup(name)` failed on OOM (silently turning a named entity into an anonymous `NULL`-named entity on allocation failure).

### 4.2 TypeTable & Call-Graph Completeness Gaps (See Also `docs/type_integration_gaps.md`)
1. **Variadic & unprototyped functions**: `TYPE_FUNCTION` does not yet store `bool is_variadic` or `bool has_prototype`, so `int printf(const char*, ...)` and `int printf(const char*)` intern to the same `TypeID`.
2. **Additional C qualifiers & storage combinations**: `volatile`, `restrict`, and `_Atomic` are not interned in `TypeTable`; `IRStorageClass` is a single enum rather than a bitmask (so C11 `static _Thread_local` cannot record both specifiers in `storage_class`, though `storage_duration = IR_DURATION_THREAD` + `storage_class = IR_STORAGE_STATIC` captures most of it in Clang).
3. **$O(N)$ linear interning scans in `type_node.c` and $O(E^2)$ scans in `ir_reconcile.c`**: Fine for small/medium modules in V1, but large repositories (10k+ entities) will benefit from open-addressed hash tables over `(name)` and `TypeNode` keys.
4. **Indirect call resolution**: Calls through function pointers (`cb(x)`, `ops->run()`) are currently preserved as `IR_TYPE_CALL_EXPR` entities with `definition_id == IR_INVALID_ID` and no `IR_EDGE_CALL` edge (safe against false positives, requires v2 alias/points-to analysis for indirect call edges).

### 4.3 Test Suite & Build System Gaps
1. **`tests/fixtures/control_flow.c` and `*.expected.json` are never executed by `make test_all`**:
   - `Makefile` runs `test_clang_extraction` and `test_treesitter_extraction` on `basic.c` and `structures.c`, **skipping `control_flow.c`**, and none of `basic.expected.json`, `structures.expected.json`, or `control_flow.expected.json` are asserted against in tests.
2. **macOS `tree-sitter` detection in `Makefile`**:
   - On Darwin (`Makefile:11–18`), `LLVM_PREFIX` is auto-detected via Homebrew, while `TS_CFLAGS` is empty and `TS_LDFLAGS` lacks `-L$(HOMEBREW_PREFIX)/lib`, requiring `tree-sitter` tests to run inside the Alpine Lima VM unless `TS_CFLAGS` / `TS_LDFLAGS` are overridden.

---

## 5. Recommended Pre-CFG Action Order

1. **Decide CFG boundary (§3.1)**: Confirm `CFG` lives in `include/cfg/cfg.h` + `src/cfg/cfg.c` using `EntityID` slices and `CFGEdgeID` indices (fixing `experiments/cfg_proto/cfg.h`).
2. **Complete statement extraction in both frontends (§2.1–§2.5)**:
   - Add `RETURN_STMT`, `BREAK_STMT`, `CONTINUE_STMT`, `GOTO_STMT`, `LABEL_STMT`.
   - Disambiguate `if` (`cond` / `then` / `else`), loops (`for` vs `while` vs `do-while` + clauses), and `switch` (`CASE_STMT` / `DEFAULT_STMT`) across both Clang and Tree-sitter.
   - Extract `EXPR_STMT` / `ASSIGNMENT_EXPR` so straight-line basic blocks have non-empty statement lists.
3. **Wire `control_flow.c` into `test_clang` and `test_treesitter` (§4.3)** as the golden baseline before writing `src/cfg/cfg.c`.
