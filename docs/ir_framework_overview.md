# IR Framework --- Current Design Overview

**Status:** Initial header design\
**Current focus:** Structural representation for C source code\
**Future direction:** Support additional languages such as C++ and Rust

## 1. Project goal

The project is developing a structural representation of software that
can be consumed by a common backend.

The intended workflow is:

1.  A language-specific frontend parses source code.
2.  The frontend extracts relevant program structure.
3.  It converts that structure into the common IR.
4.  The backend works with the IR without needing to know which language
    or parser produced it.

C is the first target. C++ and Rust may be supported later.

The IR should represent meaningful program structure and relationships,
rather than preserve every detail of the original source syntax.

## 2. Current header responsibilities

The initial design uses three headers:

  -----------------------------------------------------------------------
  Header                              Responsibility
  ----------------------------------- -----------------------------------
  `ir_entity.h`                       Defines an individual IR entity and
                                      its common data

  `ir_types.h`                        Defines the kinds of structural
                                      elements the IR recognizes

  `ir.h`                              Provides the public interface for
                                      creating and managing an IR
                                      instance
  -----------------------------------------------------------------------

### `ir_entity.h`

An entity represents an identifiable structural element extracted from a
program. Examples include functions, parameters, variables, statements,
and expressions.

The proposed definitions are:

``` c
#ifndef IR_ENTITY_H
#define IR_ENTITY_H

#include <stdint.h>
#include <stddef.h>
#include "ir_types.h"

typedef uint64_t EntityID;
typedef uint32_t FileID;

#define IR_INVALID_ID       ((EntityID)0)
#define IR_INVALID_FILE_ID  ((FileID)0)

typedef struct ExtensionSet ExtensionSet;

typedef struct {
    FileID file_id;
    uint64_t start_byte;
    uint64_t end_byte;
    uint32_t start_line;
    uint32_t start_col;
    uint32_t end_line;
    uint32_t end_col;
} SourceRange;

typedef enum {
    IR_PROV_UNKNOWN = 0,
    IR_PROV_TREE_SITTER,
    IR_PROV_CLANG
} IRProvenance;

typedef enum {
    IR_STATUS_VALID = 0,
    IR_STATUS_PARTIAL,          /* Extracted from code with syntax/semantic errors */
    IR_STATUS_ERROR_NODE        /* Parser error recovery node */
} IRStatus;

typedef struct {
    EntityID id;
    EntityID parent_id;
    EntityID first_child;       /* Left-child: first child in containment tree */
    EntityID next_sibling;      /* Right-sibling: next sibling under same parent */
    IRType type;
    const char* name;           /* Entity identifier / symbol name (NULL if anonymous) */
    SourceRange source_range;
    IRProvenance provenance;    /* Which frontend extracted this entity */
    IRStatus status;            /* Parse fidelity / error status */
    ExtensionSet* extensions;   /* Language-specific extensions */
} IREntity;

#endif
```

#### Fields

-   `id`: Uniquely identifies this entity (monotonically assigned 64-bit ID).
-   `parent_id`: Identifies the entity that contains this entity (`IR_INVALID_ID = 0` means root entity).
-   `first_child`: Points to the first child entity in the containment hierarchy (Left-Child).
-   `next_sibling`: Points to the next sibling under the same parent (Right-Sibling), enabling $O(1)$ child traversal without per-entity dynamic arrays.
-   `type`: Describes what structural element this entity represents (`IRType`).
-   `name`: Symbol or identifier string (e.g. `"handle_page_fault"`, or `NULL` for anonymous expressions/blocks).
-   `source_range`: Multi-file source coordinates (`file_id`, byte offsets `[start_byte, end_byte)`, line/column).
-   `provenance`: Which frontend generated this entity (`IR_PROV_TREE_SITTER` or `IR_PROV_CLANG`).
-   `status`: Parse fidelity indicator (`IR_STATUS_VALID`, `IR_STATUS_PARTIAL`, `IR_STATUS_ERROR_NODE`).
-   `extensions`: Opaque container for language-specific extensions.

`ExtensionSet` is forward-declared so its implementation can remain
hidden behind a pointer. The exact storage format and memory-ownership
rules are still open decisions.

#### Proposed entity operations

``` c
void ir_entity_init(
    IREntity *entity,
    EntityID id,
    EntityID parent_id,
    SourceRange source_range
);

void ir_entity_set_source_range(
    IREntity *entity,
    SourceRange source_range
);

SourceRange ir_entity_get_source_range(
    const IREntity *entity
);
```

The initialization function will also need to account for the `type`
field in the current entity definition.

#### Proposed extension operations

``` c
ExtensionSet *ir_extension_set_create(void);
void ir_extension_set_destroy(ExtensionSet *set);

int ir_extension_set_add(
    ExtensionSet *set,
    uint32_t extension_id,
    void *data
);

void *ir_extension_set_get(
    const ExtensionSet *set,
    uint32_t extension_id
);

int ir_extension_set_remove(
    ExtensionSet *set,
    uint32_t extension_id
);
```

Convenience functions on entities were also proposed:

``` c
int ir_entity_add_extension(
    IREntity *entity,
    uint32_t extension_id,
    void *data
);

void *ir_entity_get_extension(
    const IREntity *entity,
    uint32_t extension_id
);

int ir_entity_remove_extension(
    IREntity *entity,
    uint32_t extension_id
);
```

The meaning of `extension_id`, the representation of extension data, and
whether the extension set owns the data still need to be specified
before implementation.

### `ir_types.h`

This header defines the structural categories recognized by the IR.

Initial proposal:

``` c
#ifndef IR_TYPES_H
#define IR_TYPES_H

#include <stdint.h>

typedef enum {
    IR_TYPE_UNKNOWN = 0,

    /* Top-level structures */
    IR_TYPE_TRANSLATION_UNIT,
    IR_TYPE_FUNCTION,              /* Generic function entity */
    IR_TYPE_FUNCTION_DECL,         /* Function declaration/prototype */
    IR_TYPE_FUNCTION_DEF,          /* Function definition with body */
    IR_TYPE_GLOBAL_VARIABLE,

    /* Types and composite structures (critical for C systems code) */
    IR_TYPE_STRUCT_DEF,            /* struct definition */
    IR_TYPE_UNION_DEF,             /* union definition */
    IR_TYPE_ENUM_DEF,              /* enum definition */
    IR_TYPE_ENUM_MEMBER,           /* enum constant */
    IR_TYPE_FIELD,                 /* struct/union member */
    IR_TYPE_TYPEDEF,               /* typedef alias */

    /* Function structures */
    IR_TYPE_PARAMETER,
    IR_TYPE_VARIABLE,              /* Local variable */

    /* Statements */
    IR_TYPE_COMPOUND_STMT,         /* { ... } block */
    IR_TYPE_DECL_STMT,
    IR_TYPE_IF_STMT,
    IR_TYPE_SWITCH_STMT,
    IR_TYPE_CASE_STMT,
    IR_TYPE_DEFAULT_STMT,
    IR_TYPE_LOOP_STMT,             /* for / while / do-while */
    IR_TYPE_RETURN_STMT,
    IR_TYPE_BREAK_STMT,
    IR_TYPE_CONTINUE_STMT,
    IR_TYPE_GOTO_STMT,
    IR_TYPE_LABEL_STMT,
    IR_TYPE_EXPR_STMT,

    /* Expressions */
    IR_TYPE_BINARY_EXPR,
    IR_TYPE_UNARY_EXPR,
    IR_TYPE_CALL_EXPR,
    IR_TYPE_CAST_EXPR,
    IR_TYPE_LITERAL,
    IR_TYPE_REFERENCE_EXPR,         /* Variable / identifier reference */
    IR_TYPE_MEMBER_EXPR,            /* struct.field or ptr->field */
    IR_TYPE_INDEX_EXPR,             /* array[index] */
    IR_TYPE_ASSIGNMENT_EXPR,

    /* Preprocessor & comments */
    IR_TYPE_COMMENT,
    IR_TYPE_PREPROC_DIRECTIVE       /* #include, #define, #ifdef */
} IRType;

#endif
```

These categories cover both structural declarations, statements, and expressions needed for C systems code.

### `ir.h`

This is the main public entry point. It includes the entity and type definitions and exposes operations on an IR instance.

Proposed interface:

``` c
#ifndef IR_H
#define IR_H

#include <stdint.h>
#include <stddef.h>

#include "ir_types.h"
#include "ir_entity.h"

typedef struct IR IR;

/* Lifecycle */
IR *ir_create(void);
void ir_destroy(IR *ir);

/* File registry */
FileID ir_register_file(IR *ir, const char *path);
const char *ir_get_file_path(const IR *ir, FileID file_id);
size_t ir_file_count(const IR *ir);

/* Entity management */
EntityID ir_add_entity(
    IR *ir,
    IRType type,
    const char *name,
    EntityID parent_id,
    SourceRange source_range,
    IRProvenance provenance,
    IRStatus status
);

IREntity *ir_get_entity(IR *ir, EntityID id);
const IREntity *ir_get_entity_const(const IR *ir, EntityID id);
int ir_remove_entity(IR *ir, EntityID id);
size_t ir_entity_count(const IR *ir);

/* Containment tree navigation (Left-Child Right-Sibling) */
EntityID ir_get_first_child(const IR *ir, EntityID parent_id);
EntityID ir_get_next_sibling(const IR *ir, EntityID entity_id);
int ir_set_parent(IR *ir, EntityID child_id, EntityID parent_id);

/* Lookup helpers */
EntityID ir_find_entity_by_name(const IR *ir, const char *name, EntityID scope_id);

#endif
```

`IR` is opaque: users can interact with it through the API without
depending on its internal storage implementation.

The proposed operations cover: - Creating and destroying an IR
instance. - Adding an entity and receiving its ID. - Retrieving an
entity by ID. - Removing an entity. - Querying the number of entities.

## 3. Structural relationships

The current direction distinguishes two kinds of relationships:

-   **Containment:** An entity has a parent. For example, a variable
    declaration may belong to a function.
-   **References between entities:** One entity may refer to another
    without containing it. For example, a function call inside function
    A may refer to function B.

The `parent_id` field currently represents containment. Explicit
cross-entity references have not yet been added to the headers.

## 4. Design principles so far

1.  **Language-independent core:** The backend should consume a common
    representation rather than depend on C-specific parser structures.
2.  **Frontend normalization:** Each language frontend is responsible
    for translating its parsed program into the common IR.
3.  **Generic common entities:** Common fields should be useful
    regardless of which frontend produced the entity.
4.  **Optional extensions:** Language-specific or less-common
    information can be attached without forcing it into every entity.
5.  **Separation of responsibilities:** Entities describe individual
    elements; the IR manages the collection; type definitions describe
    the recognized structural categories.
6.  **Keep the first version small:** Implement the three headers first,
    then review them before expanding the design.

## 5. Architectural Resolutions & Remaining Inquiries

### Resolved in Revision 2:
- **Entity IDs:** Monotonically generated 64-bit integers by `IR` (`1, 2, 3...`). Allows $O(1)$ indexing into internal array storage.
- **Root Entity Convention:** `IR_INVALID_ID` (`0`) represents no parent (root entity) and null sibling/child pointers.
- **Multi-File Source Identification:** Added `FileID` to `SourceRange` and file registration API (`ir_register_file`) to `ir.h`.
- **Tree Traversal:** Implemented Left-Child Right-Sibling (LCRS) with `first_child` and `next_sibling` on `IREntity`, giving $O(1)$ bidirectional containment traversal.
- **Symbol Names:** Added `const char *name` to `IREntity` for functions, variables, structs, and identifiers.
- **Frontend Provenance & Parse Status:** Added `IRProvenance` (`TREE_SITTER` vs `CLANG`) and `IRStatus` (`VALID`, `PARTIAL`, `ERROR_NODE`) to `IREntity`.
- **C Systems Types:** Expanded `IRType` to include structs, unions, enums, fields, typedefs, function decls vs defs, and member access expressions.

### Open Questions for Implementation:
- **Memory Storage:** Use contiguous arena-backed array chunking inside `IR` so entity pointers remain valid and teardown is a single arena free.
- **Cross-Entity Reference Representation (Week 3 milestone):** Explicit call graph edges (`CALLS`, `READS`, `WRITES`) vs. purely structural containment (`parent_id`).
- **ExtensionSet Ownership:** Ensure `ExtensionSet` blocks are allocated from the `IR` instance arena to eliminate per-node heap fragmentation.

## 6. Immediate implementation plan

1.  Implement the initial versions of `ir_entity.h`, `ir_types.h`, and
    `ir.h`.
2.  Make the headers compile together.
3.  Review the interfaces for consistency, missing declarations, and
    ownership/lifetime issues.
4.  Only then begin implementing the underlying data structures and
    behavior.

The current headers are a starting point for implementation, not a
finalized API.
