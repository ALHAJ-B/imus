#include "../../include/translation/translation_unit.h"

#include <stdlib.h>
#include <string.h>

#define TU_INITIAL_UNIT_CAPACITY        8
#define TU_INITIAL_UNIT_ENTITY_CAPACITY 32
#define TU_INITIAL_ENTITY_SETS_CAPACITY 64
#define TU_INITIAL_ENTITY_UNIT_CAPACITY 2

typedef struct {
    TranslationUnitID* unit_ids;    /* Deduplicated 1-based TU IDs for this EntityID */
    size_t count;
    size_t capacity;
} EntityTUSet;

struct TUTable {
    TranslationUnit* units;         /* Contiguous array indexed by (tu_id - 1) */
    size_t unit_count;
    size_t unit_capacity;

    EntityTUSet* entity_sets;       /* Contiguous array indexed by (entity_id - 1) */
    size_t entity_sets_capacity;
};

static char* tu_strdup(const char* src) {
    if (src == NULL) {
        return NULL;
    }

    size_t len = strlen(src);
    char* copy = (char*)malloc(len + 1);
    if (copy == NULL) {
        return NULL;
    }

    memcpy(copy, src, len + 1);
    return copy;
}

static bool is_valid_provenance(IRProvenance provenance) {
    switch (provenance) {
        case IR_PROV_UNKNOWN:
        case IR_PROV_TREE_SITTER:
        case IR_PROV_CLANG:
            return true;
        default:
            return false;
    }
}

static void free_compile_args(char** args, size_t count) {
    if (args == NULL) {
        return;
    }

    for (size_t i = 0; i < count; i++) {
        free(args[i]);
    }
    free(args);
}

static int ensure_units_capacity(TUTable* table) {
    if (table->unit_count < table->unit_capacity) {
        return 0;
    }

    size_t new_cap = table->unit_capacity == 0
        ? TU_INITIAL_UNIT_CAPACITY
        : table->unit_capacity * 2;
    if (new_cap < table->unit_capacity || new_cap > SIZE_MAX / sizeof(*table->units)) {
        return -1;
    }

    TranslationUnit* grown = (TranslationUnit*)realloc(
        table->units,
        new_cap * sizeof(*grown)
    );
    if (grown == NULL) {
        return -1;
    }

    table->units = grown;
    table->unit_capacity = new_cap;
    return 0;
}

static int ensure_unit_entities_capacity(TranslationUnit* unit) {
    if (unit->entity_count < unit->entity_capacity) {
        return 0;
    }

    size_t new_cap = unit->entity_capacity == 0
        ? TU_INITIAL_UNIT_ENTITY_CAPACITY
        : unit->entity_capacity * 2;
    if (new_cap < unit->entity_capacity || new_cap > SIZE_MAX / sizeof(*unit->entities)) {
        return -1;
    }

    EntityID* grown = (EntityID*)realloc(
        unit->entities,
        new_cap * sizeof(*grown)
    );
    if (grown == NULL) {
        return -1;
    }

    unit->entities = grown;
    unit->entity_capacity = new_cap;
    return 0;
}

static int ensure_entity_sets_capacity(TUTable* table, EntityID entity_id) {
    if (entity_id == IR_INVALID_ID || (uint64_t)entity_id > (uint64_t)(SIZE_MAX / sizeof(EntityTUSet))) {
        return -1;
    }

    size_t needed = (size_t)entity_id;
    if (needed <= table->entity_sets_capacity) {
        return 0;
    }

    size_t new_cap = table->entity_sets_capacity == 0
        ? TU_INITIAL_ENTITY_SETS_CAPACITY
        : table->entity_sets_capacity;

    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }

    if (new_cap > SIZE_MAX / sizeof(*table->entity_sets)) {
        return -1;
    }

    EntityTUSet* grown = (EntityTUSet*)realloc(
        table->entity_sets,
        new_cap * sizeof(*grown)
    );
    if (grown == NULL) {
        return -1;
    }

    memset(
        grown + table->entity_sets_capacity,
        0,
        (new_cap - table->entity_sets_capacity) * sizeof(*grown)
    );

    table->entity_sets = grown;
    table->entity_sets_capacity = new_cap;
    return 0;
}

static int ensure_entity_unit_ids_capacity(EntityTUSet* set) {
    if (set->count < set->capacity) {
        return 0;
    }

    size_t new_cap = set->capacity == 0
        ? TU_INITIAL_ENTITY_UNIT_CAPACITY
        : set->capacity * 2;
    if (new_cap < set->capacity || new_cap > SIZE_MAX / sizeof(*set->unit_ids)) {
        return -1;
    }

    TranslationUnitID* grown = (TranslationUnitID*)realloc(
        set->unit_ids,
        new_cap * sizeof(*grown)
    );
    if (grown == NULL) {
        return -1;
    }

    set->unit_ids = grown;
    set->capacity = new_cap;
    return 0;
}

TUTable* tu_table_create(void) {
    return (TUTable*)calloc(1, sizeof(TUTable));
}

void tu_table_destroy(TUTable* table) {
    if (table == NULL) {
        return;
    }

    for (size_t i = 0; i < table->unit_count; i++) {
        free_compile_args(table->units[i].compile_args, table->units[i].compile_arg_count);
        free(table->units[i].entities);
    }
    free(table->units);

    for (size_t i = 0; i < table->entity_sets_capacity; i++) {
        free(table->entity_sets[i].unit_ids);
    }
    free(table->entity_sets);

    free(table);
}

TranslationUnitID tu_table_register(
    TUTable* table,
    FileID primary_file_id,
    IRProvenance provenance,
    const char* const* compile_args,
    size_t arg_count
) {
    if (table == NULL ||
        primary_file_id == IR_INVALID_FILE_ID ||
        !is_valid_provenance(provenance) ||
        (arg_count > 0 && compile_args == NULL) ||
        table->unit_count >= (size_t)UINT32_MAX) {
        return TU_INVALID_ID;
    }

    char** copied_args = NULL;
    if (arg_count > 0) {
        if (arg_count > SIZE_MAX / sizeof(*copied_args)) {
            return TU_INVALID_ID;
        }

        copied_args = (char**)calloc(arg_count, sizeof(*copied_args));
        if (copied_args == NULL) {
            return TU_INVALID_ID;
        }

        for (size_t i = 0; i < arg_count; i++) {
            if (compile_args[i] == NULL) {
                free_compile_args(copied_args, i);
                return TU_INVALID_ID;
            }

            copied_args[i] = tu_strdup(compile_args[i]);
            if (copied_args[i] == NULL) {
                free_compile_args(copied_args, i);
                return TU_INVALID_ID;
            }
        }
    }

    if (ensure_units_capacity(table) != 0) {
        free_compile_args(copied_args, arg_count);
        return TU_INVALID_ID;
    }

    TranslationUnitID new_id = (TranslationUnitID)(table->unit_count + 1);
    TranslationUnit* unit = &table->units[table->unit_count];
    unit->id = new_id;
    unit->primary_file_id = primary_file_id;
    unit->provenance = provenance;
    unit->compile_args = copied_args;
    unit->compile_arg_count = arg_count;
    unit->entities = NULL;
    unit->entity_count = 0;
    unit->entity_capacity = 0;

    table->unit_count++;
    return new_id;
}

const TranslationUnit* tu_table_get(const TUTable* table, TranslationUnitID tu_id) {
    if (table == NULL || tu_id == TU_INVALID_ID || (size_t)tu_id > table->unit_count) {
        return NULL;
    }

    return &table->units[tu_id - 1];
}

size_t tu_table_count(const TUTable* table) {
    if (table == NULL) {
        return 0;
    }

    return table->unit_count;
}

bool tu_table_has_entity(const TUTable* table, TranslationUnitID tu_id, EntityID entity_id) {
    if (table == NULL ||
        tu_id == TU_INVALID_ID ||
        (size_t)tu_id > table->unit_count ||
        entity_id == IR_INVALID_ID ||
        (uint64_t)entity_id > (uint64_t)table->entity_sets_capacity) {
        return false;
    }

    const EntityTUSet* set = &table->entity_sets[(size_t)entity_id - 1];
    for (size_t i = 0; i < set->count; i++) {
        if (set->unit_ids[i] == tu_id) {
            return true;
        }
    }

    return false;
}

int tu_table_add_entity(TUTable* table, TranslationUnitID tu_id, EntityID entity_id) {
    if (table == NULL ||
        tu_id == TU_INVALID_ID ||
        (size_t)tu_id > table->unit_count ||
        entity_id == IR_INVALID_ID) {
        return -1;
    }

    if (tu_table_has_entity(table, tu_id, entity_id)) {
        return 0;
    }

    TranslationUnit* unit = &table->units[tu_id - 1];
    if (ensure_unit_entities_capacity(unit) != 0) {
        return -1;
    }

    if (ensure_entity_sets_capacity(table, entity_id) != 0) {
        return -1;
    }

    EntityTUSet* set = &table->entity_sets[(size_t)entity_id - 1];
    if (ensure_entity_unit_ids_capacity(set) != 0) {
        return -1;
    }

    unit->entities[unit->entity_count++] = entity_id;
    set->unit_ids[set->count++] = tu_id;
    return 0;
}

int tu_table_remove_entity(TUTable* table, EntityID entity_id) {
    if (table == NULL ||
        entity_id == IR_INVALID_ID ||
        (uint64_t)entity_id > (uint64_t)table->entity_sets_capacity) {
        return -1;
    }

    EntityTUSet* set = &table->entity_sets[(size_t)entity_id - 1];
    if (set->count == 0) {
        return -1;
    }

    for (size_t i = 0; i < set->count; i++) {
        TranslationUnitID tu_id = set->unit_ids[i];
        if (tu_id == TU_INVALID_ID || (size_t)tu_id > table->unit_count) {
            continue;
        }

        TranslationUnit* unit = &table->units[tu_id - 1];
        for (size_t j = 0; j < unit->entity_count; j++) {
            if (unit->entities[j] == entity_id) {
                for (size_t k = j; k + 1 < unit->entity_count; k++) {
                    unit->entities[k] = unit->entities[k + 1];
                }
                unit->entity_count--;
                break;
            }
        }
    }

    free(set->unit_ids);
    set->unit_ids = NULL;
    set->count = 0;
    set->capacity = 0;
    return 0;
}

const TranslationUnitID* tu_table_get_entity_units(
    const TUTable* table,
    EntityID entity_id,
    size_t* out_count
) {
    if (out_count != NULL) {
        *out_count = 0;
    }

    if (table == NULL ||
        entity_id == IR_INVALID_ID ||
        (uint64_t)entity_id > (uint64_t)table->entity_sets_capacity) {
        return NULL;
    }

    const EntityTUSet* set = &table->entity_sets[(size_t)entity_id - 1];
    if (set->count == 0) {
        return NULL;
    }

    if (out_count != NULL) {
        *out_count = set->count;
    }

    return set->unit_ids;
}

const EntityID* tu_table_get_unit_entities(
    const TUTable* table,
    TranslationUnitID tu_id,
    size_t* out_count
) {
    if (out_count != NULL) {
        *out_count = 0;
    }

    if (table == NULL || tu_id == TU_INVALID_ID || (size_t)tu_id > table->unit_count) {
        return NULL;
    }

    const TranslationUnit* unit = &table->units[tu_id - 1];
    if (unit->entity_count == 0) {
        return NULL;
    }

    if (out_count != NULL) {
        *out_count = unit->entity_count;
    }

    return unit->entities;
}
