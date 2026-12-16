# Architectural Impact & Modification Trail (TypeTable, Reconciliation & Call Resolution)

This document provides an explicit architectural impact summary and file-by-file audit trail for the TypeTable, Cross-File Reconciliation, and Call-Site Resolution integration. Use this trail to inspect exact behavioral changes, invariants, and rollback boundaries if a regression arises.

---

## 1. Architectural Impact Overview

### Pipeline Before vs. After

- **Before**:
  1. `ir_ingest_directory()` walked directories recursively in arbitrary `readdir()` order and parsed each `.c`/`.h` file immediately.
  2. Frontends populated structural `IREntity` trees and single-file `TypeID`s, leaving `linkage`, `storage_class`, and `storage_duration` as `*_UNKNOWN`, and ignoring call expressions (`CXCursor_CallExpr` / `call_expression`).
  3. Callers had to invoke `ir_reconcile_symbols(ir)` manually; reconciliation matched function names globally without checking `static` (`IR_LINKAGE_INTERNAL`) boundaries, `TypeID` canonical equivalence, or multiple definitions.
  4. No `IR_EDGE_CALL` edges were produced by ingestion.

- **After**:
  1. **Stage 1 — Deterministic File Collection (`ingestion.c`)**: Collects all `.h` and `.c` files across the directory tree before parsing, sorting **all `.h` headers first**, then **`.c` sources** (lexicographically within each group).
  2. **Stage 2 — Extraction, Type Interning, Semantic Enrichment & TU Tracking (`frontend_clang.c`, `frontend_treesitter.c`, `ingestion.c`)**:
     - Registers `.c` compilation units in `TUTable` (using caller-provided `config->tu_table` or an internal `TUTable` scoped to ingestion) and records `(TranslationUnitID, EntityID)` memberships.
     - Interns types into `IR`'s `TypeTable` (now including canonicalized `TYPE_FUNCTION` signatures, cross-file anonymous/named typedef & record matching, and Tree-sitter inline `union` typedefs).
     - Enriches `IREntity.linkage`, `storage_class`, and `storage_duration` with established facts (leaving uncertain attributes as `*_UNKNOWN`).
     - Extracts every call site as an `IR_TYPE_CALL_EXPR` entity under its lexical LCRS parent with exact `SourceRange` and direct callee `name` (`NULL` for indirect member/pointer calls).
  3. **Stage 3 — Unified Linkage- & TU-Aware Reconciliation (`ir_reconcile.c`)**:
     - Runs **once at the top level** after all files are parsed (when `config->auto_reconcile == true`, the default).
     - `ir_reconcile_symbols(ir)` is preserved as a thin wrapper around `ir_reconcile_symbols_ex(ir, NULL, NULL)` — no duplicate reconciliation system exists.
     - Enforces `IR_LINKAGE_INTERNAL` (`static`) isolation to the same TU/`FileID`, `IR_LINKAGE_EXTERNAL` cross-file matching with canonical `TypeID` compatibility and multi-definition ambiguity rejection, and `extern` global variable reconciliation.
  4. **Stage 4 — Post-Reconciliation Call-Site Resolution (`ir_reconcile.c`)**:
     - Runs **once after reconciliation** (when `config->auto_resolve_calls == true`, the default).
     - `ir_resolve_calls(ir, tu_table)` resolves non-shadowed direct `IR_TYPE_CALL_EXPR` entities to target `IR_TYPE_FUNCTION_DEF` entities (preferring same-TU definitions/declarations so `static` functions bind locally, then unique external definitions across TUs).
     - Sets `call_expr->definition_id = callee_def_id` and emits per-occurrence `IR_EDGE_CALL` edges (`caller_fn -> callee_def`) preserving each call site's `SourceRange`.
     - Unresolved external or indirect calls remain as `IR_TYPE_CALL_EXPR` entities with `definition_id == IR_INVALID_ID` — **zero synthetic definitions and zero bogus call edges**.

### Preserved Architectural Boundaries

- **Core IR (`include/ir.h`, `include/ir_entity.h`, `include/ir_base.h`, `include/type_node.h`)**: Unchanged public data layout; zero dependency on `TUTable` or `SymbolRegistry`; all relationships remain integer ID-based (`EntityID`, `FileID`, `TypeID`, `EdgeID`).
- **LCRS Containment**: Preserved for V1 lexical scope derivation (`TRANSLATION_UNIT -> FUNCTION_DEF -> LOOP_STMT / IF_STMT -> VARIABLE / CALL_EXPR`).
- **Out-of-Scope Subsystems**: DFG, PDG, and graphics subsystems are untouched.

---

## 2. File-by-File Modification Trail

| File | Change Type | Exact Modifications & Purpose | Diagnostic / Rollback Notes |
| :--- | :--- | :--- | :--- |
| `docs/decisions/ADR-001-types-reconciliation-call-resolution.md` | Added | Records architectural decision, invariants, and rejected alternatives. | Documentation only. |
| `docs/decisions/README.md` | Modified | Indexes `ADR-001`. | Documentation only. |
| `src/ir/type_node.c` | Modified | Updates `type_table_intern_function()` to compute `canonical_id` from canonicalized return and parameter `TypeID`s (storing recursive result before indexing `table->nodes[id]` to avoid `realloc` aliasing). | If function canonical comparison misbehaves, inspect `type_table_intern_function()` in `src/ir/type_node.c`. |
| `src/analysis/frontend_clang.c` | Modified | (1) Cross-file `(file_path, start_byte)` matching in `clang_find_type_entity()` so anonymous & named header records/typedefs bind cleanly across files; (2) `clang_enrich_entity_semantics()` populating `linkage`, `storage_class`, `storage_duration`; (3) `CXCursor_CallExpr` extraction emitting `IR_TYPE_CALL_EXPR` with direct vs. indirect callee detection and return `TypeID`. | To isolate call extraction vs. linkage enrichment issues, check `CXCursor_CallExpr` case and `clang_enrich_entity_semantics()`. |
| `src/analysis/frontend_treesitter.c` | Modified | (1) Adds inline `union_specifier` extraction inside `type_definition`; (2) extracts `storage_class_specifier`s and same-file prior-`static` inheritance to populate `linkage`, `storage_class`, `storage_duration`; (3) recurses into `init_declarator` `"value"` expressions so calls in variable initializers (`int x = f();`) are visited; (4) extracts `call_expression` as `IR_TYPE_CALL_EXPR` (direct identifier vs. indirect `NULL` name) and recurses into arguments. | Check `ts_enrich_declaration_semantics()` and `call_expression` branch in `ts_walk_cst()`. |
| `include/ir_reconcile.h` | Modified | Adds `IRReconcileConfig`, `ir_reconcile_default_config()`, `ir_reconcile_symbols_ex()`, and `ir_resolve_calls()`, keeping `ir_reconcile_symbols(IR*)` intact. | Backward-compatible header extension; requires `translation/translation_unit.h`. |
| `src/ir/ir_reconcile.c` | Modified | Replaces naive name-only loop with TU- & linkage-aware `ir_reconcile_symbols_ex()` (with `ir_reconcile_symbols()` delegating to it) plus post-reconciliation `ir_resolve_calls()`. | Toggle `IRReconcileConfig.strict_linkage` or `enforce_type_match` to isolate strictness behavior. |
| `include/ir_ingestion.h` | Modified | Adds `IRIngestionConfig`, `ir_ingestion_default_config()`, and `ir_ingest_directory_ex()`, keeping `ir_ingest_directory()` signature intact. | Pass `cfg.auto_reconcile = false` / `cfg.auto_resolve_calls = false` to disable automatic stages. |
| `src/analysis/ingestion.c` | Modified | Separates recursive file discovery + `.h`-before-`.c` sorting from top-level parsing, `TUTable` population, automatic reconciliation, and automatic call resolution. | Check `collect_project_files()` ordering and `ir_ingest_directory_ex()` stage flags. |
| `Makefile` | Modified | Links `-ltu` alongside `-lir` for targets invoking reconciliation/ingestion (`test_ir`, `test_ingestion`). | Build wiring only. |
| `tests/test_type_node.c` | Modified | Adds `TYPE_FUNCTION` typedef-unwrapping canonicalization assertions. | Test-only. |
| `tests/test_clang_extraction.c` | Modified | Adds linkage/storage assertions, union typedef assertions, and single-file call-expression extraction assertions. | Test-only. |
| `tests/test_treesitter_extraction.c` | Modified | Mirrors Clang type, union typedef, linkage/storage, and call-expression assertions. | Test-only. |
| `tests/test_ingestion_reconciliation.c` & `tests/fixtures/multifile_calls/` | Modified / Added | Preserves manual disabled-reconciliation assertions, verifies automatic ingestion reconciliation, cross-file typedef/function matching, `static` function isolation, nested & repeated `IR_EDGE_CALL` edges, and unresolved external/indirect calls. | Test-only. |

---

## 3. Verification Status

- **`make clean test`** (`libir.a`, `libtu.a`, `test_ir`, `test_type_node`, `test_translation_unit`): Compiled under `-Wall -Wextra -Wpedantic -std=c11` with zero warnings and passed all assertions (including `TYPE_FUNCTION` canonicalization, `IRLinkage` TU isolation, and `ir_resolve_calls` call-edge generation).
- **`make test_clang`** (`frontend_clang.c` + `test_clang_extraction.c` against `basic.c`, `structures.c`, and `multifile_calls/`): Compiled with zero warnings and passed all type, union typedef, linkage/storage, and `IR_TYPE_CALL_EXPR` extraction assertions.
- **Multi-file Clang ingestion & call-graph suite** (`ingestion.c` + `test_ingestion_reconciliation.c` against `multifile/` and `multifile_calls/`): Passed automatic and manual/disabled reconciliation, cross-file typedef/union identity, `static` function isolation (`worker.c::helper` vs. `main.c::helper`), multi-occurrence `IR_EDGE_CALL` source ranges, and unresolved external/indirect call preservation.
- **Tree-sitter C11 strict syntax & warning check** (`frontend_treesitter.c`, `test_treesitter_extraction.c`, `test_ingestion_reconciliation.c`): Verified zero errors and zero warnings under `-Wall -Wextra -Wpedantic -std=c11`; full `make test_all` target ready for the Alpine Lima environment where `libtree-sitter` and `libtree-sitter-c` are installed.

---

## 4. Phase 1 & Phase 2 Trail: Pre-CFG Structural Roles & Control-Flow Extraction

### Architectural Impact
- **Core IR Schema (Phase 1)**:
  - Replaced ambiguous `IR_TYPE_LOOP_STMT` with distinct `IR_TYPE_FOR_STMT`, `IR_TYPE_WHILE_STMT`, and `IR_TYPE_DO_WHILE_STMT`.
  - Added `IRChildRole` (`include/ir_base.h`) obeying the repository's enum semantics (`0 = IR_ROLE_INVALID`, `IR_ROLE_NONE = 1` for known absence of a clause role, `IR_ROLE_UNKNOWN` for unestablished role).
  - Kept Core IR entity creation (`ir_entity_init` / `ir_add_entity`) strictly separate from frontend enrichment (`ir_entity_set_role` / `ir_set_entity_role`).
  - Core IR remains completely independent of any `BasicBlock` or `CFG` representation (preserving the 2-layer separation for Phase 3).
- **Frontend Control-Flow, Jump & Expression Parity (Phase 2)**:
  - Both `frontend_clang.c` and `frontend_treesitter.c` unwrap only a function definition's outermost `{ ... }` body (preserving direct LCRS children of `IR_TYPE_FUNCTION_DEF` for top-level local variables/statements) while emitting `IR_TYPE_COMPOUND_STMT` for all nested `{ ... }` lexical blocks.
  - Both frontends extract `FOR_STMT`, `WHILE_STMT`, `DO_WHILE_STMT`, `IF_STMT`, `SWITCH_STMT`, `CASE_STMT`, `DEFAULT_STMT`, `RETURN_STMT`, `BREAK_STMT`, `CONTINUE_STMT`, `GOTO_STMT`, and `LABEL_STMT`, plus statement/clause root expressions (`ASSIGNMENT_EXPR`, `BINARY_EXPR`, `UNARY_EXPR`, `REFERENCE_EXPR`, `LITERAL`, `MEMBER_EXPR`, `INDEX_EXPR`, `CAST_EXPR`), recursively scanning inside expressions so nested `IR_TYPE_CALL_EXPR` nodes continue to bind under their enclosing statement/expression parent.
  - Direct clause children of structured statements are tagged with exact `IRChildRole`s (`INIT`, `CONDITION`, `UPDATE`, `BODY`, `THEN`, `ELSE`, `CASE_VALUE`, `RETURN_VALUE`), while sequential statements inside function bodies or `COMPOUND_STMT` blocks are tagged `IR_ROLE_NONE`.

### File-by-File Trail (Phase 1 & Phase 2)

| File | Change Type | Exact Modifications & Purpose | Diagnostic / Rollback Notes |
| :--- | :--- | :--- | :--- |
| `include/ir_types.h` | Modified | Replaced `IR_TYPE_LOOP_STMT` with `IR_TYPE_FOR_STMT`, `IR_TYPE_WHILE_STMT`, and `IR_TYPE_DO_WHILE_STMT`. | Update any switch over `IRType` to handle all three loop kinds. |
| `include/ir_base.h` | Modified | Added `IRChildRole` enum (`0 = IR_ROLE_INVALID`, `1 = IR_ROLE_NONE`, clause roles, `IR_ROLE_UNKNOWN`). | Enum values follow `0 = INVALID`, `NONE != UNKNOWN`. |
| `include/ir_entity.h` & `src/ir/ir_entity.c` | Modified | Added `IRChildRole role` to `IREntity` (initialized to `IR_ROLE_UNKNOWN` in `ir_entity_init()`) and validated `ir_entity_set_role()` / `ir_entity_get_role()`. | `ir_add_entity()` signature intentionally unchanged. |
| `include/ir.h` & `src/ir/ir.c` | Modified | Added `ir_set_entity_role(IR*, EntityID, IRChildRole)`, invalidated `entity->role = IR_ROLE_INVALID` in `ir_remove_entity()`, and removed duplicate `free(entity->relations.data)` block. | Core IR container enrichment API. |
| `src/analysis/frontend_clang.c` | Modified | Added structured control-flow, jump/label, `COMPOUND_STMT`, statement/clause root expression extraction, `clang_locate_for_semicolons()` for omitted `for (;;)` clauses, `clang_first_token_text()` for literals, `CXCursor_CompoundAssignOperator` support, and `IRChildRole` enrichment. | Inspect `clang_ast_visitor()` and `ClangForClauseVisitorCtx` for `for` header clause slot inference. |
| `src/analysis/frontend_treesitter.c` | Modified | Mirrored Clang control-flow, jump/label, nested `compound_statement`, `switch`/`case`/`default` statement sequence normalization, root expression extraction, and `IRChildRole` assignment. | Inspect `ts_emit_stmt_or_clause()` and `ts_walk_cst()`. |
| `tests/fixtures/jumps_and_loops.c` | Added | Exercises `for` (full & omitted clauses), `while`, `do-while`, `if`/`else if`/`else`, `switch`/`case`/`default`, `break`, `continue`, `goto`, `label`, `return`, and straight-line assignments. | Test fixture only. |
| `tests/test_ir.c` & `tests/test_translation_unit.c` | Modified | Updated loop enum usage and added `IRChildRole` lifecycle/validation unit assertions (`IR_ROLE_UNKNOWN` default, `IR_ROLE_INVALID` rejection, `IR_ROLE_NONE` vs clause roles, removal reset). | Core IR unit tests. |
| `tests/test_clang_extraction.c` & `tests/test_treesitter_extraction.c` | Modified | Added `verify_control_flow_ir()` and `verify_jumps_and_loops_ir()` suites and updated `basic.c` assertions for `reset_counter()`'s extracted `IR_TYPE_ASSIGNMENT_EXPR`. | Frontend parity tests. |
| `Makefile` | Modified | Wired `control_flow.c` and `jumps_and_loops.c` into both `test_clang` and `test_treesitter`. | Build/test target update. |

### Verification Status (Phase 1 & Phase 2)
- **`make clean test test_clang`**: Passed with zero warnings (`test_ir`, `test_type_node`, `test_translation_unit`, and `test_clang_extraction` across `basic.c`, `structures.c`, `control_flow.c`, and `jumps_and_loops.c`).
- **Multi-file Clang ingestion & call-resolution regression suite** (`test_ingestion_reconciliation.c` across `multifile/` and `multifile_calls/`): Passed with zero regressions.
- **Tree-sitter strict C11 syntax & warning check** (`frontend_treesitter.c`, `test_treesitter_extraction.c`): Passed `-Wall -Wextra -Wpedantic -std=c11 -fsyntax-only` with zero warnings.

---

## 5. Phase 3 Trail: Intraprocedural CFG Subsystem (`libcfg.a`)

### Architectural Impact
- **Independent Subsystem (`include/cfg/cfg.h`, `src/cfg/cfg.c`, `build/libcfg.a`)**:
  - Follows `docs/cfg_architecture.md`: one intraprocedural `CFG` per `IR_TYPE_FUNCTION_DEF`, zero Core IR mutation, 1-based `CfgID` / `BasicBlockID` / `CFGEdgeID` (`0 = *_INVALID_ID`), `realloc`-safe `CFGEdgeID*` block adjacency lists, and `EntityID*` basic-block statement slices.
  - Preserves epistemic uncertainty via `CFGAnalysisStatus` (`UNANALYZED`, `COMPLETE`, `PARTIAL`, `UNKNOWN`) and `CFGEdgeCertainty` (`CONFIRMED`, `POSSIBLE`, `UNRESOLVED`, `UNKNOWN`).
  - Uses pending-exit frontier lowering to produce minimal basic blocks without superfluous empty join/bridge blocks across `if`/`else`, `while`, `do-while`, `for` (full & omitted clauses), `switch` (stacked cases, fallthrough, missing `default`), `break`, `continue` (`for` update vs. `while`/`do-while` condition, bypassing `switch`), `return`, and `goto`/`label:`.
  - Computes forward block reachability (`BasicBlock.is_reachable`), DFS cycle back-edge flags (`CFGEdge.is_back_edge`), structural validation (`cfg_validate()`), return-path completeness (`cfg_has_unreturned_exit_path()`), multi-function indexing (`CFGTable`), and DFG predecessor/entity-to-block query helpers (`cfg_find_block_for_entity()`, `cfg_block_get_predecessor()`).

### File-by-File Trail (Phase 3 — V1 CFG)

| File | Change Type | Exact Modifications & Purpose | Diagnostic / Rollback Notes |
| :--- | :--- | :--- | :--- |
| `include/cfg/cfg.h` | Added | Canonical V1 CFG public schema, validation types, DFG integration helpers, and `CFGTable` API. | Promoted from `experiments/cfg_proto/cfg.h`. |
| `experiments/cfg_proto/cfg.h` | Modified | Forwards to `../../include/cfg/cfg.h` so `experiments/dfg_proto/dfg.h` remains compatible without duplication. | Thin forwarding header. |
| `src/cfg/cfg.c` | Added | Implements `cfg_build_function()`, pending-exit lowering, reachability/back-edge DFS, `cfg_validate()`, and `CFGTable`. | Compiled into `build/libcfg.a`. |
| `Makefile` | Modified | Builds `build/libcfg.a`, compiles & runs `tests/test_cfg.c` in `make test`, and links `-lcfg` into `test_clang` and `test_treesitter`. | Build/test target update. |
| `tests/test_cfg.c` | Added | Unit-tests sentinels, sequential blocks, dead code after `return`, conditionals, DFG predecessor queries, `while`/`do-while`/`for`, nested loops, `switch` fallthrough & enclosing-loop `continue`, backward & unresolved `goto`, and `CFGTable`. | Runs in `make test` with zero external library dependencies. |
| `tests/test_clang_extraction.c` & `tests/test_treesitter_extraction.c` | Modified | Added end-to-end `CFG` construction & `cfg_validate()` checks on `control_flow.c` and `jumps_and_loops.c`. | Frontend-to-CFG parity verification. |

### Verification Status (Phase 3 — V1 CFG)
- **`make clean test test_clang`**: Built `libir.a`, `libtu.a`, and `libcfg.a` under `-Wall -Wextra -Wpedantic -std=c11` with zero warnings; passed `test_ir`, `test_type_node`, `test_translation_unit`, `test_cfg`, and `test_clang_extraction` across all 4 fixtures.
- **Tree-sitter & `dfg.h` strict C11 syntax check**: Verified `tests/test_treesitter_extraction.c` and `experiments/dfg_proto/dfg.h` compile cleanly with zero warnings.

---

## 6. Phase 2.5 & Phase 4 Trail: Expression Decomposition, Lexical Reference Resolution & V1 Intraprocedural DFG (`libdfg.a`)

### Architectural Impact
- **Core IR Expression & Reference Enrichment (Phase 2.5)**:
  - Added `IR_TYPE_CONDITIONAL_EXPR` (`?:`), `IR_TYPE_SIZEOF_EXPR` (unevaluated `sizeof`/`_Alignof`), and `IR_TYPE_INIT_LIST_EXPR` (`{ ... }`) in `include/ir_types.h`.
  - Extended `IRChildRole` (`include/ir_base.h`, validated in `src/ir/ir_entity.c`) with `IR_ROLE_LHS`, `IR_ROLE_RHS`, `IR_ROLE_OPERAND`, `IR_ROLE_POSTFIX_OPERAND`, `IR_ROLE_CALLEE`, `IR_ROLE_ARG`, `IR_ROLE_MEMBER_BASE`, and `IR_ROLE_DEREF_BASE`.
  - Enabled full recursive expression-tree and variable-initializer (`IR_ROLE_INIT`) extraction across both `frontend_clang.c` (using top-level `=` token offset checking on `VarDecl` so array declarator bounds like `int *arr[3];` are never mistaken for initializers) and `frontend_treesitter.c` (including `pointer_expression`, `comma_expression`, `sizeof_expression`, `conditional_expression`, and `initializer_list`).
  - Added TU- & block-scope-aware lexical reference resolution `ir_resolve_references()` (`include/ir_reconcile.h`, `src/ir/ir_reconcile.c`) wired automatically into `ir_ingest_directory_ex()`.
- **Independent Intraprocedural DFG Subsystem (`include/dfg/dfg.h`, `src/dfg/dfg.c`, `build/libdfg.a`)**:
  - Follows `docs/dfg_architecture.md`: one intraprocedural `DFG` per `IR_TYPE_FUNCTION_DEF`, zero Core IR mutation, 1-based `DfgID` / `DFGNodeID` / `DFGArcID` / `MemoryLocationID` (`0 = *_INVALID_ID`), `realloc`-safe `DFGArcID*` node adjacency lists, and 0-based `operand_index` preservation.
  - Distinguishes `DFG_OP_PARAM_DEF`, `DFG_OP_INIT`, `DFG_OP_ASSIGN`, `DFG_OP_UNINIT_DEF`, decomposed value-producing operations (`LITERAL`, `SIZEOF`, `UNARY`, `BINARY`, `CAST`, `CONDITIONAL`, `INIT_LIST`, `ADDRESS_OF`), independent `DFG_OP_PHI` merge nodes bound to `CFG` predecessors (`cfg_pred_block_id`, `cfg_pred_edge_id`) with zero trivial PHIs, single composite `DFG_OP_CALL` boundary nodes (arguments, return output, indirect callee target, and memory effects), `DFG_OP_FUNC_REF` (functions used as values), and explicit `DFG_OP_MEM_ENTRY` / `DFG_OP_LOAD` / `DFG_OP_STORE` memory events.
  - Implements function-wide two-tier variable vs. `MemoryLocationID` classification (`STACK`, `GLOBAL`, `HEAP`, `PARAM_POINTED`, `FIELD`, `ELEMENT`, `UNKNOWN`), 4-valued alias queries (`dfg_query_alias`: `NONE`, `MUST`, `MAY`, `UNKNOWN`), forward reaching-writes memory dependency propagation with strong kills on `DFG_ALIAS_MUST` and conservative weak updates on `MAY`/`UNKNOWN`, structural validation (`dfg_validate()`), and `DFGTable`.

### File-by-File Trail (Phase 2.5 & Phase 4 — V1 DFG)

| File | Change Type | Exact Modifications & Purpose | Diagnostic / Rollback Notes |
| :--- | :--- | :--- | :--- |
| `include/ir_types.h` & `include/ir_base.h` & `src/ir/ir_entity.c` | Modified | Added `CONDITIONAL_EXPR`, `SIZEOF_EXPR`, `INIT_LIST_EXPR`, and expression operand `IRChildRole` values + role validation. | `0 = INVALID` and `ir_add_entity()` signature preserved. |
| `include/ir_reconcile.h`, `src/ir/ir_reconcile.c`, `src/analysis/ingestion.c` | Modified | Added `ir_resolve_references()` for block-scoped and TU-aware `IR_TYPE_REFERENCE_EXPR -> definition_id` binding. | Preserves `ir_reconcile_symbols()` and `ir_resolve_calls()` return counts. |
| `src/analysis/frontend_clang.c` & `src/analysis/frontend_treesitter.c` | Modified | Enabled full recursive expression & variable initializer decomposition with operand roles and `sizeof` non-evaluation parity. | Inspect `CXCursor_VarDecl` (`clang_locate_vardecl_equals`) and `ts_walk_cst_ex()`. |
| `include/dfg/dfg.h` & `experiments/dfg_proto/dfg.h` | Added / Modified | Promoted canonical V1 DFG public schema & API to `include/dfg/dfg.h`; prototype header forwards cleanly. | Zero duplicate type definitions. |
| `src/dfg/dfg.c` | Added | Implements `dfg_build_function()`, two-tier variable/memory model, `PHI` placement, reaching-writes pass, `dfg_query_alias()`, `dfg_validate()`, and `DFGTable`. | Compiled into `build/libdfg.a`. |
| `Makefile` | Modified | Builds `build/libdfg.a`, runs `tests/test_dfg.c` in `make test`, and links `-ldfg` into `test_clang` and `test_treesitter`. | Build/test target update. |
| `tests/test_dfg.c`, `tests/test_clang_extraction.c`, `tests/test_treesitter_extraction.c` | Added / Modified | Unit-tests all V1 DFG invariants (init vs assign, decomposition, 0-based operand positions, PHIs, address-taken promotion, must/may aliasing, `FUNC_REF` vs `CALL` memory effects) and verifies end-to-end frontend DFG construction. | Test suites. |

### Verification Status (Phase 2.5 & Phase 4 — V1 DFG)
- **`make clean test test_clang`**: Built `libir.a`, `libtu.a`, `libcfg.a`, and `libdfg.a` under `-Wall -Wextra -Wpedantic -std=c11` with zero warnings; passed `test_ir`, `test_type_node`, `test_translation_unit`, `test_cfg`, `test_dfg`, and `test_clang_extraction` across `basic.c`, `structures.c`, `control_flow.c`, and `jumps_and_loops.c`.
- **Multi-file Clang ingestion, reconciliation & call-resolution regression suite**: Passed all `multifile/` and `multifile_calls/` assertions with zero regressions.
- **Tree-sitter strict C11 syntax & warning check** (`frontend_treesitter.c`, `test_treesitter_extraction.c`, `experiments/dfg_proto/dfg.h`): Passed `-Wall -Wextra -Wpedantic -std=c11 -fsyntax-only` with zero warnings.
