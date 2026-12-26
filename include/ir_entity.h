#ifndef IR_ENTITY_H
#define IR_ENTITY_H

#include <stdint.h>
#include <stddef.h>
#include "ir_base.h"
#include "ir_types.h"
#include "type_node.h"

typedef struct {
    EntityID id;
    EntityID parent_id;
    EntityID first_child;       /* Left-child: first child in containment tree */
    EntityID next_sibling;      /* Right-sibling: next sibling under same parent */
    EntityID definition_id;
    ResolutionState resolution_state; /* Explicit 3-state resolution stamp */
    IREdgeArray relations;           /* a dynamic array showing realtions between entities*/
    IRType type;
    TypeID type_id;                  /* Interned declared type; canonical form is in TypeTable */
    const char* name;           /* Entity identifier / symbol name (NULL if anonymous) */
    SourceRange source_range;
    IRProvenance provenance;    /* Which frontend extracted this entity */
    IRStatus status;            /* Parse fidelity / error status */
    IRLinkage linkage;
    IRStorageClass storage_class;
    IRStorageDuration storage_duration;
    IRChildRole role;           /* Structural clause role within parent construct */
    ExtensionSet* extensions;   /* Language-specific extensions */
} IREntity;

typedef IREntity IRentity;

/* Entity lifecycle and initialization */
void ir_entity_init(
    IREntity* entity,
    EntityID id,
    IRType type,
    const char* name,
    EntityID parent_id,
    SourceRange source_range,
    IRProvenance provenance,
    IRStatus status
);

void ir_entity_set_source_range(IREntity* entity, SourceRange source_range);
SourceRange ir_entity_get_source_range(const IREntity* entity);

/* Semantic linkage and storage enrichment (separate from core entity creation) */
int ir_entity_set_linkage(IREntity* entity, IRLinkage linkage);
IRLinkage ir_entity_get_linkage(const IREntity* entity);

int ir_entity_set_storage_class(IREntity* entity, IRStorageClass storage_class);
IRStorageClass ir_entity_get_storage_class(const IREntity* entity);

int ir_entity_set_storage_duration(IREntity* entity, IRStorageDuration storage_duration);
IRStorageDuration ir_entity_get_storage_duration(const IREntity* entity);

int ir_entity_set_role(IREntity* entity, IRChildRole role);
IRChildRole ir_entity_get_role(const IREntity* entity);

/* Extension set operations */
ExtensionSet* ir_extension_set_create(void);
void ir_extension_set_destroy(ExtensionSet* set);
int ir_extension_set_add(ExtensionSet* set, uint32_t extension_id, void* data);
int ir_extension_set_remove(ExtensionSet* set, uint32_t extension_id);
void* ir_extension_set_get(const ExtensionSet* set, uint32_t extension_id);

/* Direct entity extension helpers */
int ir_entity_add_extension(IREntity* entity, uint32_t extension_id, void* data);
int ir_entity_remove_extension(IREntity* entity, uint32_t extension_id);
void* ir_entity_get_extension(const IREntity* entity, uint32_t extension_id);

#endif /* IR_ENTITY_H */
