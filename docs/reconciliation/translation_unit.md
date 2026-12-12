# Translation Unit Tracking & Multi-Subsystem Architecture

This document defines how Translation Unit (`TranslationUnitID`) tracking fits alongside Core IR and Symbol Reconciliation without embedding compilation-unit state into `IREntity` or coupling the IR core to reconciliation.

---

## 1. How the Subsystems Relate (Who Populates What, and When)

`TUTable` **does not** populate `IR`, and `IR` **does not** populate `TUTable`. Instead, `IR` and `TUTable` are two **parallel, independent stores** written side-by-side during frontend ingestion, and later consumed **read-only** by Reconciliation:

| Component | Role | Reads From | Writes To |
| :--- | :--- | :--- | :--- |
| **1. Core IR** (`src/ir/`) | Structural & type warehouse: physical `FileID`s, `IREntity` records, `TypeTable`, linkage/storage attributes. Knows nothing about TUs or reconciliation. | — | Owns `IREntity[]`, `FileID[]`, `TypeTable` |
| **2. TU Subsystem** (`src/tu/`) | Compilation-context & membership store: `TranslationUnitID` metadata (root `.c` file, compiler flags) and many-to-many `EntityID <-> TranslationUnitID` membership. | Only stores integer `FileID` / `EntityID` handles | Owns `TranslationUnit[]` and `EntityID <-> TU` maps |
| **3. Ingestion / Frontends** (`src/analysis/`) | **Producer**: parses `.c` TUs (and included `.h` files), creates/reuses entities in `IR`, and records `(TranslationUnitID, EntityID)` memberships in `TUTable`. | Queries `IR` to check if a header entity already exists canonically | Populates **both** `IR` and `TUTable` |
| **4. Reconciliation** (`src/reconciliation/`) | **Consumer**: resolves which `EntityID`s represent the same logical `SymbolID` using entity facts from `IR` + TU boundaries from `TUTable`. | `const IR*` and `const TUTable*` (read-only) | Owns `SymbolRegistry` and reconciliation results |

### Chronological Data Flow

```text
PHASE 1: INGESTION / FRONTEND EXTRACTION (Write Phase)
──────────────────────────────────────────────────────
                  ┌─────────────────────────────┐
   Source Files   │    Ingestion / Frontends    │
  (.c + headers) ─►  (Clang / Tree-sitter)      │
                  └──────┬───────────────┬──────┘
      (1) add/reuse      │               │ (2) register TU & record
          IREntity       ▼               ▼     (tu_id, entity_id)
                ┌────────────────┐ ┌───────────────┐
                │    Core IR     │ │    TUTable    │
                │  (EntityID,    │ │  (TU context, │
                │   FileID,      │ │   Entity<->TU │
                │   TypeTable)   │ │   membership) │
                └────────┬───────┘ └───────┬───────┘
                         │                 │
PHASE 2: RECONCILIATION  │ const IR*       │ const TUTable*
─────────────────────────┼─────────────────┼──────────
                         ▼                 ▼
                  ┌─────────────────────────────┐
                  │   Symbol Reconciliation     │
                  │   (Candidate discovery,     │
                  │    scope/linkage matching,  │
                  │    SymbolRegistry)          │
                  └──────────────┬──────────────┘
                                 │
                                 ▼
                      EntityID -> SymbolID
                     (Read-only to analyses)
```

### Concrete Step-by-Step Walkthrough (`math.h`, `math.c`, `main.c`)

Suppose both `math.c` and `main.c` have `#include "math.h"`, where `math.h` declares `int add(int a, int b);`, and both `.c` files define their own private `static int helper(void)`.

1. **Ingest `math.c` (`TU 1`)**:
   - Register `"math.c"` in `IR` -> `FileID 1`.
   - Register a new translation unit in `TUTable` for `FileID 1` -> `TU 1`.
   - Frontend visits `math.h`: registers `"math.h"` in `IR` -> `FileID 2`. Creates `EntityID 1` (`FUNCTION_DECL "add"`, `IR_LINKAGE_EXTERNAL`) in `IR`, then records `(TU 1, EntityID 1)` in `TUTable`.
   - Frontend visits `math.c`:
     - Creates `EntityID 2` (`FUNCTION_DEF "add"`, `IR_LINKAGE_EXTERNAL`) in `IR` -> records `(TU 1, EntityID 2)` in `TUTable`.
     - Creates `EntityID 3` (`FUNCTION_DEF "helper"`, `IR_LINKAGE_INTERNAL`) in `IR` -> records `(TU 1, EntityID 3)` in `TUTable`.
2. **Ingest `main.c` (`TU 2`)**:
   - Register `"main.c"` in `IR` -> `FileID 3`.
   - Register a new translation unit in `TUTable` for `FileID 3` -> `TU 2`.
   - Frontend visits `math.h` (`FileID 2`): checks `IR` at `math.h`'s byte range and sees `EntityID 1` (`"add"`) already exists with the **exact same** `IRType`, `name`, `TypeID`, and `IR_LINKAGE_EXTERNAL`.
     - **Does not create a duplicate entity in `IR`**.
     - Simply records `(TU 2, EntityID 1)` in `TUTable`. (`EntityID 1` now belongs to `{TU 1, TU 2}`.)
   - If `main.c` had instead been compiled with `-DUSE_LONG_MATH` causing `math.h`'s `add` to become `long add(long, long)`, its `TypeID` would **differ** from `EntityID 1` — so the frontend **creates a new `EntityID 4`** in `IR` and records `(TU 2, EntityID 4)` in `TUTable`.
   - Frontend visits `main.c`: creates `EntityID 5` (`FUNCTION_DEF "helper"`, `IR_LINKAGE_INTERNAL`) in `IR` -> records `(TU 2, EntityID 5)` in `TUTable`.
3. **Run Reconciliation (`const IR*`, `const TUTable*`)**:
   - `EntityID 1` (`"add"` decl in `{TU 1, TU 2}`) and `EntityID 2` (`"add"` def in `{TU 1}`) have external linkage and matching signatures -> assigned **`SymbolID 1`**.
   - `EntityID 3` (`"helper"` in `{TU 1}`) and `EntityID 5` (`"helper"` in `{TU 2}`) have internal linkage in different TUs -> kept separate as **`SymbolID 2`** and **`SymbolID 3`**.

---

## 2. Design Constraints & Ground Rules

1. **Separate subsystem**: Translation Unit tracking is not embedded into `IREntity` or `struct IR`.
2. **Physical vs. compilation location**: `IREntity.source_range.file_id` identifies the physical source/header file (`FileID`); `TUTable` tracks compilation-unit context (`TranslationUnitID`).
3. **Many-to-many membership**: One TU contains many entities, and one canonical header entity may belong to multiple TUs.
4. **Canonicalization vs. divergence**:
   - Identical semantic representation across TUs -> reuse one canonical `EntityID` and add TU membership.
   - Macro/configuration divergence or unproven equivalence -> preserve separate `EntityID`s with their respective TU memberships.
5. **Sentinel & epistemic rules**:
   - `0` is invalid in every ID and enum (`IR_INVALID_ID`, `TU_INVALID_ID`, `IR_LINKAGE_INVALID`, etc.).
   - `*_NONE` means known absence; `*_UNKNOWN` means unavailable/incomplete information (`UNKNOWN != NONE`).
   - Reconciliation must preserve and respect `*_UNKNOWN` / `TU_INVALID_ID` (e.g., yielding `RECONCILE_INSUFFICIENT_INFO`) rather than coercing to `NONE` or guessing.
6. **No metadata duplication in candidates**: `SymbolCandidate` references `EntityID` and `TranslationUnitID` without copying fields already stored on `IREntity`.

---

## 3. Implemented File Layout & Build Targets

The Translation Unit subsystem is implemented as an independent module (`libtu.a`) so `src/ir/` stays free of TU logic and `src/analysis/` does not depend on `src/reconciliation/`:

- `include/translation/translation_unit.h` — Public types (`TranslationUnitID`, `TU_INVALID_ID`, `TranslationUnit`, `TUTable`) and API.
- `src/tu/translation_unit.c` — Contiguous dynamic-array implementation of `TUTable` and bidirectional `EntityID <-> TranslationUnitID` membership.
- `include/reconciliation/reconcile_base.h` — Includes `../translation/translation_unit.h` and defines explicit `= 0` `*_INVALID` enum sentinels.
- `include/reconciliation/candidate.h` — Lean `SymbolCandidate` referencing `EntityID`, `TranslationUnitID`, and derived lexical scope without duplicating `IREntity` metadata.
- `tests/test_translation_unit.c` — Unit and multi-subsystem integration tests (`IR` + `TUTable` + `SymbolCandidate` + `SymbolRegistry`), built and executed via `make test`.

---

## 4. Public Structures and API (`include/translation/translation_unit.h`)

```c
#ifndef TRANSLATION_UNIT_H
#define TRANSLATION_UNIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ir_base.h"

typedef uint32_t TranslationUnitID;
#define TU_INVALID_ID ((TranslationUnitID)0)

typedef struct {
    TranslationUnitID id;
    FileID primary_file_id;         /* Root source FileID in IR (!= IR_INVALID_FILE_ID) */
    IRProvenance provenance;        /* IR_PROV_CLANG, IR_PROV_TREE_SITTER, etc. */
    char** compile_args;            /* Owned copies of compiler flags (-D, -I, etc.), or NULL */
    size_t compile_arg_count;

    EntityID* entities;             /* Deduplicated EntityIDs participating in this TU */
    size_t entity_count;
    size_t entity_capacity;
} TranslationUnit;

typedef struct TUTable TUTable;

/* Lifecycle */
TUTable* tu_table_create(void);
void tu_table_destroy(TUTable* table);

/* Register a new Translation Unit (returns 1-based TranslationUnitID, or TU_INVALID_ID on error). */
TranslationUnitID tu_table_register(
    TUTable* table,
    FileID primary_file_id,
    IRProvenance provenance,
    const char* const* compile_args,
    size_t arg_count
);

const TranslationUnit* tu_table_get(const TUTable* table, TranslationUnitID tu_id);
size_t tu_table_count(const TUTable* table);

/* Entity <-> TU membership (idempotent: returns 0 if already associated, -1 on invalid IDs/OOM) */
int tu_table_add_entity(TUTable* table, TranslationUnitID tu_id, EntityID entity_id);
int tu_table_remove_entity(TUTable* table, EntityID entity_id);
bool tu_table_has_entity(const TUTable* table, TranslationUnitID tu_id, EntityID entity_id);

/* Query all TUs an entity belongs to in O(1). */
const TranslationUnitID* tu_table_get_entity_units(
    const TUTable* table,
    EntityID entity_id,
    size_t* out_count
);

/* Query all entities belonging to a TU in O(1). */
const EntityID* tu_table_get_unit_entities(
    const TUTable* table,
    TranslationUnitID tu_id,
    size_t* out_count
);

#endif /* TRANSLATION_UNIT_H */
```

### Internal Storage (`src/tu/translation_unit.c`)

```c
typedef struct {
    TranslationUnitID* unit_ids;    /* Deduplicated 1-based TU IDs for this EntityID */
    size_t count;
    size_t capacity;                /* Initialized to 2 on first insertion */
} EntityTUSet;

struct TUTable {
    TranslationUnit* units;         /* Indexed by tu_id - 1 */
    size_t unit_count;
    size_t unit_capacity;

    EntityTUSet* entity_sets;       /* Indexed by entity_id - 1; zero-filled on growth */
    size_t entity_sets_capacity;
};
```

Because `EntityID`s in `IR` are dense 1-based sequential integers, indexing `entity_sets[entity_id - 1]` gives **$O(1)$ lookup** from any `EntityID` to its `TranslationUnitID` slice using simple `realloc` arrays.

---

## 5. Ownership and Lifetime Responsibilities

- **Session Driver Ownership**: The caller driving ingestion creates both `IR* ir = ir_create()` and `TUTable* tus = tu_table_create()`, and destroys both when analysis completes.
- **Self-Contained Allocations**: `TUTable` deep-copies `compile_args` via `strdup` and owns all internal `entities` and `unit_ids` arrays.
- **No Dangling Pointers Across Subsystems**: `TUTable` stores integer `FileID` and `EntityID` values only — never `IREntity*` pointers that `realloc` inside `ir_add_entity()` could invalidate.
- **Borrowed Query Views**: Slices returned by `tu_table_get_entity_units()` and `tu_table_get_unit_entities()` are read-only views owned by `TUTable`, valid until the next mutating `tu_table_*` call or `tu_table_destroy()`.
- **Read-Only Handoff to Reconciliation**: Reconciliation receives `const IR*` and `const TUTable*` and mutates neither; it owns only its internal `SymbolRegistry` and reconciliation results.

---

## 6. Integration With Reconciliation

### Trimmed `SymbolCandidate` (`include/reconciliation/candidate.h`)

`IREntity` already stores `type`, `name`, `type_id`, `linkage`, `storage_class`, `storage_duration`, and `source_range`. `SymbolCandidate` only needs per-occurrence context:

```c
typedef struct {
    EntityID entity_id;             /* Access IREntity fields via ir_get_entity_const(ir, entity_id) */
    TranslationUnitID unit_id;      /* Concrete TU, or TU_INVALID_ID (0) if TU context is unknown */
    SymbolScopeKind scope;          /* Derived scope kind (SCOPE_FILE, SCOPE_BLOCK, etc.) */
    EntityID scope_owner_id;        /* Enclosing function/block EntityID, or IR_INVALID_ID at file scope */
} SymbolCandidate;
```

### Candidate Expansion & Matching Rules

1. **Multi-TU candidate expansion**:
   - For each eligible `EntityID e`:
     - If `tu_table_get_entity_units(tu_table, e, &n)` returns `n > 0`, emit one `SymbolCandidate` `(e, units[k])` per TU membership.
     - If `n == 0` (or `tu_table == NULL`, e.g., an isolated header parsed by Tree-sitter without a `.c` TU), emit `(e, TU_INVALID_ID)`.
   - Expanding per TU allows reconciliation to catch **intra-TU conflicts** (e.g., a shared header declaring `extern int x;` in `{TU 1, TU 2}` while `a.c` in `TU 1` also declares `static int x;`).
   - When `(e, TU 1)` and `(e, TU 2)` both resolve to the same external `SymbolID s`, `symbol_registry_add_entity(registry, e, s)` is already idempotent for identical `(e, s)` pairs.
2. **Linkage & boundary validation**:
   - `SCOPE_FILE` + `IR_LINKAGE_EXTERNAL`: reconcile across all TUs (flagging `RECONCILE_CONFLICT` on incompatible types or multiple strong definitions).
   - `SCOPE_FILE` + `IR_LINKAGE_INTERNAL`: reconcile **only** when `cand_a.unit_id == cand_b.unit_id && cand_a.unit_id != TU_INVALID_ID`. If `unit_id == TU_INVALID_ID`, report `RECONCILE_INSUFFICIENT_INFO`.
   - `SCOPE_BLOCK` + `IR_LINKAGE_NONE`: never merge across entities.
   - `IR_LINKAGE_UNKNOWN` or `SCOPE_UNKNOWN`: report `RECONCILE_INSUFFICIENT_INFO`.

---

## 7. Complications and Edge Cases to Guard Against

1. **`static` (`IR_LINKAGE_INTERNAL`) entities in shared headers vs. `SymbolRegistry` invariant**:
   - In C, `static int counter;` or `static inline int helper(void)` inside a shared header creates a **separate private symbol in every TU** that includes the header.
   - `SymbolRegistry` enforces **`1 EntityID -> at most 1 SymbolID`**. If an `IR_LINKAGE_INTERNAL` header entity were canonicalized into a single `EntityID` shared by `TU 1` and `TU 2`, `SymbolRegistry` could not assign it distinct `SymbolID`s per TU.
   - **Rule**: Never canonicalize `IR_LINKAGE_INTERNAL` (or `IR_LINKAGE_UNKNOWN`) header entities across TUs; their semantic identity is TU-bound, so each TU gets its own `EntityID`. Only TU-invariant header entities (`IR_LINKAGE_EXTERNAL` declarations, `STRUCT_DEF`/`UNION_DEF`/`ENUM_DEF`, `TYPEDEF`) are eligible for cross-TU canonical reuse.
2. **Preserving Core IR LCRS lexical scope in V1**:
   - Core IR's current LCRS `parent_id` containment hierarchy (including `IR_TYPE_TRANSLATION_UNIT`, function, loop/if block, and struct/union/enum parents) **must be preserved in V1** so basic lexical scope classification (`SCOPE_FILE`, `SCOPE_BLOCK`, etc.) continues to work directly from `IREntity.parent_id`. Richer scope modeling will be layered on after V1.
   - At the same time, **reconciliation must never derive `TranslationUnitID` membership from `entity->parent_id`** — `parent_id` is strictly for lexical scope containment, whereas `TUTable` is the sole authority for which `TranslationUnitID`(s) an entity participates in.
3. **Atomic subtree canonicalization**:
   - Reusing a canonical `FUNCTION_DECL` or `STRUCT_DEF` from a header must skip re-emitting its child `PARAMETER` / `FIELD` / `ENUM_MEMBER` entities so duplicate children are not appended to the canonical entity's LCRS sibling list.
4. **Header traversal in Clang vs. Tree-sitter**:
   - `frontend_clang.c` currently skips all non-main-file cursors (`!clang_Location_isFromMainFile`), while `ingestion.c` parses `.h` files standalone. For real TU tracking under Clang, `.c` files should drive `tu_table_register()`, and Clang should visit included project headers (skipping only system headers via `clang_Location_isInSystemHeader`) so header declarations are evaluated under each `.c` file's active macros.
   - Under Tree-sitter (no preprocessor expansion), standalone `.h` entities without resolved `#include` edges naturally carry `TU_INVALID_ID`, and macro-obscured declarations remain `*_UNKNOWN` (never force-canonicalized).
5. **Tombstoned entities (`ir_remove_entity`)**:
   - Callers deleting an entity from `IR` can call `tu_table_remove_entity(tu_table, entity_id)` to remove it from all TU slices, and consumers iterating `tu_table_get_unit_entities()` should also check `ir_get_entity_const(ir, id) != NULL`.
