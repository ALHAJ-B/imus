#ifndef IR_ENTITY_H
#define IR_ENTITY_H

#include <stdint.h>
#include <stddef.h>
#include "ir_types.h"

typedef uint64_t EntityID;
typedef uint32_t FileID;

#define IR_INVALID_ID       ((EntityID)0)
#define IR_INVALID_FILE_ID  ((FileID)0)

typedef struct ExtensionSet ExtensionSet;

typedef struct {
  uint32_t extension_id;
  void* data;
} ExtensionEntry;

struct ExtensionSet{
  ExtensionEntry* entries;
  size_t count;
  size_t capacity;
};

typedef struct {
    FileID file_id;
    uint64_t start_byte;
    uint64_t end_byte;
    uint32_t start_line;
    uint32_t start_col;
    uint32_t end_line;
    uint32_t end_col;
} SourceRange;

typedef enum {
    IR_PROV_UNKNOWN = 0,
    IR_PROV_TREE_SITTER,
    IR_PROV_CLANG
} IRProvenance;

typedef enum {
    IR_STATUS_VALID = 0,
    IR_STATUS_PARTIAL,          /* Extracted from code with syntax/semantic errors */
    IR_STATUS_ERROR_NODE        /* Parser error recovery node */
} IRStatus;

typedef struct {
    EntityID id;
    EntityID parent_id;
    EntityID first_child;       /* Left-child: first child in containment tree */
    EntityID next_sibling;      /* Right-sibling: next sibling under same parent */
    IRType type;
    const char* name;           /* Entity identifier / symbol name (NULL if anonymous) */
    SourceRange source_range;
    IRProvenance provenance;    /* Which frontend extracted this entity */
    IRStatus status;            /* Parse fidelity / error status */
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
