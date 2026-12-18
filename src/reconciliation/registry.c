#include "../../include/reconciliation/registry.h"

#include <stdlib.h>
#include <string.h>

#define INITIAL_SYMBOL_CAPACITY 16
#define INITIAL_ENTITY_MAP_CAPACITY 32
#define INITIAL_ENTRY_ENTITY_CAPACITY 4

static SymbolEntry* find_symbol_entry(const SymbolRegistry* registry, SymbolID symbol_id) {
    if (registry == NULL || symbol_id == SYMBOL_INVALID_ID) {
        return NULL;
    }

    if (symbol_id <= registry->symbol_count &&
        registry->symbols[symbol_id - 1].id == symbol_id) {
        return &registry->symbols[symbol_id - 1];
    }

    for (size_t i = 0; i < registry->symbol_count; i++) {
        if (registry->symbols[i].id == symbol_id) {
            return &registry->symbols[i];
        }
    }

    return NULL;
}

static int ensure_symbol_capacity(SymbolRegistry* registry) {
    if (registry->symbol_count < registry->symbol_capacity) {
        return 0;
    }

    size_t new_capacity = registry->symbol_capacity == 0
        ? INITIAL_SYMBOL_CAPACITY
        : registry->symbol_capacity * 2;
    if (new_capacity < registry->symbol_capacity) {
        return -1;
    }

    SymbolEntry* grown = realloc(registry->symbols, new_capacity * sizeof(*grown));
    if (grown == NULL) {
        return -1;
    }

    registry->symbols = grown;
    registry->symbol_capacity = new_capacity;
    return 0;
}

static int ensure_entity_map_capacity(SymbolRegistry* registry) {
    if (registry->entity_map_count < registry->entity_map_capacity) {
        return 0;
    }

    size_t new_capacity = registry->entity_map_capacity == 0
        ? INITIAL_ENTITY_MAP_CAPACITY
        : registry->entity_map_capacity * 2;
    if (new_capacity < registry->entity_map_capacity) {
        return -1;
    }

    EntitySymbolMapping* grown = realloc(registry->entity_map, new_capacity * sizeof(*grown));
    if (grown == NULL) {
        return -1;
    }

    registry->entity_map = grown;
    registry->entity_map_capacity = new_capacity;
    return 0;
}

static int ensure_entry_entity_capacity(SymbolEntry* entry) {
    if (entry->entity_count < entry->entity_capacity) {
        return 0;
    }

    size_t new_capacity = entry->entity_capacity == 0
        ? INITIAL_ENTRY_ENTITY_CAPACITY
        : entry->entity_capacity * 2;
    if (new_capacity < entry->entity_capacity) {
        return -1;
    }

    EntityID* grown = realloc(entry->entities, new_capacity * sizeof(*grown));
    if (grown == NULL) {
        return -1;
    }

    entry->entities = grown;
    entry->entity_capacity = new_capacity;
    return 0;
}

int symbol_registry_init(SymbolRegistry* registry) {
    if (registry == NULL) {
        return -1;
    }

    memset(registry, 0, sizeof(*registry));
    return 0;
}

int symbol_registry_create(SymbolRegistry* registry, SymbolID* out_id) {
    if (registry == NULL) {
        return -1;
    }

    if (ensure_symbol_capacity(registry) != 0) {
        return -1;
    }

    SymbolID new_id = (SymbolID)(registry->symbol_count + 1);
    SymbolEntry* entry = &registry->symbols[registry->symbol_count];
    entry->id = new_id;
    entry->entities = NULL;
    entry->entity_count = 0;
    entry->entity_capacity = 0;

    registry->symbol_count++;

    if (out_id != NULL) {
        *out_id = new_id;
    }

    return 0;
}

void symbol_registry_destroy(SymbolRegistry* registry) {
    if (registry == NULL) {
        return;
    }

    for (size_t i = 0; i < registry->symbol_count; i++) {
        free(registry->symbols[i].entities);
    }

    free(registry->symbols);
    free(registry->entity_map);
    memset(registry, 0, sizeof(*registry));
}

void symbol_regsitry_destroy(SymbolRegistry* registry) {
    symbol_registry_destroy(registry);
}

int symbol_registry_add_entity(SymbolRegistry* registry, EntityID entity_id, SymbolID symbol_id) {
    if (registry == NULL || entity_id == IR_INVALID_ID || symbol_id == SYMBOL_INVALID_ID) {
        return -1;
    }

    SymbolEntry* entry = find_symbol_entry(registry, symbol_id);
    if (entry == NULL) {
        return -1;
    }

    /* Enforce one-to-many (Symbol -> Entities) and prevent an entity from belonging to multiple symbols. */
    for (size_t i = 0; i < registry->entity_map_count; i++) {
        if (registry->entity_map[i].entity_id == entity_id) {
            return registry->entity_map[i].symbol_id == symbol_id ? 0 : -1;
        }
    }

    if (ensure_entry_entity_capacity(entry) != 0) {
        return -1;
    }

    if (ensure_entity_map_capacity(registry) != 0) {
        return -1;
    }

    entry->entities[entry->entity_count++] = entity_id;
    registry->entity_map[registry->entity_map_count++] = (EntitySymbolMapping){
        .entity_id = entity_id,
        .symbol_id = symbol_id
    };

    return 0;
}

int symbol_registry_lookup_entity(const SymbolRegistry* registry, EntityID entity_id, SymbolID symbol_id) {
    if (registry == NULL || entity_id == IR_INVALID_ID || symbol_id == SYMBOL_INVALID_ID) {
        return -1;
    }

    for (size_t i = 0; i < registry->entity_map_count; i++) {
        if (registry->entity_map[i].entity_id == entity_id &&
            registry->entity_map[i].symbol_id == symbol_id) {
            return 0;
        }
    }

    return -1;
}

int symbol_registry_find_symbol(const SymbolRegistry* registry, EntityID entity_id, SymbolID* out_symbol_id) {
    if (out_symbol_id != NULL) {
        *out_symbol_id = SYMBOL_INVALID_ID;
    }
    if (registry == NULL || entity_id == IR_INVALID_ID) {
        return -1;
    }

    for (size_t i = 0; i < registry->entity_map_count; i++) {
        if (registry->entity_map[i].entity_id == entity_id) {
            if (out_symbol_id != NULL) {
                *out_symbol_id = registry->entity_map[i].symbol_id;
            }
            return 0;
        }
    }

    return -1;
}

const SymbolEntry* symbol_registry_get(const SymbolRegistry* registry, SymbolID symbol_id) {
    return find_symbol_entry(registry, symbol_id);
}

size_t symbol_registry_count(const SymbolRegistry* registry) {
    if (registry == NULL) {
        return 0;
    }

    return registry->symbol_count;
}
