#include "ir_entity.h"

#include <stdlib.h>
#include <string.h>

/*
 * Initial allocation capacity for a newly created ExtensionSet
 */
#define EXTENSION_SET_INITIAL_CAPACITY 2

/*
 * ============================================================================
 * Entity Initialization & Source Range Operations
 * ============================================================================
 */

void ir_entity_init(
    IREntity* entity,
    EntityID id,
    IRType type,
    const char* name,
    EntityID parent_id,
    SourceRange source_range,
    IRProvenance provenance,
    IRStatus status
) {
    /* Defensive check: ensure destination pointer is valid */
    if (entity == NULL) {
        return;
    }

    /* Assign primary identity fields */
    entity->id = id;
    entity->type = type;
    entity->name = name;
    entity->parent_id = parent_id;

    /* Initialize tree pointers to sentinel value (IR_INVALID_ID == 0).
     * These will be linked when child entities are added to the IR container. */
    entity->first_child = IR_INVALID_ID;
    entity->next_sibling = IR_INVALID_ID;

    /* Validate half-open range bounds: [start_byte, end_byte)
     * In a valid half-open interval, start_byte cannot exceed end_byte. */
    if (source_range.start_byte > source_range.end_byte) {
        /* Clamp end_byte to start_byte to maintain half-open validity */
        source_range.end_byte = source_range.start_byte;
    }
    entity->source_range = source_range;

    /* Record frontend provenance and extraction status */
    entity->provenance = provenance;
    entity->status = status;

    /* Extensions start empty until explicitly attached */
    entity->extensions = NULL;
}

void ir_entity_set_source_range(IREntity* entity, SourceRange source_range) {
    if (entity == NULL) {
        return;
    }

    /* Half-open interval validation: [start_byte, end_byte) */
    if (source_range.start_byte > source_range.end_byte) {
        source_range.end_byte = source_range.start_byte;
    }

    entity->source_range = source_range;
}

SourceRange ir_entity_get_source_range(const IREntity* entity) {
    /* If entity is NULL, return a zeroed, invalid SourceRange */
    if (entity == NULL) {
        SourceRange empty = {
            .file_id = IR_INVALID_FILE_ID,
            .start_byte = 0,
            .end_byte = 0,
            .start_line = 0,
            .start_col = 0,
            .end_line = 0,
            .end_col = 0
        };
        return empty;
    }

    return entity->source_range;
}

/*
 * ============================================================================
 * ExtensionSet Lifecycle & Key-Value Operations
 * ============================================================================
 */

ExtensionSet* ir_extension_set_create(void) {
    ExtensionSet* set = (ExtensionSet*)malloc(sizeof(ExtensionSet));
    if (set == NULL) {
        return NULL; /* Out of memory */
    }

    set->entries = NULL;
    set->count = 0;
    set->capacity = 0;

    return set;
}

void ir_extension_set_destroy(ExtensionSet* set) {
    if (set == NULL) {
        return;
    }

    /* Note: ExtensionSet manages its own internal entry array.
     * The caller / IR arena manages the actual payload memory pointed to by 'data'. */
    if (set->entries != NULL) {
        free(set->entries);
        set->entries = NULL;
    }

    set->count = 0;
    set->capacity = 0;
    free(set);
}

int ir_extension_set_add(ExtensionSet* set, uint32_t extension_id, void* data) {
    if (set == NULL) {
        return -1; /* Invalid set pointer */
    }

    /* Check if an entry with this extension_id already exists.
     * If so, update its data payload in place. */
    for (size_t i = 0; i < set->count; i++) {
        if (set->entries[i].extension_id == extension_id) {
            set->entries[i].data = data;
            return 0; /* Updated existing extension */
        }
    }

    /* Entry does not exist yet. Check if array capacity needs to grow. */
    if (set->count == set->capacity) {
        size_t new_capacity = (set->capacity == 0)
            ? EXTENSION_SET_INITIAL_CAPACITY
            : set->capacity * 2;

        ExtensionEntry* new_entries = (ExtensionEntry*)realloc(
            set->entries,
            new_capacity * sizeof(ExtensionEntry)
        );

        if (new_entries == NULL) {
            return -1; /* Allocation failed, preserve existing entries */
        }

        set->entries = new_entries;
        set->capacity = new_capacity;
    }

    /* Append the new extension entry */
    set->entries[set->count].extension_id = extension_id;
    set->entries[set->count].data = data;
    set->count++;

    return 0; /* Successfully added */
}

void* ir_extension_set_get(const ExtensionSet* set, uint32_t extension_id) {
    if (set == NULL || set->entries == NULL) {
        return NULL;
    }

    /* Linear search across active entries */
    for (size_t i = 0; i < set->count; i++) {
        if (set->entries[i].extension_id == extension_id) {
            return set->entries[i].data;
        }
    }

    return NULL; /* Extension ID not found in this set */
}

int ir_extension_set_remove(ExtensionSet* set, uint32_t extension_id) {
    if (set == NULL || set->count == 0 || set->entries == NULL) {
        return -1; /* Nothing to remove */
    }

    for (size_t i = 0; i < set->count; i++) {
        if (set->entries[i].extension_id == extension_id) {
            /* Fast O(1) removal: swap with the last element and decrement count.
             * Order of extensions does not matter. */
            size_t last_idx = set->count - 1;
            if (i != last_idx) {
                set->entries[i] = set->entries[last_idx];
            }
            set->count--;
            return 0; /* Successfully removed */
        }
    }

    return -1; /* Extension ID was not found */
}

/*
 * ============================================================================
 * Direct Entity Extension Helper Functions
 * ============================================================================
 * These convenience wrappers allow callers to attach, retrieve, or remove
 * extensions directly on an IREntity without having to manage the ExtensionSet
 * creation manually.
 */

int ir_entity_add_extension(IREntity* entity, uint32_t extension_id, void* data) {
    if (entity == NULL) {
        return -1;
    }

    /* Lazily initialize ExtensionSet upon first extension addition */
    if (entity->extensions == NULL) {
        entity->extensions = ir_extension_set_create();
        if (entity->extensions == NULL) {
            return -1; /* Memory allocation failure */
        }
    }

    return ir_extension_set_add(entity->extensions, extension_id, data);
}

void* ir_entity_get_extension(const IREntity* entity, uint32_t extension_id) {
    if (entity == NULL || entity->extensions == NULL) {
        return NULL;
    }

    return ir_extension_set_get(entity->extensions, extension_id);
}

int ir_entity_remove_extension(IREntity* entity, uint32_t extension_id) {
    if (entity == NULL || entity->extensions == NULL) {
        return -1;
    }

    return ir_extension_set_remove(entity->extensions, extension_id);
}
