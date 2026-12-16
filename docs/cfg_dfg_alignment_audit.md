# CFG & DFG Architecture Specifications vs. Current Codebase — Alignment & Readiness Audit

**Date:** 2026-12-14
**Compared Specifications:**
- `docs/cfg_architecture.md` (*Control Flow Graph — Architecture and Design, V1*)
- `docs/dfg_architecture.md` (*Data Flow Graph — Architecture and Design, V1*)

**Compared Codebase Modules:**
- Core IR (`include/ir_base.h`, `include/ir_types.h`, `include/ir_entity.h`, `include/ir.h`, `include/type_node.h`, `src/ir/`)
- Frontends (`src/analysis/frontend_clang.c`, `src/analysis/frontend_treesitter.c`)
- Ingestion, TU & Reconciliation (`src/analysis/ingestion.c`, `src/tu/translation_unit.c`, `src/ir/ir_reconcile.c`)
- Graph Prototype Headers (`experiments/cfg_proto/cfg.h`, `experiments/dfg_proto/dfg.h`)

---

## 1. Executive Verdict: Can We Implement Right Now?

1. **CFG (`docs/cfg_architecture.md`) — IMPLEMENTED (`include/cfg/cfg.h`, `src/cfg/cfg.c`, `build/libcfg.a`)**:
   - Phase 1 and Phase 2 of the Core IR / Frontend enrichment delivered specific loop types (`FOR_STMT`, `WHILE_STMT`, `DO_WHILE_STMT`), `IRChildRole` clause roles, nested `COMPOUND_STMT` blocks, jump/terminator statements (`RETURN`, `BREAK`, `CONTINUE`, `GOTO`, `LABEL`), `SWITCH`/`CASE`/`DEFAULT`, and root statement expressions with **100% parity across Clang and Tree-sitter**.
   - **Update**: V1 intraprocedural `libcfg` (`include/cfg/cfg.h`, `src/cfg/cfg.c`, `tests/test_cfg.c`) has now been implemented and verified against both synthetic IR unit tests and real frontend fixtures (`control_flow.c`, `jumps_and_loops.c`), incorporating all 4 items in **Section 2.2** (`CFGAnalysisStatus` + `CFGEdgeCertainty`, switch `CASE_STMT` leader lowering, `ENTRY`/`EXIT` sentinels with zero superfluous empty normal blocks, and `goto`/cycle back-edge support).

2. **DFG (`docs/dfg_architecture.md`) — IMPLEMENTED (`include/dfg/dfg.h`, `src/dfg/dfg.c`, `build/libdfg.a`)**:
   - **Update**: Both the **"Phase 2.5" Core IR Expression & Lexical-Reference Enrichment Pass** (**Section 3.2**) and the V1 intraprocedural **DFG** subsystem (`include/dfg/dfg.h`, `src/dfg/dfg.c`, `tests/test_dfg.c`, **Section 3.3**) have now been implemented and verified across synthetic unit tests, single-file frontend fixtures (`basic.c`, `control_flow.c`, `jumps_and_loops.c`), and multi-file ingestion regression suites.

---

## 2. CFG Architecture Comparison (`docs/cfg_architecture.md` vs. Current Codebase)

### 2.1 Requirement-by-Requirement Matrix

| `cfg_architecture.md` Requirement | Current Codebase Status | Notes |
| :--- | :---: | :--- |
| **§2.1** Separate from Core IR; references `EntityID`s without mutating IR | **Aligned** | Matches `TUTable` pattern and `experiments/cfg_proto/cfg.h`. |
| **§2.2, §3.1–3.3** One intraprocedural CFG per function (`EntityID function_id`); calls do not merge CFGs | **Aligned** | `CFG.function_id` in `experiments/cfg_proto/cfg.h`; interprocedural calls live in Core IR (`IR_EDGE_CALL`). |
| **§3.2** Independent `CfgID`, `BasicBlockID`, `CFGEdgeID` with `0 = INVALID` | **Aligned** | Implemented in `experiments/cfg_proto/cfg.h`. |
| **§2.5, §12.3** Distinguish confirmed edge, possible edge, unresolved transfer, and unanalyzed state | **Partial Gap** | `cfg.h` has `EDGE_UNKNOWN`, but lacks graph-level analysis status and edge certainty / unresolved-transfer state (see **§2.2.1**). |
| **§4.3** `BasicBlock` holds ordered `EntityID` slice rather than copied source strings | **Aligned** | `BasicBlock.statements` (`EntityID*`) + `terminator_id` in `cfg.h`. |
| **§5.1, §5.2** Directed `CFGEdge` with unique ID and realloc-safe block adjacency | **Aligned** | `CFGEdge` array on `CFG` + `CFGEdgeID*` arrays on `BasicBlock`. |
| **§6.1–6.3, §11.2** `if` / `else` / nested `if` with `CONDITION`, `THEN`, `ELSE` roles | **Aligned** | Both frontends emit `IR_TYPE_IF_STMT` with `IR_ROLE_CONDITION`, `IR_ROLE_THEN`, and optional `IR_ROLE_ELSE`. |
| **§7.1–7.4, §11.1–11.2** Distinct `while`, `do-while`, and `for` (`INIT`, `CONDITION`, `UPDATE`, `BODY`) | **Aligned** | Both frontends emit `IR_TYPE_WHILE_STMT`, `IR_TYPE_DO_WHILE_STMT`, and `IR_TYPE_FOR_STMT` (preserving roles even when `for (;;)` omits clauses). |
| **§8.1–8.4** `break`, `continue` (`for` -> update vs `while`/`do-while` -> condition), and `return` | **Aligned** | Both frontends emit `IR_TYPE_BREAK_STMT`, `IR_TYPE_CONTINUE_STMT`, and `IR_TYPE_RETURN_STMT` (`IR_ROLE_RETURN_VALUE`). |
| **§9, §11.2** `switch`, `case`, `default`, fallthrough, and no-`default` skip edge | **Aligned with Layout Note** | Both frontends normalize switch bodies identically; see **§2.2.2** on how `CASE_STMT` sits inside the switch `COMPOUND_STMT`. |
| **§11.4** Clang & Tree-sitter frontend parity | **Aligned** | Verified across `basic.c`, `structures.c`, `control_flow.c`, and `jumps_and_loops.c`. |

### 2.2 Four CFG Items to Settle Before Implementing `src/cfg/`

1. **Epistemic Status & Edge Certainty (`cfg_architecture.md` §2.5, §12.3 vs. `experiments/cfg_proto/cfg.h`)**:
   - The spec requires distinguishing:
     - Graph build status: *not yet analyzed* vs. *complete* vs. *partial/incomplete* (e.g., function contains `IR_STATUS_ERROR_NODE`, `IR_STATUS_PARTIAL`, or an unresolved jump).
     - Edge certainty: *confirmed* vs. *possible* vs. *unresolved transfer* (where `target == BB_INVALID_ID`, e.g. `goto missing_label;` or indirect jump).
   - **Action**: Add `CFGAnalysisStatus` on `CFG` and `CFGEdgeCertainty` (`INVALID = 0`, `CONFIRMED = 1`, `POSSIBLE`, `UNRESOLVED`, `UNKNOWN`) on `CFGEdge` before promoting `cfg.h` to `include/cfg/cfg.h`.

2. **`CASE_STMT` / `DEFAULT_STMT` Sibling Layout in Core IR (`cfg_architecture.md` §9, §11.2)**:
   - The table in `cfg_architecture.md` §11.2 lists `Case | Case value, body`.
   - In both frontends (`frontend_clang.c` and `frontend_treesitter.c`), `IR_TYPE_CASE_STMT` owns **only** its `IR_ROLE_CASE_VALUE` child expression, while all statements following `case V:` / `default:` are emitted as **sequential siblings inside the switch's `IR_TYPE_COMPOUND_STMT`** (`IR_ROLE_NONE`).
   - **Why the current frontend layout is better for C**: In C (`case 1: case 2: stmt1; stmt2; break;`), Clang's AST attaches only `stmt1` to `CaseStmt(2)` while `stmt2` and `break` sit as siblings in `CompoundStmt`. Flattening case labels and statements in exact execution order inside the switch's `COMPOUND_STMT` makes stacked cases and C fallthrough completely uniform across Clang and Tree-sitter.
   - **Action**: Treat `IR_TYPE_CASE_STMT` and `IR_TYPE_DEFAULT_STMT` in the CFG builder as **block-leader label markers** within the switch body sequence (or update §11.2's table note to reflect this).

3. **Entry & Exit Block Policy (`cfg_architecture.md` §4.2, §4.5, §10.2, §15 vs. `cfg.h`)**:
   - `cfg_architecture.md` §4.2 depicts a straight-line function as a single block `BB1` and §4.5 cautions against unnecessary empty blocks, leaving explicit virtual entry/exit blocks marked **Provisional** in §15.
   - Meanwhile, `experiments/cfg_proto/cfg.h` defines `BB_KIND_ENTRY` and `BB_KIND_EXIT` (`entry_block`, `exit_block`).
   - **Options**:
     - **Option 1 (Real Entry + Virtual Exit Sink)**: `entry_block` is the first real executed basic block (`BB1`, avoiding an empty dummy entry block), while a single virtual `exit_block` (`BB_KIND_EXIT`) acts as the convergence sink for all `return` blocks and end-of-function fallthroughs (which simplifies return-path validation in §8.3 and post-dominators for PDG in §13.3).
     - **Option 2 (Virtual Entry + Virtual Exit)**: Both `ENTRY` and `EXIT` are dedicated sentinel blocks (`BB_KIND_ENTRY`, `BB_KIND_EXIT`).

4. **`goto` / `label:` and Short-Circuit Expressions (`&&`, `||`, `?:`)**:
   - Both frontends already extract `IR_TYPE_GOTO_STMT` and `IR_TYPE_LABEL_STMT` (`name = label_identifier`), even though `cfg_architecture.md` §14.1 does not explicitly list `goto`. Supporting intraprocedural `goto` -> `label:` via a per-function label pass is straightforward and naturally exercises §2.5 ("unresolved transfer" when a label is missing).
   - Confirm whether V1 CFG keeps `&&`, `||`, and `?:` **atomic inside a condition/statement** (recommended for initial V1 statement-level CFG) or splits short-circuit operands into separate basic blocks.

---

## 3. DFG Architecture Comparison (`docs/dfg_architecture.md` vs. Current Codebase)

### 3.1 Requirement-by-Requirement Matrix

| `dfg_architecture.md` Requirement | Current Codebase Status | Notes |
| :--- | :---: | :--- |
| **§2.1–2.2, §3.1–3.3** One intraprocedural DFG per function; separate from Core IR; references `EntityID`s | **Aligned** | Matches `DFG` container in `experiments/dfg_proto/dfg.h`. |
| **§4.1, §5.2** Operation node represents both computation and produced result (no standalone value nodes) | **Aligned** | Matches `DFGNode` design in `dfg.h`. |
| **§4.3.A vs §4.3.B** Distinguish variable initialization (`int x = 10;`) from uninitialized decl (`int x;`) and assignment (`x = 20;`) | **Core IR Blocker** | Frontends do not currently emit non-call initializer expressions under `IR_TYPE_VARIABLE` (see **§3.2.1**). |
| **§5.1, §5.3** Decompose expressions (`(x + 5) * 2`) into individual operations with operand positions | **Core IR Blocker** | Frontends currently stop emitting expression nodes below the root expression (see **§3.2.1**). |
| **§6** Separate variable identity (`EntityID`) from definition/node identity (`DFGNodeID`) | **Aligned in Schema, Blocked on Ref Resolution** | `IR_TYPE_REFERENCE_EXPR` does not yet resolve `definition_id` to its target `VARIABLE`/`PARAMETER` (see **§3.2.2**). |
| **§4.3.D, §12.3** Independent `PHI` nodes linked to CFG predecessor paths | **Partial Gap in `dfg.h`** | `DFG_OP_PHI` exists in `dfg.h`, but `DFGArc` lacks `BasicBlockID` / `CFGEdgeID` predecessor binding. |
| **§4.3.G, §7.1–7.4** Single composite call-boundary node (argument inputs, return output, memory effects) | **Schema Delta in `dfg.h`** | `dfg.h` currently splits `DFG_OP_CALL` and `DFG_OP_CALL_ARG`; spec §4.3.G prefers **one** call-boundary node with typed/indexed ports. |
| **§4.3.H** Function used as value (`&handler`) distinct from call boundary | **Minor Gap in `dfg.h`** | Add explicit `DFG_OP_FUNC_REF` (or value-reference classification) in `dfg.h`. |
| **§8.1–8.5** Two-tier tracking (direct `EntityID` vs. `MemoryLocationID` with `STACK`, `GLOBAL`, `HEAP`, `FIELD`, `ELEMENT`, `UNKNOWN`) | **Missing from `dfg.h`** | `MemoryLocationID` (`0 = MEM_LOC_INVALID_ID`) and `MemoryLocation` table are not yet in `experiments/dfg_proto/dfg.h`. |
| **§9.2, §11.2, §14** Distinguish `DATA_FLOW` vs `MEMORY_DEP`, alias categories, certainty, and analysis status | **Partial Gap in `dfg.h`** | `dfg.h` merges dep kind and certainty into `DFGDepKind` and lacks graph-level analysis completeness status. |
| **§11.4** 0-based operand positions (`operand 0` vs `operand 1` in `x * x`) | **Schema Delta in `dfg.h`** | `dfg.h` currently uses 1-based slots (`0 = DFG_OPERAND_NONE`); see **§3.3.2**. |

### 3.2 Five Core IR & Frontend Blockers Required Before Implementing DFG ("Phase 2.5")

Because `docs/dfg_architecture.md` §13 specifies that **frontends extract source information into Core IR and DFG builds strictly from Core IR**, the following 5 gaps in Core IR / frontend extraction must be closed before writing `src/dfg/`:

1. **Full Recursive Sub-Expression & Initializer Extraction (`frontend_clang.c` & `frontend_treesitter.c`)**:
   - Currently, `emit_stmt_expr` is set to `false` when recursing into children of an expression, and variable declarations only recurse for `CALL_EXPR`.
   - As a result:
     - `int x = 10;` emits `IR_TYPE_VARIABLE("x")` with **no child `LITERAL("10")`**, making it indistinguishable from `int x;`.
     - `int y = (x + 5) * 2;` emits `IR_TYPE_VARIABLE("y")` with **no expression subtree**.
     - `x = a + b;` emits `IR_TYPE_ASSIGNMENT_EXPR("=")` without `REFERENCE_EXPR("x")`, `BINARY_EXPR("+")`, `REFERENCE_EXPR("a")`, or `REFERENCE_EXPR("b")`.
     - `calculate(x, y)` emits `IR_TYPE_CALL_EXPR("calculate")` without argument `REFERENCE_EXPR` children.
   - **Fix**: Enable recursive expression extraction across variable initializers, assignment LHS/RHS, binary/unary operands, call arguments, casts, array subscripts, member accesses, and return values in **both** frontends.

2. **Operand & Expression Structural Roles (`include/ir_base.h` `IRChildRole`)**:
   - Once expressions decompose recursively, DFG needs unambiguous child roles on multi-child constructs:
     - Variable initializer child: `IR_ROLE_INIT` (already exists!)
     - Assignment / binary / unary / subscript / member operands: either ordered LCRS children (`child 0 = LHS / base / operand 0`, `child 1 = RHS / index / operand 1`) or explicit roles (`IR_ROLE_LHS`, `IR_ROLE_RHS`, `IR_ROLE_CALLEE`, `IR_ROLE_ARG`).
     - Note for indirect calls like `cb(10)` or `ops->run(x)`: distinguishing the **callee target expression** (`IR_ROLE_CALLEE`) from **argument 0** (`IR_ROLE_ARG`) prevents DFG from mistaking the function pointer `cb` for the first argument!

3. **Block-Scoped Lexical Resolution for `IR_TYPE_REFERENCE_EXPR`**:
   - Currently, `IR_TYPE_REFERENCE_EXPR` stores `name = "x"` and `definition_id = IR_INVALID_ID`, while `ir_reconcile.c` only reconciles file-scope functions/globals and `IR_TYPE_CALL_EXPR`s.
   - In C with nested block shadowing (`int x = 1; { int x = 2; y = x; }`), `"x"` alone cannot identify which `EntityID` is referenced unless resolved using LCRS lexical containment (`COMPOUND_STMT` / `FOR_STMT` / `FUNCTION_DEF`) and declaration byte offset (`ref.start_byte >= decl.start_byte`).
   - **Fix**: Add a lexical reference-resolution pass (or frontend resolution) populating `reference_expr->definition_id` to point to the resolved `IR_TYPE_VARIABLE`, `IR_TYPE_PARAMETER`, `IR_TYPE_GLOBAL_VARIABLE`, `IR_TYPE_ENUM_MEMBER`, or `IR_TYPE_FUNCTION_DEF`/`DECL` (which also cleanly identifies **functions used as values** like `&handler` in §4.3.H!).

4. **Unary Fixity (`++x` vs. `x++`) & Member Access Kind (`.` vs. `->`)**:
   - Both frontends currently store `name = "++"` on `IR_TYPE_UNARY_EXPR` for both `++x` and `x++`. In `int y = x++;` vs. `int y = ++x;`, `y` receives different definitions of `x`! Encoding prefix vs. postfix (e.g., `"++"` vs. `"post++"` or an operator metadata enum) is required for accurate DFG wiring.
   - Both frontends currently store `name = "age"` on `IR_TYPE_MEMBER_EXPR` for both `person.age` (direct aggregate field on `person`) and `ptr->age` (pointer dereference `LOAD` of `ptr` + field offset). Recording `.` vs. `->` avoids guessing strictly from `TypeID` when types are incomplete in Tree-sitter mode (`TYPE_INVALID_ID`).

5. **Unevaluated & Additional C Expressions (`sizeof`, `?:`, Initializer Lists)**:
   - **`sizeof(expr)` / `_Alignof(type)`**: In C (outside VLAs), `sizeof(x++)` and `sizeof(*p)` **do not read memory or modify `x` at runtime**. Before enabling full recursive expression extraction, both frontends must either emit `IR_TYPE_SIZEOF_EXPR` (so DFG knows its operand is unevaluated) or stop value-flow extraction inside `sizeof`.
   - **Ternary `cond ? a : b`**: Needs `IR_TYPE_CONDITIONAL_EXPR` (`IR_ROLE_CONDITION`, `IR_ROLE_THEN`, `IR_ROLE_ELSE`).
   - **Aggregate Initializers `{ .age = 25 }` / `{ 1, 2 }`**: Needs `IR_TYPE_INIT_LIST_EXPR` so local struct/array initializations don't drop their initializer values.

### 3.3 `experiments/dfg_proto/dfg.h` vs. `docs/dfg_architecture.md` Schema Deltas

When you resume work on `experiments/dfg_proto/dfg.h`, these 5 adjustments will bring it into 100% alignment with `docs/dfg_architecture.md`:

1. **Single Composite Call-Boundary Node (§4.3.G, §7.2)**:
   - Remove standalone `DFG_OP_CALL_ARG` if you want one call-boundary node per call site (`DFG_OP_CALL`), routing arguments into the call node via `DATA_FLOW` edges with `0`-based `operand_index` (plus an indirect-callee input port when indirect) and routing memory inputs/outputs via `MEMORY_DEP` edges.
2. **0-Based `operand_index` (§11.4)**:
   - Replace 1-based `operand_slot` (`DFG_OPERAND_NONE = 0`) with 0-based `uint32_t operand_index` paired with `bool has_operand_index` (or `int32_t operand_index` where `-1` means *not applicable*), matching §11.4 (*"operand zero and operand one"*).
3. **`MemoryLocationID` & `MemoryLocation` Table on `DFG` (§8.3–8.5)**:
   - Add `typedef uint32_t MemoryLocationID;` (`#define MEM_LOC_INVALID_ID ((MemoryLocationID)0)`), `MemoryLocationKind` (`INVALID = 0`, `STACK`, `GLOBAL`, `HEAP`, `FIELD`, `ELEMENT`, `UNKNOWN`), and a `MemoryLocation* locations` array owned by `DFG`.
4. **Separate Edge `kind`, `certainty`, and `PHI` Predecessor Binding (§4.3.D, §9.2, §11.2–11.3, §14)**:
   - `DFGEdgeKind`: `DFG_EDGE_INVALID = 0`, `DFG_EDGE_DATA_FLOW = 1`, `DFG_EDGE_MEMORY_DEP`, `DFG_EDGE_UNKNOWN`.
   - `DFGCertainty`: `DFG_CERTAINTY_INVALID = 0`, `DFG_CERTAINTY_CONFIRMED = 1` (must), `DFG_CERTAINTY_POSSIBLE` (may), `DFG_CERTAINTY_UNKNOWN` (unresolved).
   - `BasicBlockID cfg_pred_block_id` (or `CFGEdgeID cfg_pred_edge_id`) on `DFGArc` for `PHI` incoming definitions.
   - `DFGAnalysisStatus` on `DFG` (*not analyzed*, *complete*, *partial/conservative*).
5. **Function Reference Node Kind (§4.3.H, §15.1)**:
   - Add `DFG_OP_FUNC_REF` so `&handler` / `handler` used as a callback value is explicitly distinct from `DFG_OP_CALL` and `DFG_OP_VAR_USE`.

---

## 4. Legacy Documentation & Header Contradictions to Clean Up

Two older Week-1/Week-2 artifacts conflict directly with `docs/cfg_architecture.md` and `docs/dfg_architecture.md`:

1. **`docs/NOTES.md` (lines 124–127 & 203)**:
   - Still states: *"Add `IR_EDGE_CFG_SEQUENTIAL`... to `IREdgeKind`... Add a `IR_TYPE_BASIC_BLOCK` entity type to `ir_types.h`"* and *"intraprocedural local variable def-use chains via `IR_EDGE_DATA_DEPENDENCY`"*.
   - Both new architecture specs explicitly reject mutating Core IR with CFG basic blocks or DFG dependency edges.
2. **`include/ir_base.h` (`IREdgeKind`, line 54)**:
   - Defines `IR_EDGE_DATA_DEPENDENCY` inside Core IR's `IREdgeKind` (currently unused anywhere in `src/`). Under `docs/dfg_architecture.md` §2.2, data dependencies belong exclusively inside `DFG`, while Core IR `relations` holds cross-entity IR references like `IR_EDGE_CALL` (and optionally `IR_EDGE_TYPE_REFERENCE`).

---

## 5. Recommended Implementation Order

To follow §16 of `cfg_architecture.md` and §17 of `dfg_architecture.md` without rework:

1. **Step 1 — Finalize the 4 Provisional CFG Choices (§2.2) & Implement V1 CFG (`include/cfg/`, `src/cfg/`, `tests/test_cfg.c`)**:
   - Core IR and both frontends already have everything needed for V1 intraprocedural CFG construction, loop/switch/break/continue/return target resolution, and structural graph validation.
2. **Step 2 — Implement "Phase 2.5" Core IR Expression Decomposition & Lexical Reference Resolution (§3.2)**:
   - Extend Core IR roles/types (`CALLEE`/`ARG`, `SIZEOF_EXPR`, `CONDITIONAL_EXPR`, `INIT_LIST_EXPR`, prefix/postfix unary & `.`/`->` member disambiguation), enable full recursive expression & initializer extraction in both Clang and Tree-sitter with parity tests, and resolve lexical `REFERENCE_EXPR -> definition_id` bindings.
3. **Step 3 — Update `dfg.h` (§3.3) & Implement V1 Intraprocedural DFG (`include/dfg/`, `src/dfg/`, `tests/test_dfg.c`)**:
   - Build direct variable definition tracking, expression decomposition, single-node composite call boundaries, `MemoryLocation` table + `LOAD`/`STORE` dependencies, and CFG-integrated `PHI` merges.
