#ifndef IR_BASE_H
#define IR_BASE_H

#include <stdint.h>
#include <stddef.h>
#include "ir_types.h"

typedef uint64_t EntityID;
typedef uint32_t FileID;
typedef uint64_t EdgeID;
typedef uint32_t RepoID;

#define IR_INVALID_ID       ((EntityID)0)
#define IR_INVALID_FILE_ID  ((FileID)0)
#define IR_INVALID_EDGE_ID  ((EdgeID)0)
#define IR_INVALID_REPO_ID  ((RepoID)0)
#define IR_DEFAULT_REPO_ID  ((RepoID)1)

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
    RES_UNCHECKED = 0,          /* Not yet checked by reconciliation / reference resolution */
    RES_INTERNAL,               /* Resolved to an internal IR entity definition/declaration */
    RES_EXTERNAL,               /* Checked: no eligible in-scope provider found (confirmed external/unresolved) */
    RES_AMBIGUOUS               /* Checked: multiple competing in-scope providers matched (no arbitrary target) */
} ResolutionState;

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

typedef enum {
  IR_ROLE_INVALID = 0,
  IR_ROLE_NONE = 1,          /* Ordinary sequential item / declaration / member */
  IR_ROLE_INIT,              /* Variable initializer or for-loop initializer clause */
  IR_ROLE_CONDITION,         /* if / while / do-while / for / switch / ternary condition */
  IR_ROLE_UPDATE,            /* for-loop increment / update clause */
  IR_ROLE_BODY,              /* loop, switch, or label body */
  IR_ROLE_THEN,              /* if or ternary true-branch (consequence) */
  IR_ROLE_ELSE,              /* if or ternary false-branch (alternative) */
  IR_ROLE_CASE_VALUE,        /* switch case constant expression */
  IR_ROLE_RETURN_VALUE,      /* return value expression */
  IR_ROLE_LHS,               /* Assignment, binary, or subscript left/base operand (slot 0) */
  IR_ROLE_RHS,               /* Assignment, binary, or subscript right/index operand (slot 1) */
  IR_ROLE_OPERAND,           /* Prefix unary or cast operand */
  IR_ROLE_POSTFIX_OPERAND,   /* Postfix ++ / -- operand */
  IR_ROLE_CALLEE,            /* Function-call target expression */
  IR_ROLE_ARG,               /* Ordered call argument or initializer-list element */
  IR_ROLE_MEMBER_BASE,       /* Direct struct/union `.` base expression */
  IR_ROLE_DEREF_BASE,        /* Indirect pointer `->` base expression */
  IR_ROLE_UNKNOWN            /* Unestablished / error-recovery role */

} IRChildRole;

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
