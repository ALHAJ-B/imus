#ifndef DFG_H
#define DFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ir.h"
#include "../cfg/cfg.h"

/*
 * ============================================================================
 * Data Flow Graph (DFG) Subsystem — V1 Architecture
 * ============================================================================
 * Independent intraprocedural data-flow representation derived from Core IR
 * and cooperating with CFG. Each IR_TYPE_FUNCTION_DEF owns its own DFG without
 * mutating or duplicating Core IR entities.
 */

typedef uint32_t DfgID;
typedef uint32_t DFGNodeID;
typedef uint32_t DFGArcID;
typedef DFGArcID DFGEdgeID;
typedef uint32_t MemoryLocationID;

#define DFG_INVALID_ID      ((DfgID)0)
#define DFG_NODE_INVALID_ID ((DFGNodeID)0)
#define DFG_ARC_INVALID_ID  ((DFGArcID)0)
#define DFG_EDGE_INVALID_ID ((DFGEdgeID)0)
#define MEM_LOC_INVALID_ID  ((MemoryLocationID)0)

typedef enum {
    DFG_STATUS_INVALID = 0,
    DFG_STATUS_UNANALYZED = 1,      /* Container allocated; analysis not yet performed */
    DFG_STATUS_COMPLETE,            /* Constructed from valid IR with resolved bindings */
    DFG_STATUS_PARTIAL,             /* Constructed conservatively with unresolved/error info */
    DFG_STATUS_UNKNOWN
} DFGAnalysisStatus;

/*
 * DFG Node Categories (operation-as-result model; no standalone value nodes in V1)
 */
typedef enum {
    DFG_OP_INVALID = 0,

    /* Variable & parameter definitions */
    DFG_OP_PARAM_DEF = 1,           /* Entry definition for a non-memory-tracked parameter */
    DFG_OP_INIT,                    /* Variable declaration with initializer (`int x = 10;`) */
    DFG_OP_ASSIGN,                  /* Assignment / reassignment (`x = 20;`, `x += 5;`, `x++`) */
    DFG_OP_UNINIT_DEF,              /* Uninitialized automatic variable definition reached by a use */

    /* Decomposed value-producing computations */
    DFG_OP_LITERAL,                 /* Constant literal value */
    DFG_OP_SIZEOF,                  /* Compile-time sizeof / _Alignof constant (unevaluated operand) */
    DFG_OP_UNARY,                   /* Unary computation (`-x`, `!x`, `~x`, `+x`, inc/dec value) */
    DFG_OP_BINARY,                  /* Binary computation (`a + b`, `x * x`, `a < b`, `,`) */
    DFG_OP_CAST,                    /* Explicit type cast computation */
    DFG_OP_CONDITIONAL,             /* Ternary conditional computation (`c ? a : b`) */
    DFG_OP_INIT_LIST,               /* Aggregate initializer list computation */
    DFG_OP_ADDRESS_OF,              /* Address-producing operation (`&x`, `&s.f`, `&a[i]`) */

    /* Control-flow merge */
    DFG_OP_PHI,                     /* Independent merge node joining definitions across CFG paths */

    /* Explicit memory state & accesses */
    DFG_OP_MEM_ENTRY,               /* Initial live-in memory definition at function entry */
    DFG_OP_LOAD,                    /* Explicit memory read (`*p`, `s.f`, `p->f`, `a[i]`, escaped var) */
    DFG_OP_STORE,                   /* Explicit memory write (`*p = v`, `s.f = v`, escaped var write) */

    /* Function boundaries & references */
    DFG_OP_CALL,                    /* Single composite call-site boundary (args, return, mem effects) */
    DFG_OP_FUNC_REF,                /* Function referenced as a value (`&handler`), NOT a call */
    DFG_OP_RETURN,                  /* Function return value consumption event (`return expr;`) */

    DFG_OP_UNKNOWN,                 /* Unestablished or error-recovery operation */
    DFG_OP_CONDITION                /* Direct variable value consumed by a branch condition */
} DFGOperation;

typedef enum {
    DFG_EDGE_INVALID = 0,
    DFG_EDGE_DATA_FLOW = 1,         /* Value / definition dependency between operations */
    DFG_EDGE_MEMORY_DEP,            /* Memory-state dependency between memory writes and reads/writes */
    DFG_EDGE_UNKNOWN
} DFGEdgeKind;

typedef enum {
    DFG_CERTAINTY_INVALID = 0,
    DFG_CERTAINTY_CONFIRMED = 1,    /* Definite / statically established dependency */
    DFG_CERTAINTY_POSSIBLE,         /* Possible dependency (conditional branch or may-alias) */
    DFG_CERTAINTY_UNKNOWN           /* Unresolved / conservative dependency */
} DFGCertainty;

typedef enum {
    MEM_LOC_KIND_INVALID = 0,
    MEM_LOC_STACK = 1,              /* Address-taken local or stack aggregate/array object */
    MEM_LOC_GLOBAL,                 /* Global variable or static-duration local variable */
    MEM_LOC_HEAP,                   /* Abstract heap allocation site (`malloc`/`calloc`/`realloc`) */
    MEM_LOC_PARAM_POINTED,          /* Caller-accessible memory referenced by a pointer parameter */
    MEM_LOC_FIELD,                  /* Field sub-location derived from a base MemoryLocationID */
    MEM_LOC_ELEMENT,                /* Array element sub-location derived from a base MemoryLocationID */
    MEM_LOC_UNKNOWN                 /* Unknown or insufficiently resolved memory location */
} MemoryLocKind;

typedef enum {
    DFG_ALIAS_INVALID = 0,
    DFG_ALIAS_NONE = 1,             /* Known to identify disjoint memory locations */
    DFG_ALIAS_MUST,                 /* Known to identify the exact same concrete location */
    DFG_ALIAS_MAY,                  /* Might identify overlapping/same memory location */
    DFG_ALIAS_UNKNOWN               /* Alias relationship cannot be established */
} DFGAliasKind;

typedef struct {
    MemoryLocationID id;
    MemoryLocKind kind;
    EntityID base_entity_id;        /* Variable/parameter/call IR entity, or IR_INVALID_ID */
    MemoryLocationID parent_loc_id; /* Enclosing aggregate/array location for FIELD/ELEMENT, or 0 */
    const char* field_name;         /* Borrowed field name from Core IR for MEM_LOC_FIELD, or NULL */
    bool is_union_member;           /* True when MEM_LOC_FIELD belongs to a union (fields overlap) */
    bool has_const_index;           /* True when MEM_LOC_ELEMENT has a known constant index */
    int64_t const_index;
} MemoryLocation;

typedef struct DFGNode DFGNode;
typedef struct DFGArc DFGArc;
typedef DFGArc DFGEdge;

struct DFGArc {
    DFGArcID id;
    DFGNodeID source;               /* Producer / defining / memory-writing DFGNodeID */
    DFGNodeID target;               /* Consumer / using / memory-reading DFGNodeID */
    DFGEdgeKind kind;               /* DATA_FLOW vs. MEMORY_DEP */
    DFGCertainty certainty;         /* CONFIRMED, POSSIBLE, or UNKNOWN */

    bool has_operand_index;         /* True when 0-based operand_index applies */
    uint32_t operand_index;         /* 0-based operand/argument position (0 = LHS / arg 0, 1 = RHS / arg 1) */
    bool is_callee_target;          /* True when supplying the function-pointer target of an indirect CALL */

    EntityID variable_id;           /* Direct-tracked variable EntityID, or IR_INVALID_ID */
    MemoryLocationID mem_loc_id;    /* Affected MemoryLocationID on MEMORY_DEP edges, or MEM_LOC_INVALID_ID */
    DFGAliasKind alias_kind;        /* MUST / MAY / UNKNOWN on MEMORY_DEP edges; DFG_ALIAS_NONE on DATA_FLOW */

    BasicBlockID cfg_pred_block_id; /* CFG predecessor block for PHI inputs; BB_INVALID_ID otherwise */
    CFGEdgeID cfg_pred_edge_id;     /* CFG incoming edge for PHI inputs; CFG_EDGE_INVALID_ID otherwise */
};

struct DFGNode {
    DFGNodeID id;
    DFGOperation op;

    EntityID ir_entity_id;          /* Originating Core IR entity (decl, expr, call, return, etc.) */
    EntityID variable_id;           /* Defined/referenced variable or function EntityID, or IR_INVALID_ID */
    MemoryLocationID mem_loc_id;    /* Primary MemoryLocationID for MEM_ENTRY/LOAD/STORE/ADDRESS_OF, or 0 */
    BasicBlockID block_id;          /* Hosting CFG BasicBlockID, or BB_INVALID_ID */
    TypeID type_id;                 /* Value TypeID in TypeTable, or TYPE_INVALID_ID */

    DFGArcID* incoming_arcs;        /* 1-based DFGArcIDs into DFG.arcs (realloc-safe) */
    size_t incoming_count;
    size_t incoming_capacity;

    DFGArcID* outgoing_arcs;        /* 1-based DFGArcIDs into DFG.arcs (realloc-safe) */
    size_t outgoing_count;
    size_t outgoing_capacity;
};

typedef struct {
    DfgID id;
    EntityID function_id;           /* Owning IR_TYPE_FUNCTION_DEF in Core IR */
    CfgID cfg_id;                   /* Cooperating CFG identity, or CFG_INVALID_ID */
    DFGAnalysisStatus status;

    DFGNode* nodes;                 /* Contiguous array indexed by (node_id - 1) */
    size_t node_count;
    size_t node_capacity;

    DFGArc* arcs;                   /* Contiguous array indexed by (arc_id - 1) */
    size_t arc_count;
    size_t arc_capacity;

    MemoryLocation* locations;      /* Contiguous array indexed by (mem_loc_id - 1) */
    size_t location_count;
    size_t location_capacity;

    MemoryLocationID unknown_loc_id;/* Shared MEM_LOC_UNKNOWN location (allocated on demand) */
} DFG;

typedef enum {
    DFG_VALID_OK = 0,
    DFG_VALID_ERR_NULL = 1,
    DFG_VALID_ERR_IDENTITY,
    DFG_VALID_ERR_ENDPOINT,
    DFG_VALID_ERR_ADJACENCY,
    DFG_VALID_ERR_IR_REFERENCE,
    DFG_VALID_ERR_MEM_LOCATION,
    DFG_VALID_ERR_PHI_PREDECESSOR
} DFGValidationCode;

typedef struct {
    bool is_valid;
    DFGValidationCode code;
    DFGNodeID offending_node_id;
    DFGArcID offending_arc_id;
    size_t unconfirmed_arc_count;
} DFGValidationResult;

typedef struct DFGTable DFGTable;

/*
 * ============================================================================
 * Standalone Intraprocedural DFG Construction & Queries
 * ============================================================================
 */

/*
 * Construct an intraprocedural DFG for a single IR_TYPE_FUNCTION_DEF entity.
 * - If `cfg` is non-NULL, uses `cfg` directly for BasicBlock placement, PHI merges,
 *   and reaching memory definitions (`cfg->function_id` must equal `function_id`).
 * - If `cfg` is NULL, builds a temporary intraprocedural CFG internally.
 * Returns a heap-allocated DFG owned by the caller, or NULL on invalid input / OOM.
 */
DFG* dfg_build_function(const IR* ir, EntityID function_id, const CFG* cfg);
void dfg_destroy(DFG* dfg);

/* O(1) element lookup */
const DFGNode* dfg_get_node(const DFG* dfg, DFGNodeID node_id);
const DFGArc* dfg_get_arc(const DFG* dfg, DFGArcID arc_id);
const MemoryLocation* dfg_get_memory_location(const DFG* dfg, MemoryLocationID loc_id);

size_t dfg_node_count(const DFG* dfg);
size_t dfg_arc_count(const DFG* dfg);
size_t dfg_memory_location_count(const DFG* dfg);

/* Query whether a local/parameter variable was classified for abstract memory tracking */
bool dfg_is_variable_memory_tracked(const DFG* dfg, EntityID variable_id);

/* Query the alias relationship between two abstract memory locations */
DFGAliasKind dfg_query_alias(const DFG* dfg, MemoryLocationID loc_a, MemoryLocationID loc_b);

/* Validate structural, adjacency, memory-location, PHI, and IR-reference invariants */
int dfg_validate(const DFG* dfg, const IR* ir, const CFG* cfg, DFGValidationResult* out_result);

/*
 * ============================================================================
 * Multi-Function DFG Table
 * ============================================================================
 */

DFGTable* dfg_table_create(void);
void dfg_table_destroy(DFGTable* table);

DfgID dfg_table_build_function(
    DFGTable* table,
    const IR* ir,
    EntityID function_id,
    const CFG* cfg
);

int dfg_table_build_from_ir(
    DFGTable* table,
    const IR* ir,
    const CFGTable* cfg_table
);

const DFG* dfg_table_get(const DFGTable* table, DfgID dfg_id);
const DFG* dfg_table_get_for_function(const DFGTable* table, EntityID function_id);
size_t dfg_table_count(const DFGTable* table);

#endif /* DFG_H */
