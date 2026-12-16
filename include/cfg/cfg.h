#ifndef CFG_H
#define CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ir.h"

/*
 * ============================================================================
 * Control Flow Graph (CFG) Subsystem
 * ============================================================================
 * Independent intraprocedural execution-flow representation derived from Core IR.
 * Each IR_TYPE_FUNCTION_DEF owns its own CFG referencing Core IR entities by
 * EntityID without mutating or duplicating Core IR structures.
 */

typedef uint32_t BasicBlockID;
typedef uint32_t CfgID;
typedef uint32_t CFGEdgeID;

#define BB_INVALID_ID       ((BasicBlockID)0)
#define CFG_INVALID_ID      ((CfgID)0)
#define CFG_EDGE_INVALID_ID ((CFGEdgeID)0)

typedef enum {
    EDGE_INVALID = 0,
    EDGE_TRUE = 1,          /* Condition evaluated to true */
    EDGE_FALSE,             /* Condition evaluated to false */
    EDGE_UNCONDITIONAL,     /* Sequential fallthrough, break, continue, or goto */
    EDGE_SWITCH_CASE,       /* Transfers to a specific IR_TYPE_CASE_STMT (see trigger_id) */
    EDGE_SWITCH_DEFAULT,    /* Transfers to IR_TYPE_DEFAULT_STMT or post-switch exit */
    EDGE_BACK_EDGE,         /* Unconditional loop back-edge returning to loop header */
    EDGE_EXCEPTION,         /* Transfers control to an exception / non-local handler */
    EDGE_INDIRECT_BRANCH,   /* Transfers to a destination determined indirectly */
    EDGE_CALL,              /* Interprocedural transfer to a called function (reserved) */
    EDGE_RETURN,            /* Transfers control from a return statement to exit_block */
    EDGE_UNKNOWN            /* Unresolved or incomplete edge classification */
} EdgeType;

typedef enum {
    CFG_CERTAINTY_INVALID = 0,
    CFG_CERTAINTY_CONFIRMED = 1,    /* Statically established control transfer */
    CFG_CERTAINTY_POSSIBLE,         /* Conservative / potential control transfer */
    CFG_CERTAINTY_UNRESOLVED,       /* Target could not be resolved (target == BB_INVALID_ID) */
    CFG_CERTAINTY_UNKNOWN           /* Unestablished certainty */
} CFGEdgeCertainty;

typedef enum {
    CFG_STATUS_INVALID = 0,
    CFG_STATUS_UNANALYZED = 1,      /* Graph container allocated; construction not yet run */
    CFG_STATUS_COMPLETE,            /* Built from valid IR with all control transfers resolved */
    CFG_STATUS_PARTIAL,             /* Built from partial/error IR or contains unresolved jumps */
    CFG_STATUS_UNKNOWN
} CFGAnalysisStatus;

typedef enum {
    ABSTRACTION_INVALID = 0,
    ABSTRACTION_SOURCE = 1,
    ABSTRACTION_IR,
    ABSTRACTION_MACHINE,
    ABSTRACTION_UNKNOWN
} AbstractionLevel;

typedef enum {
    BB_KIND_INVALID = 0,
    BB_KIND_ENTRY = 1,      /* Synthetic single-entry sentinel block (0 incoming edges) */
    BB_KIND_NORMAL,         /* Sequential execution block referencing Core IR entities */
    BB_KIND_EXIT,           /* Synthetic single-exit sink block (0 outgoing edges) */
    BB_KIND_UNKNOWN
} BasicBlockKind;

typedef struct BasicBlock BasicBlock;

typedef struct {
    CFGEdgeID id;
    BasicBlockID source;
    BasicBlockID target;            /* Destination block, or BB_INVALID_ID when UNRESOLVED */
    EntityID trigger_id;            /* Branch condition, CASE/DEFAULT, or jump entity; IR_INVALID_ID if none */
    EdgeType type;
    CFGEdgeCertainty certainty;
    bool is_back_edge;              /* True for loop/cycle back-edges (including do-while EDGE_TRUE repeat) */
} CFGEdge;

struct BasicBlock {
    BasicBlockID id;
    BasicBlockKind kind;
    bool is_reachable;              /* Reachable from entry_block along directed CFG edges */

    EntityID* statements;           /* Ordered straight-line Core IR statement/expression EntityIDs */
    size_t statement_count;
    size_t statement_capacity;

    EntityID terminator_id;         /* Branching or jumping IREntity ending this block, or IR_INVALID_ID */

    CFGEdgeID* incoming_edges;      /* 1-based CFGEdgeIDs into CFG.edges (realloc-safe) */
    size_t incoming_count;
    size_t incoming_capacity;

    CFGEdgeID* outgoing_edges;      /* 1-based CFGEdgeIDs into CFG.edges (realloc-safe) */
    size_t outgoing_count;
    size_t outgoing_capacity;
};

typedef struct {
    CfgID id;
    EntityID function_id;           /* Owning IR_TYPE_FUNCTION_DEF in Core IR */
    AbstractionLevel abstraction;
    CFGAnalysisStatus status;

    BasicBlock* blocks;             /* Contiguous array indexed by (bb_id - 1) */
    size_t block_count;
    size_t block_capacity;

    CFGEdge* edges;                 /* Contiguous array indexed by (edge_id - 1) */
    size_t edge_count;
    size_t edge_capacity;

    BasicBlockID entry_block;       /* Synthetic single-entry block (BB_KIND_ENTRY) */
    BasicBlockID exit_block;        /* Synthetic single-exit block (BB_KIND_EXIT) */
} CFG;

typedef enum {
    CFG_VALID_OK = 0,
    CFG_VALID_ERR_NULL = 1,
    CFG_VALID_ERR_IDENTITY,
    CFG_VALID_ERR_ENTRY_EXIT,
    CFG_VALID_ERR_EDGE_ENDPOINT,
    CFG_VALID_ERR_ADJACENCY,
    CFG_VALID_ERR_IR_REFERENCE,
    CFG_VALID_ERR_TERMINATOR_SUCCESSOR,
    CFG_VALID_ERR_BRANCH_SUCCESSORS
} CFGValidationCode;

typedef struct {
    bool is_valid;
    CFGValidationCode code;
    BasicBlockID offending_block_id;
    CFGEdgeID offending_edge_id;
    size_t unreachable_block_count;
    size_t unresolved_edge_count;
} CFGValidationResult;

typedef struct CFGTable CFGTable;

/*
 * ============================================================================
 * Standalone Intraprocedural CFG Construction & Queries
 * ============================================================================
 */

/*
 * Construct an intraprocedural CFG for a single IR_TYPE_FUNCTION_DEF entity.
 * Returns a heap-allocated CFG owned by the caller, or NULL on invalid input / OOM.
 */
CFG* cfg_build_function(const IR* ir, EntityID function_id);
void cfg_destroy(CFG* cfg);

/* O(1) element lookup */
const BasicBlock* cfg_get_block(const CFG* cfg, BasicBlockID block_id);
const CFGEdge* cfg_get_edge(const CFG* cfg, CFGEdgeID edge_id);
size_t cfg_block_count(const CFG* cfg);
size_t cfg_edge_count(const CFG* cfg);

/* Recompute forward reachability from entry_block and back-edge cycle markers */
int cfg_compute_reachability(CFG* cfg);

/*
 * Validate structural invariants of a constructed CFG (and IR entity consistency
 * when `ir != NULL`). Returns 0 when structurally valid, -1 on invariant violation.
 */
int cfg_validate(const CFG* cfg, const IR* ir, CFGValidationResult* out_result);

/*
 * Return-path analysis helper:
 * Returns true if any reachable execution path can reach exit_block without
 * executing an explicit IR_TYPE_RETURN_STMT (e.g. falling off the end of the body).
 */
bool cfg_has_unreturned_exit_path(const CFG* cfg);

/*
 * ============================================================================
 * CFG–DFG / PDG Integration Contract Helpers
 * ============================================================================
 */

/*
 * Locate the BasicBlockID containing `entity_id` (as statement, terminator, or — when
 * `ir != NULL` — a nested sub-expression / initializer / return expression inside a
 * statement). Returns BB_INVALID_ID if not found.
 */
BasicBlockID cfg_find_block_for_entity(const CFG* cfg, const IR* ir, EntityID entity_id);

/* Predecessor & successor iteration for DFG phi-node path association and dataflow passes */
size_t cfg_block_predecessor_count(const CFG* cfg, BasicBlockID block_id);
BasicBlockID cfg_block_get_predecessor(
    const CFG* cfg,
    BasicBlockID block_id,
    size_t index,
    CFGEdgeID* out_edge_id
);

size_t cfg_block_successor_count(const CFG* cfg, BasicBlockID block_id);
BasicBlockID cfg_block_get_successor(
    const CFG* cfg,
    BasicBlockID block_id,
    size_t index,
    CFGEdgeID* out_edge_id
);

/*
 * ============================================================================
 * Multi-Function CFG Table (Repository / Translation-Unit Collection)
 * ============================================================================
 */

CFGTable* cfg_table_create(void);
void cfg_table_destroy(CFGTable* table);

/* Build and register a CFG for one function definition; idempotent per function_id */
CfgID cfg_table_build_function(CFGTable* table, const IR* ir, EntityID function_id);

/*
 * Build CFGs for every IR_TYPE_FUNCTION_DEF present in `ir`.
 * Returns the number of function CFGs built, or -1 on invalid arguments / OOM.
 */
int cfg_table_build_from_ir(CFGTable* table, const IR* ir);

const CFG* cfg_table_get(const CFGTable* table, CfgID cfg_id);
const CFG* cfg_table_get_for_function(const CFGTable* table, EntityID function_id);
size_t cfg_table_count(const CFGTable* table);

#endif /* CFG_H */
