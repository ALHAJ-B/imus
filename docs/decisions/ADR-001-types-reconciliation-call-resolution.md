# ADR-001: Cross-File Type Identity, Linkage-Aware Reconciliation, and Post-Reconciliation Call Resolution

## Status

Accepted (2026-12-11)

## Context

The IR core, `TypeTable`, `TUTable`, and `SymbolRegistry` primitives exist, and both frontends (`frontend_clang.c` and `frontend_treesitter.c`) already intern single-file `TypeID`s. However, four architectural gaps remain across multi-file project ingestion:

1. **Cross-file type & function-signature canonicalization**:
   - `type_table_intern_function()` in `src/ir/type_node.c` sets `canonical_id = id` without unwrapping `TYPE_TYPEDEF` in return or parameter types, preventing $O(1)$ canonical signature comparison across typedef aliases.
   - `frontend_treesitter.c` omits inline `union_specifier` extraction inside `type_definition` (`typedef union { ... } Alias;`), and `clang_find_type_entity()` only matches byte offsets for anonymous records within the main file.
   - `ir_ingest_directory()` parses files in arbitrary `readdir()` filesystem order, so `.c` files parsed before `.h` headers fail to bind cross-file `TYPE_TYPEDEF` and `TYPE_RECORD` entity references.
2. **Unpopulated semantic linkage & storage fields in frontends**:
   - `IREntity` defines `linkage`, `storage_class`, and `storage_duration` (initialized to `*_UNKNOWN`), but neither frontend enriches them during AST/CST traversal.
3. **Linkage-blind manual reconciliation**:
   - `ir_reconcile_symbols()` matches `IR_TYPE_FUNCTION_DECL` to the first `IR_TYPE_FUNCTION_DEF` with the same name globally, ignoring `static` (`IR_LINKAGE_INTERNAL`) TU boundaries, `extern` global variables, signature compatibility, and multiple-definition ambiguity, and is not invoked automatically by `ir_ingest_directory()`.
4. **Missing call-expression extraction and interprocedural `IR_EDGE_CALL` synthesis**:
   - Neither frontend emits `IR_TYPE_CALL_EXPR` entities, and no post-reconciliation pass resolves call sites to target definitions via `IR_EDGE_CALL`.

## Decision

We extend the existing pipeline in place without introducing duplicate symbol-resolution engines or pointer-based cross-references:

1. **Preserve Core IR Boundaries & ID-Based References**:
   - `IREntity` continues to reference types strictly via `TypeID` and resolved definitions via `EntityID definition_id`.
   - Core IR headers (`ir.h`, `ir_entity.h`, `ir_base.h`, `ir_types.h`, `type_node.h`) remain decoupled from `TUTable` and `SymbolRegistry`.
   - LCRS `parent_id` containment continues to encode lexical scope (`TRANSLATION_UNIT -> FUNCTION_DEF -> LOOP_STMT / IF_STMT -> CALL_EXPR / VARIABLE`).

2. **Canonical Function Signatures & Deterministic Header-First Ingestion**:
   - `type_table_intern_function()` computes a canonical `TYPE_FUNCTION` from canonicalized return and parameter `TypeID`s while preserving declared typedef `TypeID`s on entities.
   - `ir_ingest_directory()` collects all candidate paths first and sorts `.h` files before `.c` files (lexicographically within each group), ensuring header `typedef` and record entities exist in `IR` before `.c` translation units reference them.

3. **Frontend Semantic Enrichment & Call-Site Extraction**:
   - Both frontends enrich `linkage`, `storage_class`, and `storage_duration` only with facts they can establish, leaving uncertain attributes as `*_UNKNOWN` (`UNKNOWN != NONE`, `0 = *_INVALID`).
   - Both frontends extract `IR_TYPE_CALL_EXPR` entities for every call occurrence (including nested calls and variable-initializer calls), recording direct callee identifiers on `entity->name` (`NULL` for indirect member/pointer calls) and exact `SourceRange`s.

4. **Single Configurable Reconciliation & Post-Reconciliation Call Resolution**:
   - `ir_reconcile_symbols_ex(ir, tu_table, config)` upgrades `src/ir/ir_reconcile.c` in place; `ir_reconcile_symbols(ir)` delegates directly to `ir_reconcile_symbols_ex(ir, NULL, NULL)` so there is zero duplicated reconciliation logic.
   - `IR_LINKAGE_INTERNAL` (`static`) declarations reconcile strictly within the same TU (`TUTable` membership, or `FileID` when `tu_table == NULL`). `IR_LINKAGE_EXTERNAL` declarations reconcile across TUs to unique, type-compatible external definitions.
   - `ir_resolve_calls(ir, tu_table)` runs after all files are ingested and reconciled, resolving direct non-shadowed `IR_TYPE_CALL_EXPR` sites to target `IR_TYPE_FUNCTION_DEF` entities, setting `call_expr->definition_id`, and attaching `IR_EDGE_CALL` edges (with per-occurrence `SourceRange`) onto the enclosing caller `IR_TYPE_FUNCTION_DEF`. Unresolved external or indirect calls never invent synthetic definitions and emit no call edges.
   - `ir_ingest_directory()` runs reconciliation and call resolution automatically by default, while `ir_ingest_directory_ex()` exposes `IRIngestionConfig` to disable or customize either stage.

## Consequences

- **Easier**: Downstream call-graph and interprocedural analyses receive ready-to-query `TypeID`s, `definition_id`s, and `IR_EDGE_CALL` edges directly from `ir_ingest_directory()`, while unit tests or specialized pipelines can disable automatic passes via `IRIngestionConfig`.
- **Trade-offs / Constraints**:
  - `libir.a`'s `ir_reconcile.o` references `TUTable` query helpers when `tu_table != NULL`, so binaries linking reconciliation (`test_ir`, `test_ingestion`) link `-lir -ltu`.
  - Preprocessor-dependent linkage hidden inside unexpanded macros under Tree-sitter remains conservative (`*_UNKNOWN` when parse errors occur).

## Alternatives Considered

- **Separate parallel reconciler in `src/reconciliation/` alongside `src/ir/ir_reconcile.c`**: Rejected because maintaining two reconciliation passes violates the single-implementation constraint and risks divergence between `definition_id` and call-edge resolution.
- **Emitting `IR_EDGE_CALL` during single-file frontend parsing**: Rejected because cross-file callees have not yet been ingested or reconciled at parse time, and premature resolution would either miss cross-file definitions or require synthetic placeholder entities.
