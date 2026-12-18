#include "../../include/type_node.h"

#include <stdlib.h>
#include <string.h>

struct TypeTable {
    TypeNode* nodes;
    size_t count;
    size_t capacity;
};

#define TYPE_TABLE_INITIAL_CAPACITY 64

TypeTable* type_table_create(void) {
    TypeTable* table = (TypeTable*)calloc(1, sizeof(TypeTable));
    if (table == NULL) {
        return NULL;
    }

    /* Reserve slot 0 as TYPE_INVALID_ID */
    table->nodes = (TypeNode*)calloc(TYPE_TABLE_INITIAL_CAPACITY, sizeof(TypeNode));
    if (table->nodes == NULL) {
        free(table);
        return NULL;
    }

    table->capacity = TYPE_TABLE_INITIAL_CAPACITY;
    table->count = 1; /* Slot 0 is invalid */

    return table;
}

void type_table_destroy(TypeTable* table) {
    if (table == NULL) {
        return;
    }

    if (table->nodes != NULL) {
        for (size_t i = 1; i < table->count; i++) {
            if (table->nodes[i].kind == TYPE_FUNCTION) {
                if (table->nodes[i].as.function_info.params != NULL) {
                    free(table->nodes[i].as.function_info.params);
                    table->nodes[i].as.function_info.params = NULL;
                }
            }
        }
        free(table->nodes);
        table->nodes = NULL;
    }

    free(table);
}

bool type_node_equals(const TypeNode* a, const TypeNode* b) {
    if (a == b) return true;
    if (a == NULL || b == NULL) return false;
    if (a->kind != b->kind) return false;

    switch (a->kind) {
        case TYPE_BUILTIN:
            return a->as.builtin == b->as.builtin;

        case TYPE_POINTER:
        case TYPE_CONST:
            return a->as.inner_type == b->as.inner_type;

        case TYPE_RECORD:
            return a->as.symbol_id == b->as.symbol_id;

        case TYPE_ARRAY:
            return (a->as.array.elem == b->as.array.elem) &&
                   (a->as.array.size == b->as.array.size);

        case TYPE_TYPEDEF:
            return (a->as.typedef_info.symbol_id == b->as.typedef_info.symbol_id) &&
                   (a->as.typedef_info.aliased_type == b->as.typedef_info.aliased_type);

        case TYPE_FUNCTION:
            if (a->as.function_info.return_type != b->as.function_info.return_type ||
                a->as.function_info.param_count != b->as.function_info.param_count) {
                return false;
            }
            if (a->as.function_info.param_count > 0 &&
                (a->as.function_info.params == NULL || b->as.function_info.params == NULL)) {
                return false;
            }
            for (uint32_t i = 0; i < a->as.function_info.param_count; i++) {
                if (a->as.function_info.params[i] != b->as.function_info.params[i]) {
                    return false;
                }
            }
            return true;
    }

    return false;
}

static TypeID type_table_add_entry(TypeTable* table, const TypeNode* candidate) {
    if (table->count == table->capacity) {
        size_t new_cap = table->capacity * 2;
        TypeNode* new_nodes = (TypeNode*)realloc(table->nodes, new_cap * sizeof(TypeNode));
        if (new_nodes == NULL) {
            return TYPE_INVALID_ID;
        }
        table->nodes = new_nodes;
        table->capacity = new_cap;
    }

    TypeID new_id = (TypeID)table->count;
    table->nodes[new_id] = *candidate;
    table->nodes[new_id].id = new_id;
    table->count++;

    return new_id;
}

TypeID type_table_intern_builtin(TypeTable* table, BuiltinKind builtin) {
    if (table == NULL) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_BUILTIN,
        .canonical_id = TYPE_INVALID_ID,
        .as.builtin = builtin
    };

    /* Check if already interned */
    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        table->nodes[id].canonical_id = id; /* Builtin is its own canonical type */
    }
    return id;
}

TypeID type_table_intern_pointer(TypeTable* table, TypeID inner_type) {
    if (table == NULL || inner_type == TYPE_INVALID_ID) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_POINTER,
        .canonical_id = TYPE_INVALID_ID,
        .as.inner_type = inner_type
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID new_table_id = type_table_add_entry(table, &candidate);
    if (new_table_id != TYPE_INVALID_ID) {
        /* Canonical pointer points to the canonical pointee type */
        TypeID canonical_inner = type_table_get_canonical(table, inner_type);
        if (canonical_inner == inner_type) {
            table->nodes[new_table_id].canonical_id = new_table_id;
        } else {
            TypeID canon_ptr = type_table_intern_pointer(table, canonical_inner);
            table->nodes[new_table_id].canonical_id = canon_ptr != TYPE_INVALID_ID
                ? canon_ptr
                : new_table_id;
        }
    }
    return new_table_id;
}

TypeID type_table_intern_const(TypeTable* table, TypeID inner_type) {
    if (table == NULL || inner_type == TYPE_INVALID_ID) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_CONST,
        .canonical_id = TYPE_INVALID_ID,
        .as.inner_type = inner_type
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        TypeID canonical_inner = type_table_get_canonical(table, inner_type);
        if (canonical_inner == inner_type) {
            table->nodes[id].canonical_id = id;
        } else {
            TypeID canon_const = type_table_intern_const(table, canonical_inner);
            table->nodes[id].canonical_id = canon_const != TYPE_INVALID_ID ? canon_const : id;
        }
    }
    return id;
}

TypeID type_table_intern_array(TypeTable* table, TypeID elem_type, int64_t size) {
    if (table == NULL || elem_type == TYPE_INVALID_ID) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_ARRAY,
        .canonical_id = TYPE_INVALID_ID,
        .as.array = { .elem = elem_type, .size = size }
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        TypeID canonical_elem = type_table_get_canonical(table, elem_type);
        if (canonical_elem == elem_type) {
            table->nodes[id].canonical_id = id;
        } else {
            TypeID canon_arr = type_table_intern_array(table, canonical_elem, size);
            table->nodes[id].canonical_id = canon_arr != TYPE_INVALID_ID ? canon_arr : id;
        }
    }
    return id;
}

TypeID type_table_intern_record(TypeTable* table, SymbolID symbol_id) {
    if (table == NULL) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_RECORD,
        .canonical_id = TYPE_INVALID_ID,
        .as.symbol_id = symbol_id
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        table->nodes[id].canonical_id = id;
    }
    return id;
}

TypeID type_table_intern_typedef(TypeTable* table, SymbolID symbol_id, TypeID aliased_type) {
    if (table == NULL || aliased_type == TYPE_INVALID_ID) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_TYPEDEF,
        .canonical_id = TYPE_INVALID_ID,
        .as.typedef_info = { .symbol_id = symbol_id, .aliased_type = aliased_type }
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        /* Canonical type follows the alias down to the raw underlying type */
        table->nodes[id].canonical_id = type_table_get_canonical(table, aliased_type);
    }
    return id;
}

TypeID type_table_intern_function(
    TypeTable* table,
    TypeID return_type,
    const TypeID* params,
    uint32_t param_count
) {
    if (table == NULL || (param_count > 0 && params == NULL)) return TYPE_INVALID_ID;

    TypeNode candidate = {
        .id = TYPE_INVALID_ID,
        .kind = TYPE_FUNCTION,
        .canonical_id = TYPE_INVALID_ID,
        .as.function_info = {
            .return_type = return_type,
            .params = (TypeID*)params,
            .param_count = param_count
        }
    };

    for (size_t i = 1; i < table->count; i++) {
        if (type_node_equals(&table->nodes[i], &candidate)) {
            return (TypeID)i;
        }
    }

    /* Duplicate params array for ownership */
    TypeID* owned_params = NULL;
    if (param_count > 0 && params != NULL) {
        owned_params = (TypeID*)malloc(param_count * sizeof(TypeID));
        if (owned_params == NULL) return TYPE_INVALID_ID;
        memcpy(owned_params, params, param_count * sizeof(TypeID));
    }
    candidate.as.function_info.params = owned_params;

    TypeID id = type_table_add_entry(table, &candidate);
    if (id != TYPE_INVALID_ID) {
        TypeID canonical_return = return_type != TYPE_INVALID_ID
            ? type_table_get_canonical(table, return_type)
            : TYPE_INVALID_ID;
        bool needs_canonical = (return_type != TYPE_INVALID_ID && canonical_return != return_type);
        bool all_params_valid = (return_type != TYPE_INVALID_ID);

        for (uint32_t i = 0; i < param_count; i++) {
            if (params == NULL || params[i] == TYPE_INVALID_ID) {
                all_params_valid = false;
                break;
            }
            if (type_table_get_canonical(table, params[i]) != params[i]) {
                needs_canonical = true;
            }
        }

        if (all_params_valid && needs_canonical) {
            TypeID* canonical_params = param_count > 0
                ? (TypeID*)malloc(param_count * sizeof(TypeID))
                : NULL;
            if (param_count == 0 || canonical_params != NULL) {
                for (uint32_t i = 0; i < param_count; i++) {
                    canonical_params[i] = type_table_get_canonical(table, params[i]);
                }
                TypeID canon_fn = type_table_intern_function(
                    table,
                    canonical_return,
                    canonical_params,
                    param_count
                );
                free(canonical_params);
                table->nodes[id].canonical_id = canon_fn != TYPE_INVALID_ID ? canon_fn : id;
            } else {
                table->nodes[id].canonical_id = id;
            }
        } else {
            table->nodes[id].canonical_id = id;
        }
    }
    return id;
}

const TypeNode* type_table_get(const TypeTable* table, TypeID id) {
    if (table == NULL || id == TYPE_INVALID_ID || id >= table->count) {
        return NULL;
    }
    return &table->nodes[id];
}

TypeID type_table_get_canonical(const TypeTable* table, TypeID id) {
    const TypeNode* node = type_table_get(table, id);
    if (node == NULL) {
        return TYPE_INVALID_ID;
    }
    return node->canonical_id != TYPE_INVALID_ID ? node->canonical_id : id;
}

size_t type_table_count(const TypeTable* table) {
    if (table == NULL) return 0;
    return table->count - 1; /* Exclude invalid slot 0 */
}
