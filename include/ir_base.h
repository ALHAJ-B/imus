#ifndef IR_BASE_H
#define IR_BASE_H

#include <stdint.h>
#include <stddef.h>
#include "ir_types.h"

typedef uint64_t EntityID;
typedef uint32_t FileID;
typedef uint64_t EdgeID;

#define IR_INVALID_ID       ((EntityID)0)
#define IR_INVALID_FILE_ID  ((FileID)0)
#define IR_INVALID_EDGE_ID  ((EdgeID)0)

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

typedef enum {        
  IR_EDGE_INVALID= 0,
  IR_EDGE_CALL,
  IR_EDGE_DATA_DEPENDENCY,
  IR_EDGE_TYPE_REFERENCE,
  IR_EDGE_KIND_COUNT
} IREdgeKind;

typedef enum {
  IR_LINKAGE_INVALID = 0,
  IR_LINKAGE_NONE = 1,
  IR_LINKAGE_INTERNAL,
  IR_LINKAGE_EXTERNAL,
  IR_LINKAGE_UNKNOWN

} IRLinkage;

typedef enum {
  IR_STORAGE_INVALID = 0,
  IR_STORAGE_NONE = 1,
  IR_STORAGE_AUTO,
  IR_STORAGE_REGISTER,
  IR_STORAGE_STATIC,
  IR_STORAGE_EXTERN,
  IR_STORAGE_TYPEDEF,
  IR_STORAGE_THREAD_LOCAL,
  IR_STORAGE_UNKNOWN

} IRStorageClass;

typedef enum {
  IR_DURATION_INVALID = 0,
  IR_DURATION_NONE = 1,
  IR_DURATION_AUTOMATIC,
  IR_DURATION_STATIC,
  IR_DURATION_THREAD,
  IR_DURATION_UNKNOWN

} IRStorageDuration;

typedef struct{
  EdgeID id;
  EntityID source_id;
  EntityID target_id;
  IREdgeKind kind;
  SourceRange source_range;
} IREdge;

typedef struct{
  IREdge* data;
  size_t count;
  size_t capacity;
} IREdgeArray;

#endif
