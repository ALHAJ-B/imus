#include "../../include/ir_entity.h"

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
    entity->type_id = TYPE_INVALID_ID;
    entity->name = name;
    entity->parent_id = parent_id;
    entity->definition_id = IR_INVALID_ID;
    entity->resolution_state = RES_UNCHECKED;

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

    /* Semantic linkage and storage metadata start unknown until enriched by a frontend */
    entity->linkage = IR_LINKAGE_UNKNOWN;
    entity->storage_class = IR_STORAGE_UNKNOWN;
    entity->storage_duration = IR_DURATION_UNKNOWN;
    entity->role = IR_ROLE_UNKNOWN;

    /* Extensions start empty until explicitly attached */
    entity->extensions = NULL;

    /* Relation edges start empty until added via ir_add_edge */
    entity->relations.data = NULL;
    entity->relations.count = 0;
    entity->relations.capacity = 0;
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
 * Semantic Linkage & Storage Enrichment Operations
 * ============================================================================
 */

static int is_valid_linkage(IRLinkage linkage) {
    switch (linkage) {
        case IR_LINKAGE_NONE:
        case IR_LINKAGE_INTERNAL:
        case IR_LINKAGE_EXTERNAL:
        case IR_LINKAGE_UNKNOWN:
            return 1;
        case IR_LINKAGE_INVALID:
        default:
            return 0;
    }
}

static int is_valid_storage_class(IRStorageClass storage_class) {
    switch (storage_class) {
        case IR_STORAGE_NONE:
        case IR_STORAGE_AUTO:
        case IR_STORAGE_REGISTER:
        case IR_STORAGE_STATIC:
        case IR_STORAGE_EXTERN:
        case IR_STORAGE_TYPEDEF:
        case IR_STORAGE_THREAD_LOCAL:
        case IR_STORAGE_UNKNOWN:
            return 1;
        case IR_STORAGE_INVALID:
        default:
            return 0;
    }
}

static int is_valid_storage_duration(IRStorageDuration storage_duration) {
    switch (storage_duration) {
        case IR_DURATION_NONE:
        case IR_DURATION_AUTOMATIC:
        case IR_DURATION_STATIC:
        case IR_DURATION_THREAD:
        case IR_DURATION_UNKNOWN:
            return 1;
        case IR_DURATION_INVALID:
        default:
            return 0;
    }
}

int ir_entity_set_linkage(IREntity* entity, IRLinkage linkage) {
    if (entity == NULL || !is_valid_linkage(linkage)) {
        return -1;
    }

    entity->linkage = linkage;
    return 0;
}

IRLinkage ir_entity_get_linkage(const IREntity* entity) {
    if (entity == NULL) {
        return IR_LINKAGE_INVALID;
    }

    return entity->linkage;
}

int ir_entity_set_storage_class(IREntity* entity, IRStorageClass storage_class) {
    if (entity == NULL || !is_valid_storage_class(storage_class)) {
        return -1;
    }

    entity->storage_class = storage_class;
    return 0;
}

IRStorageClass ir_entity_get_storage_class(const IREntity* entity) {
    if (entity == NULL) {
        return IR_STORAGE_INVALID;
    }

    return entity->storage_class;
}

int ir_entity_set_storage_duration(IREntity* entity, IRStorageDuration storage_duration) {
    if (entity == NULL || !is_valid_storage_duration(storage_duration)) {
        return -1;
    }

    entity->storage_duration = storage_duration;
    return 0;
}

IRStorageDuration ir_entity_get_storage_duration(const IREntity* entity) {
    if (entity == NULL) {
        return IR_DURATION_INVALID;
    }

    return entity->storage_duration;
}

static int is_valid_child_role(IRChildRole role) {
    switch (role) {
        case IR_ROLE_NONE:
        case IR_ROLE_INIT:
        case IR_ROLE_CONDITION:
        case IR_ROLE_UPDATE:
        case IR_ROLE_BODY:
        case IR_ROLE_THEN:
        case IR_ROLE_ELSE:
        case IR_ROLE_CASE_VALUE:
        case IR_ROLE_RETURN_VALUE:
        case IR_ROLE_LHS:
        case IR_ROLE_RHS:
        case IR_ROLE_OPERAND:
        case IR_ROLE_POSTFIX_OPERAND:
        case IR_ROLE_CALLEE:
        case IR_ROLE_ARG:
        case IR_ROLE_MEMBER_BASE:
        case IR_ROLE_DEREF_BASE:
        case IR_ROLE_UNKNOWN:
            return 1;
        case IR_ROLE_INVALID:
        default:
            return 0;
    }
}

int ir_entity_set_role(IREntity* entity, IRChildRole role) {
    if (entity == NULL || !is_valid_child_role(role)) {
        return -1;
    }

    entity->role = role;
    return 0;
}

IRChildRole ir_entity_get_role(const IREntity* entity) {
    if (entity == NULL) {
        return IR_ROLE_INVALID;
    }

    return entity->role;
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
