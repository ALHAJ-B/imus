#ifndef IR_H
#define IR_H

#include <stdint.h>
#include <stddef.h>

#include "ir_base.h"
#include "ir_types.h"
#include "ir_entity.h"
#include "type_node.h"
#include "file_include.h"

typedef struct IR IR;

/* Lifecycle */
IR* ir_create(void);
void ir_destroy(IR* ir);

/* File registry (maps FileID <-> file path and RepoID) */
FileID ir_register_file(IR* ir, const char* path);
const char* ir_get_file_path(const IR* ir, FileID file_id);
int ir_set_file_repo_id(IR* ir, FileID file_id, RepoID repo_id);
RepoID ir_get_file_repo_id(const IR* ir, FileID file_id);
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

/* IR edge resolution */
EntityID resolve_definition(const IR* ir, const IREntity* entity);
int ir_add_edge(IR* ir, const IREdge* edge);
int ir_remove_edge(IR* ir, EntityID source_id, EdgeID edge_id);
int ir_find_edge(const IR* ir, EntityID source_id, EdgeID edge_id, size_t* out_index);
/* Lookup helpers */
EntityID ir_find_entity_by_name(const IR* ir, const char* name, EntityID scope_id);

/* Type table owned by this IR; TypeIDs remain valid until ir_destroy(). */
TypeTable* ir_get_type_table(IR* ir);
const TypeTable* ir_get_type_table_const(const IR* ir);
int ir_set_entity_type_id(IR* ir, EntityID entity_id, TypeID type_id);
int ir_format_type(const IR* ir, TypeID type_id, char* buf, size_t buf_size);

/* File-include dependency table owned by this IR (separate from AST entities). */
FileIncludeTable* ir_get_include_table(IR* ir);
const FileIncludeTable* ir_get_include_table_const(const IR* ir);

/* Frontend semantic enrichment setters (0 / *_INVALID values are rejected) */
int ir_set_entity_linkage(IR* ir, EntityID entity_id, IRLinkage linkage);
int ir_set_entity_storage_class(IR* ir, EntityID entity_id, IRStorageClass storage_class);
int ir_set_entity_storage_duration(IR* ir, EntityID entity_id, IRStorageDuration storage_duration);
int ir_set_entity_role(IR* ir, EntityID entity_id, IRChildRole role);
#endif /* IR_H */
