#ifndef EXPERIMENTS_PDG_PROTO_H
#define EXPERIMENTS_PDG_PROTO_H

#include "../../include/dfg/dfg.h"

typedef uint32_t PDGNodeID;
typedef uint32_t PDGEdgeID;

#define PDG_NODE_INVALID_ID ((PDGNodeID)0)
#define PDG_EDGE_INVALID_ID ((PDGEdgeID)0)

typedef enum {
    PDG_STATUS_INVALID = 0,
    PDG_STATUS_COMPLETE,
    PDG_STATUS_PARTIAL
} PDGAnalysisStatus;

typedef enum {
    PDG_NODE_INVALID = 0,
    PDG_NODE_OPERATION,
    PDG_NODE_ENTRY,
    PDG_NODE_CONTROL_PREDICATE,
    PDG_NODE_CONTROL_JUMP
} PDGNodeKind;

typedef enum {
    PDG_EDGE_INVALID = 0,
    PDG_EDGE_DATA_FLOW,
    PDG_EDGE_MEMORY_DEP,
    PDG_EDGE_CONTROL_DEP,
    PDG_EDGE_UNKNOWN
} PDGEdgeKind;

typedef struct {
    PDGNodeID id;
    PDGNodeKind kind;
    DFGNodeID dfg_node_id;          /* Same ID as the source DFG node for operation nodes */
    DFGOperation operation;
    EntityID ir_entity_id;
    EntityID variable_id;
    MemoryLocationID mem_loc_id;
    BasicBlockID block_id;
    TypeID type_id;

    PDGEdgeID* incoming_edges;
    size_t incoming_count;
    size_t incoming_capacity;
    PDGEdgeID* outgoing_edges;
    size_t outgoing_count;
    size_t outgoing_capacity;
} PDGNode;

typedef struct {
    PDGEdgeID id;
    PDGNodeID source;
    PDGNodeID target;
    PDGEdgeKind kind;

    DFGArcID dfg_arc_id;            /* Nonzero for copied DFG dependencies */
    DFGCertainty data_certainty;
    bool has_operand_index;
    uint32_t operand_index;
    bool is_callee_target;
    EntityID variable_id;
    MemoryLocationID mem_loc_id;
    DFGAliasKind alias_kind;
    BasicBlockID cfg_pred_block_id;
    CFGEdgeID cfg_pred_edge_id;

    CFGEdgeID control_cfg_edge_id;  /* Nonzero for CFG-derived control dependencies */
    EdgeType control_edge_type;
    EntityID control_trigger_id;
    CFGEdgeCertainty control_certainty;
    bool is_entry_control;
} PDGEdge;

typedef struct PDG {
    EntityID function_id;
    CfgID cfg_id;
    DfgID dfg_id;
    PDGAnalysisStatus status;

    PDGNode* nodes;
    size_t node_count;
    size_t node_capacity;
    size_t dfg_node_count;          /* Operation nodes occupy IDs [1, dfg_node_count] */

    PDGEdge* edges;
    size_t edge_count;
    size_t edge_capacity;

    PDGNodeID entry_node_id;
} PDG;

typedef enum {
    PDG_VALID_OK = 0,
    PDG_VALID_ERR_NULL,
    PDG_VALID_ERR_IDENTITY,
    PDG_VALID_ERR_ENDPOINT,
    PDG_VALID_ERR_ADJACENCY,
    PDG_VALID_ERR_DFG_MAPPING,
    PDG_VALID_ERR_DFG_EDGE,
    PDG_VALID_ERR_CFG_EDGE,
    PDG_VALID_ERR_IR_REFERENCE
} PDGValidationCode;

typedef struct {
    bool is_valid;
    PDGValidationCode code;
    PDGNodeID offending_node_id;
    PDGEdgeID offending_edge_id;
} PDGValidationResult;

/*
 * Build an operation-level PDG from matching intraprocedural CFG and DFGs.
 * DFG nodes retain their IDs; the PDG appends one entry node and any pure
 * predicate/jump nodes required by control-flow constructs.
 */
PDG* pdg_build_function(const IR* ir, const CFG* cfg, const DFG* dfg);
void pdg_destroy(PDG* pdg);

const PDGNode* pdg_get_node(const PDG* pdg, PDGNodeID node_id);
const PDGEdge* pdg_get_edge(const PDG* pdg, PDGEdgeID edge_id);
PDGNodeID pdg_get_node_for_dfg(const PDG* pdg, DFGNodeID dfg_node_id);
size_t pdg_node_count(const PDG* pdg);
size_t pdg_edge_count(const PDG* pdg);

int pdg_validate(
    const PDG* pdg,
    const IR* ir,
    const CFG* cfg,
    const DFG* dfg,
    PDGValidationResult* out_result
);

#endif
