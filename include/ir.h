#ifndef IR_H
#define IR_H

#include <stdint.h>
#include <stddef.h>

#include "ir_types.h"
#include "ir_entity.h"

typedef struct IR IR;

/* Lifecycle */
IR* ir_create(void);
void ir_destroy(IR* ir);

/* File registry (maps FileID <-> file path) */
FileID ir_register_file(IR* ir, const char* path);
const char* ir_get_file_path(const IR* ir, FileID file_id);
size_t ir_file_count(const IR* ir);

/* Entity management */
EntityID ir_add_entity(
    IR* ir,
    IRType type,
    const char* name,
    EntityID parent_id,
    SourceRange source_range,
    IRProvenance provenance,
    IRStatus status
);

IREntity* ir_get_entity(IR* ir, EntityID id);
const IREntity* ir_get_entity_const(const IR* ir, EntityID id);
int ir_remove_entity(IR* ir, EntityID id);
size_t ir_entity_count(const IR* ir);

/* Containment tree navigation (Left-Child Right-Sibling) */
EntityID ir_get_first_child(const IR* ir, EntityID parent_id);
EntityID ir_get_next_sibling(const IR* ir, EntityID entity_id);
int ir_set_parent(IR* ir, EntityID child_id, EntityID parent_id);

/* Lookup helpers */
EntityID ir_find_entity_by_name(const IR* ir, const char* name, EntityID scope_id);

#endif /* IR_H */
