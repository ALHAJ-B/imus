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
