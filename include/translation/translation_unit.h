#ifndef TRANSLATION_UNIT_H
#define TRANSLATION_UNIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ir_base.h"

/*
 * ============================================================================
 * Translation Unit Tracking Subsystem
 * ============================================================================
 * Maintains compilation-unit metadata and many-to-many EntityID <-> TranslationUnitID
 * memberships outside Core IR. Core IR retains physical source coordinates (FileID)
 * and LCRS lexical containment, while TUTable records which compilation contexts
 * produced or shared each entity.
 */

typedef uint32_t TranslationUnitID;
#define TU_INVALID_ID ((TranslationUnitID)0)

typedef struct {
    TranslationUnitID id;
    FileID primary_file_id;         /* Root source FileID in IR (must be != IR_INVALID_FILE_ID) */
    IRProvenance provenance;        /* Frontend provenance (IR_PROV_CLANG, IR_PROV_TREE_SITTER, etc.) */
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

/*
 * Register a new Translation Unit.
 * - primary_file_id must be a valid FileID (!= IR_INVALID_FILE_ID).
 * - compile_args is deep-copied; may be NULL when arg_count == 0.
 * Returns a 1-based TranslationUnitID, or TU_INVALID_ID (0) on invalid input or OOM.
 */
TranslationUnitID tu_table_register(
    TUTable* table,
    FileID primary_file_id,
    IRProvenance provenance,
    const char* const* compile_args,
    size_t arg_count
);

const TranslationUnit* tu_table_get(const TUTable* table, TranslationUnitID tu_id);
size_t tu_table_count(const TUTable* table);

/*
 * Associate an EntityID with a TranslationUnitID.
 * Idempotent: returns 0 if the association already exists, -1 on invalid IDs or OOM.
 */
int tu_table_add_entity(TUTable* table, TranslationUnitID tu_id, EntityID entity_id);

/*
 * Remove an EntityID from all Translation Units (e.g. when tombstoned via ir_remove_entity).
 * Returns 0 if removed, -1 if arguments are invalid or entity has no TU memberships.
 */
int tu_table_remove_entity(TUTable* table, EntityID entity_id);

/* Membership check */
bool tu_table_has_entity(const TUTable* table, TranslationUnitID tu_id, EntityID entity_id);

/*
 * Query all TranslationUnitIDs an entity belongs to in O(1).
 * Returns a borrowed slice owned by TUTable (NULL if none/untracked) and sets *out_count.
 */
const TranslationUnitID* tu_table_get_entity_units(
    const TUTable* table,
    EntityID entity_id,
    size_t* out_count
);

/*
 * Query all EntityIDs participating in a Translation Unit in O(1).
 * Returns a borrowed slice owned by TUTable (NULL if empty/invalid) and sets *out_count.
 */
const EntityID* tu_table_get_unit_entities(
    const TUTable* table,
    TranslationUnitID tu_id,
    size_t* out_count
);

#endif /* TRANSLATION_UNIT_H */
