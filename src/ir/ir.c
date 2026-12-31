#include "../../include/ir.h"
#include "../../include/type_node.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * ============================================================================
 * Concrete Definition of struct IR
 * ============================================================================
 * In ir.h, struct IR is an opaque handle:
 *     typedef struct IR IR;
 *
 * Here we define its internal storage. It consists of:
 * 1. File Registry: Dynamic array mapping FileID (1-based index) -> file path.
 * 2. Entity Storage: Dynamic array of IREntity structs indexed by EntityID (1-based).
 */

struct IR {
    /* File registry */
    char** file_paths;          /* Array of owned, heap-allocated file path strings */
    RepoID* file_repo_ids;      /* Parallel array mapping FileID -> owning RepoID (default 1) */
    size_t file_count;          /* Number of registered files */
    size_t file_capacity;       /* Capacity of file_paths/file_repo_ids arrays */

    /* Entity storage */
    IREntity* entities;         /* Contiguous array of all entities in the IR */
    size_t entity_count;        /* Number of active entities (EntityID = index + 1) */
    size_t entity_capacity;     /* Capacity of entities array */

    /* Type table*/
    TypeTable* types_table;

    /* Separate syntactic file-include table */
    FileIncludeTable* include_table;
};

/* Initial allocation capacities */
#define IR_INITIAL_FILE_CAPACITY   8
#define IR_INITIAL_ENTITY_CAPACITY 64

/*
 * ============================================================================
 * Internal Helper: Link Child into Parent's LCRS Tree
 * ============================================================================
 * Inserts child_id at the end of parent's children chain.
 */
static void ir_link_child_to_parent(IR* ir, EntityID parent_id, EntityID child_id) {
    if (parent_id == IR_INVALID_ID || child_id == IR_INVALID_ID) {
        return;
    }

    IREntity* parent = ir_get_entity(ir, parent_id);
    IREntity* child = ir_get_entity(ir, child_id);
    if (parent == NULL || child == NULL) {
        return;
    }

    child->parent_id = parent_id;
    child->next_sibling = IR_INVALID_ID;

    /* Case 1: Parent has no children yet -> child becomes first_child */
    if (parent->first_child == IR_INVALID_ID) {
        parent->first_child = child_id;
        return;
    }

    /* Case 2: Parent already has children -> append to the end of sibling chain */
    EntityID curr_id = parent->first_child;
    while (curr_id != IR_INVALID_ID) {
        IREntity* curr = ir_get_entity(ir, curr_id);
        if (curr == NULL) {
            break;
        }

        if (curr->next_sibling == IR_INVALID_ID) {
            curr->next_sibling = child_id;
            break;
        }
        curr_id = curr->next_sibling;
    }
}

/*
 * ============================================================================
 * Internal Helper: Unlink Child from Parent's LCRS Tree
 * ============================================================================
 */
static void ir_unlink_child_from_parent(IR* ir, EntityID child_id) {
    IREntity* child = ir_get_entity(ir, child_id);
    if (child == NULL || child->parent_id == IR_INVALID_ID) {
        return;
    }

    IREntity* parent = ir_get_entity(ir, child->parent_id);
    if (parent == NULL) {
        child->parent_id = IR_INVALID_ID;
        return;
    }

    /* If child is the first child of parent */
    if (parent->first_child == child_id) {
        parent->first_child = child->next_sibling;
    } else {
        /* Walk siblings to find the preceding node */
        EntityID curr_id = parent->first_child;
        while (curr_id != IR_INVALID_ID) {
            IREntity* curr = ir_get_entity(ir, curr_id);
            if (curr == NULL) {
                break;
            }

            if (curr->next_sibling == child_id) {
                curr->next_sibling = child->next_sibling;
                break;
            }
            curr_id = curr->next_sibling;
        }
    }

    child->parent_id = IR_INVALID_ID;
    child->next_sibling = IR_INVALID_ID;
}

/*
 * ============================================================================
 * Lifecycle Functions
 * ============================================================================
 */

IR* ir_create(void) {
    IR* ir = (IR*)calloc(1, sizeof(IR));
    if (ir == NULL) {
        return NULL;
    }

    ir->types_table = type_table_create();
    if (ir->types_table == NULL) {
        free(ir);
        return NULL;
    }

    ir->include_table = file_include_table_create();
    if (ir->include_table == NULL) {
        type_table_destroy(ir->types_table);
        free(ir);
        return NULL;
    }

    return ir;
}

void ir_destroy(IR* ir) {
    if (ir == NULL) {
        return;
    }

    /* Free all registered file paths */
    if (ir->file_paths != NULL) {
        for (size_t i = 0; i < ir->file_count; i++) {
            free(ir->file_paths[i]);
        }
        free(ir->file_paths);
        ir->file_paths = NULL;
    }
    free(ir->file_repo_ids);
    ir->file_repo_ids = NULL;

    /* Clean up all entities */
    if (ir->entities != NULL) {
        for (size_t i = 0; i < ir->entity_count; i++) {
            IREntity* entity = &ir->entities[i];

            /* Free duplicated entity name */
            if (entity->name != NULL) {
                free((void*)entity->name);
                entity->name = NULL;
            }

            /* Destroy attached extensions if any */
            if (entity->extensions != NULL) {
                ir_extension_set_destroy(entity->extensions);
                entity->extensions = NULL;
            }
            free(entity->relations.data);
            entity->relations.data = NULL;
            entity->relations.count = 0;
            entity->relations.capacity = 0;
        }
        free(ir->entities);
        ir->entities = NULL;
    }

    type_table_destroy(ir->types_table);
    ir->types_table = NULL;

    file_include_table_destroy(ir->include_table);
    ir->include_table = NULL;

    free(ir);
}

/*
 * ============================================================================
 * File Registry
 * ============================================================================
 */

FileID ir_register_file(IR* ir, const char* path) {
    if (ir == NULL || path == NULL) {
        return IR_INVALID_FILE_ID;
    }

    /* Check if file is already registered (idempotency) */
    for (size_t i = 0; i < ir->file_count; i++) {
        if (strcmp(ir->file_paths[i], path) == 0) {
            return (FileID)(i + 1); /* FileIDs are 1-based */
        }
    }

    /* Grow file_paths and file_repo_ids arrays if needed */
    if (ir->file_count == ir->file_capacity) {
        size_t new_cap = (ir->file_capacity == 0)
            ? IR_INITIAL_FILE_CAPACITY
            : ir->file_capacity * 2;

        char** new_paths = (char**)realloc(ir->file_paths, new_cap * sizeof(char*));
        if (new_paths == NULL) {
            return IR_INVALID_FILE_ID;
        }
        ir->file_paths = new_paths;

        RepoID* new_repos = (RepoID*)realloc(ir->file_repo_ids, new_cap * sizeof(RepoID));
        if (new_repos == NULL) {
            return IR_INVALID_FILE_ID;
        }
        ir->file_repo_ids = new_repos;
        ir->file_capacity = new_cap;
    }

    /* Duplicate and store the file path string */
    char* path_copy = strdup(path);
    if (path_copy == NULL) {
        return IR_INVALID_FILE_ID;
    }

    ir->file_paths[ir->file_count] = path_copy;
    ir->file_repo_ids[ir->file_count] = IR_DEFAULT_REPO_ID;
    ir->file_count++;

    return (FileID)ir->file_count; /* Return 1-based FileID */
}

int ir_set_file_repo_id(IR* ir, FileID file_id, RepoID repo_id) {
    if (ir == NULL || file_id == IR_INVALID_FILE_ID || file_id > ir->file_count ||
        repo_id == IR_INVALID_REPO_ID) {
        return -1;
    }
    ir->file_repo_ids[file_id - 1] = repo_id;
    return 0;
}

RepoID ir_get_file_repo_id(const IR* ir, FileID file_id) {
    if (ir == NULL || file_id == IR_INVALID_FILE_ID || file_id > ir->file_count) {
        return IR_INVALID_REPO_ID;
    }
    return ir->file_repo_ids[file_id - 1];
}

const char* ir_get_file_path(const IR* ir, FileID file_id) {
    if (ir == NULL || file_id == IR_INVALID_FILE_ID || file_id > ir->file_count) {
        return NULL;
    }

    return ir->file_paths[file_id - 1];
}

size_t ir_file_count(const IR* ir) {
    if (ir == NULL) {
        return 0;
    }
    return ir->file_count;
}

/*
 * ============================================================================
 * Entity Management
 * ============================================================================
 */

EntityID ir_add_entity(
    IR* ir,
    IRType type,
    const char* name,
    EntityID parent_id,
    SourceRange source_range,
    IRProvenance provenance,
    IRStatus status
) {
    if (ir == NULL) {
        return IR_INVALID_ID;
    }

    /* Validate parent_id if one was provided (must exist and not be tombstoned) */
    if (parent_id != IR_INVALID_ID && ir_get_entity(ir, parent_id) == NULL) {
        return IR_INVALID_ID;
    }

    /* Grow entities array if needed */
    if (ir->entity_count == ir->entity_capacity) {
        size_t new_cap = (ir->entity_capacity == 0)
            ? IR_INITIAL_ENTITY_CAPACITY
            : ir->entity_capacity * 2;

        IREntity* new_entities = (IREntity*)realloc(
            ir->entities,
            new_cap * sizeof(IREntity)
        );
        if (new_entities == NULL) {
            return IR_INVALID_ID;
        }

        ir->entities = new_entities;
        ir->entity_capacity = new_cap;
    }

    /* Next 1-based sequential EntityID */
    EntityID new_id = (EntityID)(ir->entity_count + 1);
    IREntity* entity = &ir->entities[ir->entity_count];

    /* Duplicate name string if provided, so the IR owns the string memory */
    const char* owned_name = NULL;
    if (name != NULL) {
        owned_name = strdup(name);
        if (owned_name == NULL) {
            return IR_INVALID_ID;
        }
    }

    /* Initialize the entity fields */
    ir_entity_init(
        entity,
        new_id,
        type,
        owned_name,
        parent_id,
        source_range,
        provenance,
        status
    );

    ir->entity_count++;

    /* Automatically wire up Left-Child Right-Sibling containment hierarchy */
    if (parent_id != IR_INVALID_ID) {
        ir_link_child_to_parent(ir, parent_id, new_id);
    }

    return new_id;
}

IREntity* ir_get_entity(IR* ir, EntityID id) {
    if (ir == NULL || id == IR_INVALID_ID || id > ir->entity_count) {
        return NULL;
    }

    IREntity* entity = &ir->entities[id - 1];
    /* If entity was soft-deleted (tombstone), consider it non-existent */
    if (entity->id == IR_INVALID_ID) {
        return NULL;
    }

    return entity;
}

const IREntity* ir_get_entity_const(const IR* ir, EntityID id) {
    return ir_get_entity((IR*)ir, id);
}

int ir_remove_entity(IR* ir, EntityID id) {
    IREntity* entity = ir_get_entity(ir, id);
    if (entity == NULL) {
        return -1;
    }

    /* Unlink from parent's LCRS hierarchy */
    ir_unlink_child_from_parent(ir, id);

    /* Detach any direct children so they do not hold a dangling parent_id or sibling chain */
    EntityID child_id = entity->first_child;
    while (child_id != IR_INVALID_ID) {
        IREntity* child = ir_get_entity(ir, child_id);
        EntityID next_id = (child != NULL) ? child->next_sibling : IR_INVALID_ID;
        if (child != NULL) {
            child->parent_id = IR_INVALID_ID;
            child->next_sibling = IR_INVALID_ID;
        }
        child_id = next_id;
    }
    entity->first_child = IR_INVALID_ID;

    /* Free owned resources */
    if (entity->name != NULL) {
        free((void*)entity->name);
        entity->name = NULL;
    }
    if (entity->extensions != NULL) {
        ir_extension_set_destroy(entity->extensions);
        entity->extensions = NULL;
    }
    free(entity->relations.data);
    entity->relations.data = NULL;
    entity->relations.count = 0;
    entity->relations.capacity = 0;

    /*
     * Soft delete (tombstone):
     * Setting id to IR_INVALID_ID preserves array indices for all other entities,
     * ensuring external EntityIDs and parent/sibling links remain stable.
     */
    entity->id = IR_INVALID_ID;
    entity->type = IR_TYPE_UNKNOWN;
    entity->linkage = IR_LINKAGE_INVALID;
    entity->storage_class = IR_STORAGE_INVALID;
    entity->storage_duration = IR_DURATION_INVALID;
    entity->role = IR_ROLE_INVALID;

    return 0;
}

size_t ir_entity_count(const IR* ir) {
    if (ir == NULL) {
        return 0;
    }
    return ir->entity_count;
}

/*
 * ============================================================================
 * Containment Tree Navigation (Left-Child Right-Sibling)
 * ============================================================================
 */

EntityID ir_get_first_child(const IR* ir, EntityID parent_id) {
    const IREntity* parent = ir_get_entity_const(ir, parent_id);
    if (parent == NULL) {
        return IR_INVALID_ID;
    }
    return parent->first_child;
}

EntityID ir_get_next_sibling(const IR* ir, EntityID entity_id) {
    const IREntity* entity = ir_get_entity_const(ir, entity_id);
    if (entity == NULL) {
        return IR_INVALID_ID;
    }
    return entity->next_sibling;
}

int ir_set_parent(IR* ir, EntityID child_id, EntityID parent_id) {
    if (ir == NULL || child_id == IR_INVALID_ID) {
        return -1;
    }

    IREntity* child = ir_get_entity(ir, child_id);
    if (child == NULL) {
        return -1;
    }

    /* Validate target parent before detaching child, and prevent LCRS containment cycles */
    if (parent_id != IR_INVALID_ID) {
        if (parent_id == child_id || ir_get_entity(ir, parent_id) == NULL) {
            return -1;
        }

        EntityID ancestor_id = parent_id;
        size_t steps = 0;
        while (ancestor_id != IR_INVALID_ID && steps <= ir->entity_count) {
            if (ancestor_id == child_id) {
                return -1; /* Cycle rejected */
            }
            const IREntity* ancestor = ir_get_entity_const(ir, ancestor_id);
            if (ancestor == NULL) {
                break;
            }
            ancestor_id = ancestor->parent_id;
            steps++;
        }
    }

    /* If already attached to a parent, unlink first */
    if (child->parent_id != IR_INVALID_ID) {
        ir_unlink_child_from_parent(ir, child_id);
    }

    /* Link into new parent */
    if (parent_id != IR_INVALID_ID) {
        ir_link_child_to_parent(ir, parent_id, child_id);
    }

    return 0;
}

/*
 * ============================================================================
 * Entity Lookup Helper
 * ============================================================================
 */

EntityID ir_find_entity_by_name(const IR* ir, const char* name, EntityID scope_id) {
    if (ir == NULL || name == NULL) {
        return IR_INVALID_ID;
    }

    /*
     * If scope_id is provided, search strictly among direct children of scope_id.
     * Otherwise, search among all root entities (parent_id == IR_INVALID_ID).
     */
    if (scope_id != IR_INVALID_ID) {
        EntityID curr_id = ir_get_first_child(ir, scope_id);
        while (curr_id != IR_INVALID_ID) {
            const IREntity* curr = ir_get_entity_const(ir, curr_id);
            if (curr != NULL && curr->name != NULL && strcmp(curr->name, name) == 0) {
                return curr_id;
            }
            curr_id = (curr != NULL) ? curr->next_sibling : IR_INVALID_ID;
        }
    } else {
        /* Search all top-level entities */
        for (size_t i = 0; i < ir->entity_count; i++) {
            const IREntity* e = &ir->entities[i];
            if (e->id != IR_INVALID_ID && e->parent_id == IR_INVALID_ID) {
                if (e->name != NULL && strcmp(e->name, name) == 0) {
                    return e->id;
                }
            }
        }
    }

    return IR_INVALID_ID;
}

// helper method for ccapacity
static int ensure_edge_capacity(IREntity* entity){
  if (entity == NULL) return -1;

  if (entity->relations.count < entity->relations.capacity){
    return 0;
  }
  size_t new_capacity;

  if (entity->relations.capacity == 0){
    new_capacity= 4;
  } else{
    new_capacity= entity->relations.capacity * 2;
  }
  IREdge* new_data= realloc(entity->relations.data, new_capacity * sizeof(IREdge));
  if (new_data == NULL){
    return -1;
  }

  entity->relations.data= new_data;
  entity->relations.capacity= new_capacity;

  return 0;
}

EntityID resolve_definition(const IR* ir, const IREntity* entity) {
    if (ir == NULL || entity == NULL) {
        return IR_INVALID_ID;
    }

    if (entity->definition_id != IR_INVALID_ID) {
        if (ir_get_entity_const(ir, entity->definition_id) != NULL) {
            return entity->definition_id;
        }
        return IR_INVALID_ID;
    }

    if (entity->type == IR_TYPE_FUNCTION_DEF ||
        entity->type == IR_TYPE_STRUCT_DEF ||
        entity->type == IR_TYPE_UNION_DEF ||
        entity->type == IR_TYPE_ENUM_DEF) {
        return entity->id;
    }

    return IR_INVALID_ID;
}

int ir_add_edge(IR* ir, const IREdge* edge) {
    if (ir == NULL || ir->entity_count == 0) {
        return -1;
    }

    if (edge == NULL ||
        edge->id == IR_INVALID_EDGE_ID ||
        edge->kind <= IR_EDGE_INVALID ||
        edge->kind >= IR_EDGE_KIND_COUNT ||
        edge->source_id == IR_INVALID_ID ||
        edge->target_id == IR_INVALID_ID) {
        return -1;
    }

    IREntity* source = ir_get_entity(ir, edge->source_id);
    IREntity* target = ir_get_entity(ir, edge->target_id);
    if (source == NULL || target == NULL) {
        return -1;
    }

    if (ensure_edge_capacity(source) != 0) {
        return -1;
    }

    source->relations.data[source->relations.count] = *edge;
    source->relations.count++;

    return 0;
}

int ir_find_edge(const IR* ir, EntityID source_id, EdgeID edge_id, size_t* out_index) {
    if (ir == NULL ||
        source_id == IR_INVALID_ID ||
        edge_id == IR_INVALID_EDGE_ID ||
        out_index == NULL) {
        return -1;
    }

    const IREntity* source = ir_get_entity_const(ir, source_id);
    if (source == NULL) {
        return -1;
    }

    for (size_t j = 0; j < source->relations.count; j++) {
        if (source->relations.data[j].id == edge_id) {
            *out_index = j;
            return 0;
        }
    }

    return -1;
}

int ir_remove_edge(IR* ir, EntityID source_id, EdgeID edge_id) {
    if (ir == NULL) {
        return -1;
    }

    size_t index;
    if (ir_find_edge(ir, source_id, edge_id, &index) != 0) {
        return -1;
    }

    IREntity* source = ir_get_entity(ir, source_id);
    if (source == NULL) {
        return -1;
    }

    /* Shift remaining edges */
    for (size_t i = index; i + 1 < source->relations.count; i++) {
        source->relations.data[i] = source->relations.data[i + 1];
    }

    source->relations.count--;
    return 0;
}

TypeTable* ir_get_type_table(IR* ir) {
    return ir != NULL ? ir->types_table : NULL;
}

const TypeTable* ir_get_type_table_const(const IR* ir) {
    return ir != NULL ? ir->types_table : NULL;
}

FileIncludeTable* ir_get_include_table(IR* ir) {
    return ir != NULL ? ir->include_table : NULL;
}

const FileIncludeTable* ir_get_include_table_const(const IR* ir) {
    return ir != NULL ? ir->include_table : NULL;
}

int ir_set_entity_type_id(IR* ir, EntityID entity_id, TypeID type_id) {
    if (ir == NULL) {
        return -1;
    }

    IREntity* entity = ir_get_entity(ir, entity_id);
    if (entity == NULL) {
        return -1;
    }

    if (type_id != TYPE_INVALID_ID && type_table_get(ir->types_table, type_id) == NULL) {
        return -1;
    }

    entity->type_id = type_id;
    return 0;
}

static const char* builtin_c_name(BuiltinKind kind) {
    switch (kind) {
        case BUILTIN_VOID: return "void";
        case BUILTIN_CHAR: return "char";
        case BUILTIN_SHORT: return "short";
        case BUILTIN_INT: return "int";
        case BUILTIN_LONG: return "long";
        case BUILTIN_LONG_LONG: return "long long";
        case BUILTIN_FLOAT: return "float";
        case BUILTIN_DOUBLE: return "double";
        case BUILTIN_BOOL: return "bool";
        case BUILTIN_SIGNED_CHAR: return "signed char";
        case BUILTIN_UNSIGNED_CHAR: return "unsigned char";
        case BUILTIN_UNSIGNED_SHORT: return "unsigned short";
        case BUILTIN_UNSIGNED_INT: return "unsigned int";
        case BUILTIN_UNSIGNED_LONG: return "unsigned long";
        case BUILTIN_UNSIGNED_LONG_LONG: return "unsigned long long";
        case BUILTIN_LONG_DOUBLE: return "long double";
        default: return "unknown";
    }
}

static void append_fmt_str(char* buf, size_t buf_size, size_t* pos, const char* text) {
    if (buf == NULL || buf_size == 0 || pos == NULL || text == NULL) {
        return;
    }
    while (*text != '\0' && *pos + 1 < buf_size) {
        buf[(*pos)++] = *text++;
    }
    buf[*pos] = '\0';
}

static void format_type_recursive(
    const IR* ir,
    const TypeTable* table,
    TypeID type_id,
    char* buf,
    size_t buf_size,
    size_t* pos,
    unsigned depth
) {
    if (table == NULL || type_id == TYPE_INVALID_ID || depth > 16) {
        append_fmt_str(buf, buf_size, pos, "<unknown>");
        return;
    }

    const TypeNode* node = type_table_get(table, type_id);
    if (node == NULL) {
        append_fmt_str(buf, buf_size, pos, "<unknown>");
        return;
    }

    switch (node->kind) {
        case TYPE_BUILTIN:
            append_fmt_str(buf, buf_size, pos, builtin_c_name(node->as.builtin));
            break;

        case TYPE_RECORD: {
            const IREntity* ent = ir != NULL
                ? ir_get_entity_const(ir, (EntityID)node->as.symbol_id)
                : NULL;
            const char* kw = "struct";
            if (ent != NULL) {
                if (ent->type == IR_TYPE_UNION_DEF) kw = "union";
                else if (ent->type == IR_TYPE_ENUM_DEF) kw = "enum";
            }
            append_fmt_str(buf, buf_size, pos, kw);
            append_fmt_str(buf, buf_size, pos, " ");
            append_fmt_str(
                buf,
                buf_size,
                pos,
                (ent != NULL && ent->name != NULL && ent->name[0] != '\0')
                    ? ent->name
                    : "<anonymous>"
            );
            break;
        }

        case TYPE_TYPEDEF: {
            const IREntity* ent = ir != NULL
                ? ir_get_entity_const(ir, (EntityID)node->as.typedef_info.symbol_id)
                : NULL;
            if (ent != NULL && ent->name != NULL && ent->name[0] != '\0') {
                append_fmt_str(buf, buf_size, pos, ent->name);
            } else {
                format_type_recursive(
                    ir,
                    table,
                    node->as.typedef_info.aliased_type,
                    buf,
                    buf_size,
                    pos,
                    depth + 1
                );
            }
            break;
        }

        case TYPE_CONST: {
            const TypeNode* inner = type_table_get(table, node->as.inner_type);
            if (inner != NULL && inner->kind == TYPE_POINTER) {
                format_type_recursive(ir, table, node->as.inner_type, buf, buf_size, pos, depth + 1);
                append_fmt_str(buf, buf_size, pos, " const");
            } else {
                append_fmt_str(buf, buf_size, pos, "const ");
                format_type_recursive(ir, table, node->as.inner_type, buf, buf_size, pos, depth + 1);
            }
            break;
        }

        case TYPE_POINTER: {
            const TypeNode* inner = type_table_get(table, node->as.inner_type);
            if (inner != NULL && inner->kind == TYPE_ARRAY) {
                format_type_recursive(ir, table, inner->as.array.elem, buf, buf_size, pos, depth + 1);
                append_fmt_str(buf, buf_size, pos, " (*)[");
                if (inner->as.array.size >= 0) {
                    char num[32];
                    snprintf(num, sizeof(num), "%" PRId64, inner->as.array.size);
                    append_fmt_str(buf, buf_size, pos, num);
                }
                append_fmt_str(buf, buf_size, pos, "]");
            } else if (inner != NULL && inner->kind == TYPE_FUNCTION) {
                format_type_recursive(
                    ir,
                    table,
                    inner->as.function_info.return_type,
                    buf,
                    buf_size,
                    pos,
                    depth + 1
                );
                append_fmt_str(buf, buf_size, pos, " (*)(");
                if (inner->as.function_info.param_count == 0) {
                    append_fmt_str(buf, buf_size, pos, "void");
                } else {
                    for (uint32_t i = 0; i < inner->as.function_info.param_count; i++) {
                        if (i > 0) append_fmt_str(buf, buf_size, pos, ", ");
                        format_type_recursive(
                            ir,
                            table,
                            inner->as.function_info.params[i],
                            buf,
                            buf_size,
                            pos,
                            depth + 1
                        );
                    }
                }
                append_fmt_str(buf, buf_size, pos, ")");
            } else {
                format_type_recursive(ir, table, node->as.inner_type, buf, buf_size, pos, depth + 1);
                append_fmt_str(buf, buf_size, pos, "*");
            }
            break;
        }

        case TYPE_ARRAY: {
            format_type_recursive(ir, table, node->as.array.elem, buf, buf_size, pos, depth + 1);
            append_fmt_str(buf, buf_size, pos, "[");
            if (node->as.array.size >= 0) {
                char num[32];
                snprintf(num, sizeof(num), "%" PRId64, node->as.array.size);
                append_fmt_str(buf, buf_size, pos, num);
            }
            append_fmt_str(buf, buf_size, pos, "]");
            break;
        }

        case TYPE_FUNCTION: {
            format_type_recursive(
                ir,
                table,
                node->as.function_info.return_type,
                buf,
                buf_size,
                pos,
                depth + 1
            );
            append_fmt_str(buf, buf_size, pos, "(");
            if (node->as.function_info.param_count == 0) {
                append_fmt_str(buf, buf_size, pos, "void");
            } else {
                for (uint32_t i = 0; i < node->as.function_info.param_count; i++) {
                    if (i > 0) append_fmt_str(buf, buf_size, pos, ", ");
                    format_type_recursive(
                        ir,
                        table,
                        node->as.function_info.params[i],
                        buf,
                        buf_size,
                        pos,
                        depth + 1
                    );
                }
            }
            append_fmt_str(buf, buf_size, pos, ")");
            break;
        }
    }
}

int ir_format_type(const IR* ir, TypeID type_id, char* buf, size_t buf_size) {
    if (buf == NULL || buf_size == 0) {
        return -1;
    }
    buf[0] = '\0';
    if (ir == NULL || type_id == TYPE_INVALID_ID) {
        return 0;
    }
    const TypeTable* table = ir_get_type_table_const(ir);
    if (type_table_get(table, type_id) == NULL) {
        return 0;
    }
    size_t pos = 0;
    format_type_recursive(ir, table, type_id, buf, buf_size, &pos, 0);
    return (int)pos;
}

int ir_set_entity_linkage(IR* ir, EntityID entity_id, IRLinkage linkage) {
    if (ir == NULL) {
        return -1;
    }

    return ir_entity_set_linkage(ir_get_entity(ir, entity_id), linkage);
}

int ir_set_entity_storage_class(IR* ir, EntityID entity_id, IRStorageClass storage_class) {
    if (ir == NULL) {
        return -1;
    }

    return ir_entity_set_storage_class(ir_get_entity(ir, entity_id), storage_class);
}

int ir_set_entity_storage_duration(IR* ir, EntityID entity_id, IRStorageDuration storage_duration) {
    if (ir == NULL) {
        return -1;
    }

    return ir_entity_set_storage_duration(ir_get_entity(ir, entity_id), storage_duration);
}

int ir_set_entity_role(IR* ir, EntityID entity_id, IRChildRole role) {
    if (ir == NULL) {
        return -1;
    }

    return ir_entity_set_role(ir_get_entity(ir, entity_id), role);
}
