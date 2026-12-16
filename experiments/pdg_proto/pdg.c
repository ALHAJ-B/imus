#include "pdg.h"

#include <stdlib.h>
#include <string.h>

#define PDG_INITIAL_NODE_CAPACITY 32
#define PDG_INITIAL_EDGE_CAPACITY 48
#define PDG_INITIAL_ADJ_CAPACITY 4

typedef struct {
    size_t block_count;
    size_t matrix_size;
    bool* reachable;
    bool* reaches_exit;
    bool* postdominates;
    BasicBlockID* immediate_postdominator;
    bool has_nonterminating_region;
} PostDominators;

static bool checked_grow_capacity(size_t current, size_t needed, size_t element_size, size_t* out) {
    size_t capacity = current == 0 ? 1 : current;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            return false;
        }
        capacity *= 2;
    }
    if (capacity > SIZE_MAX / element_size) {
        return false;
    }
    *out = capacity;
    return true;
}

static int ensure_node_capacity(PDG* pdg, size_t needed) {
    if (needed <= pdg->node_capacity) {
        return 0;
    }
    size_t capacity;
    if (!checked_grow_capacity(
            pdg->node_capacity == 0 ? PDG_INITIAL_NODE_CAPACITY : pdg->node_capacity,
            needed,
            sizeof(PDGNode),
            &capacity)) {
        return -1;
    }
    PDGNode* nodes = (PDGNode*)realloc(pdg->nodes, capacity * sizeof(PDGNode));
    if (nodes == NULL) {
        return -1;
    }
    pdg->nodes = nodes;
    pdg->node_capacity = capacity;
    return 0;
}

static int ensure_edge_capacity(PDG* pdg, size_t needed) {
    if (needed <= pdg->edge_capacity) {
        return 0;
    }
    size_t capacity;
    if (!checked_grow_capacity(
            pdg->edge_capacity == 0 ? PDG_INITIAL_EDGE_CAPACITY : pdg->edge_capacity,
            needed,
            sizeof(PDGEdge),
            &capacity)) {
        return -1;
    }
    PDGEdge* edges = (PDGEdge*)realloc(pdg->edges, capacity * sizeof(PDGEdge));
    if (edges == NULL) {
        return -1;
    }
    pdg->edges = edges;
    pdg->edge_capacity = capacity;
    return 0;
}

static int ensure_adjacency_capacity(PDGEdgeID** edges, size_t* capacity, size_t needed) {
    if (needed <= *capacity) {
        return 0;
    }
    size_t new_capacity;
    if (!checked_grow_capacity(
            *capacity == 0 ? PDG_INITIAL_ADJ_CAPACITY : *capacity,
            needed,
            sizeof(PDGEdgeID),
            &new_capacity)) {
        return -1;
    }
    PDGEdgeID* grown = (PDGEdgeID*)realloc(*edges, new_capacity * sizeof(PDGEdgeID));
    if (grown == NULL) {
        return -1;
    }
    *edges = grown;
    *capacity = new_capacity;
    return 0;
}

static PDGNodeID append_node(
    PDG* pdg,
    PDGNodeKind kind,
    DFGNodeID dfg_node_id,
    DFGOperation operation,
    EntityID ir_entity_id,
    EntityID variable_id,
    MemoryLocationID mem_loc_id,
    BasicBlockID block_id,
    TypeID type_id
) {
    if (pdg == NULL || pdg->node_count >= UINT32_MAX ||
        ensure_node_capacity(pdg, pdg->node_count + 1) != 0) {
        return PDG_NODE_INVALID_ID;
    }

    PDGNodeID id = (PDGNodeID)(pdg->node_count + 1);
    PDGNode* node = &pdg->nodes[pdg->node_count++];
    memset(node, 0, sizeof(*node));
    node->id = id;
    node->kind = kind;
    node->dfg_node_id = dfg_node_id;
    node->operation = operation;
    node->ir_entity_id = ir_entity_id;
    node->variable_id = variable_id;
    node->mem_loc_id = mem_loc_id;
    node->block_id = block_id;
    node->type_id = type_id;
    return id;
}

static int append_edge(PDG* pdg, PDGEdge edge) {
    if (pdg == NULL || edge.source == PDG_NODE_INVALID_ID ||
        edge.target == PDG_NODE_INVALID_ID ||
        (size_t)edge.source > pdg->node_count ||
        (size_t)edge.target > pdg->node_count ||
        pdg->edge_count >= UINT32_MAX ||
        ensure_edge_capacity(pdg, pdg->edge_count + 1) != 0) {
        return -1;
    }

    PDGNode* source = &pdg->nodes[edge.source - 1];
    PDGNode* target = &pdg->nodes[edge.target - 1];
    if (ensure_adjacency_capacity(
            &source->outgoing_edges,
            &source->outgoing_capacity,
            source->outgoing_count + 1) != 0 ||
        ensure_adjacency_capacity(
            &target->incoming_edges,
            &target->incoming_capacity,
            target->incoming_count + 1) != 0) {
        return -1;
    }

    edge.id = (PDGEdgeID)(pdg->edge_count + 1);
    pdg->edges[pdg->edge_count++] = edge;
    source->outgoing_edges[source->outgoing_count++] = edge.id;
    target->incoming_edges[target->incoming_count++] = edge.id;
    return 0;
}

static const PDGNode* get_node_internal(const PDG* pdg, PDGNodeID node_id) {
    if (pdg == NULL || node_id == PDG_NODE_INVALID_ID ||
        (size_t)node_id > pdg->node_count) {
        return NULL;
    }
    return &pdg->nodes[node_id - 1];
}

static bool has_edge_type(const CFGEdge* edge) {
    if (edge == NULL) {
        return false;
    }
    switch (edge->type) {
        case EDGE_TRUE:
        case EDGE_FALSE:
        case EDGE_SWITCH_CASE:
        case EDGE_SWITCH_DEFAULT:
        case EDGE_EXCEPTION:
        case EDGE_INDIRECT_BRANCH:
        case EDGE_UNKNOWN:
            return true;
        default:
            return false;
    }
}

static EntityID find_child_with_role(const IR* ir, EntityID parent_id, IRChildRole role) {
    EntityID child_id = ir_get_first_child(ir, parent_id);
    while (child_id != IR_INVALID_ID) {
        const IREntity* child = ir_get_entity_const(ir, child_id);
        if (child != NULL && child->role == role) {
            return child_id;
        }
        child_id = ir_get_next_sibling(ir, child_id);
    }
    return IR_INVALID_ID;
}

static EntityID branch_controller_entity(
    const IR* ir,
    const CFG* cfg,
    const BasicBlock* block
) {
    if (ir == NULL || cfg == NULL || block == NULL) {
        return IR_INVALID_ID;
    }

    EntityID terminator_id = block->terminator_id;
    const IREntity* terminator = ir_get_entity_const(ir, terminator_id);
    if (terminator == NULL) {
        return IR_INVALID_ID;
    }

    EntityID condition_id = find_child_with_role(ir, terminator_id, IR_ROLE_CONDITION);
    if (condition_id != IR_INVALID_ID) {
        return condition_id;
    }

    for (size_t i = 0; i < block->outgoing_count; i++) {
        const CFGEdge* edge = cfg_get_edge(cfg, block->outgoing_edges[i]);
        if (edge != NULL &&
            (edge->type == EDGE_TRUE || edge->type == EDGE_FALSE) &&
            edge->trigger_id != IR_INVALID_ID) {
            return edge->trigger_id;
        }
    }

    return terminator_id;
}

static PDGNodeID find_dfg_operation_for_entity(
    const DFG* dfg,
    EntityID entity_id,
    BasicBlockID block_id
) {
    if (dfg == NULL || entity_id == IR_INVALID_ID) {
        return PDG_NODE_INVALID_ID;
    }

    for (size_t i = dfg->node_count; i > 0; i--) {
        const DFGNode* node = &dfg->nodes[i - 1];
        if (node->ir_entity_id == entity_id && node->block_id == block_id) {
            return node->id;
        }
    }
    return PDG_NODE_INVALID_ID;
}

static bool is_jump_entity(IRType type) {
    return type == IR_TYPE_RETURN_STMT ||
           type == IR_TYPE_BREAK_STMT ||
           type == IR_TYPE_CONTINUE_STMT ||
           type == IR_TYPE_GOTO_STMT;
}

static int append_unrepresented_jumps(PDG* pdg, const IR* ir, const CFG* cfg, const DFG* dfg) {
    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* block = &cfg->blocks[i];
        EntityID entity_id = block->terminator_id;
        const IREntity* entity = ir_get_entity_const(ir, entity_id);
        if (entity == NULL || !is_jump_entity(entity->type) ||
            find_dfg_operation_for_entity(dfg, entity_id, block->id) != PDG_NODE_INVALID_ID) {
            continue;
        }
        if (append_node(
                pdg,
                PDG_NODE_CONTROL_JUMP,
                DFG_NODE_INVALID_ID,
                DFG_OP_INVALID,
                entity_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                block->id,
                entity->type_id) == PDG_NODE_INVALID_ID) {
            return -1;
        }
    }
    return 0;
}

static int append_branch_controllers(
    PDG* pdg,
    const IR* ir,
    const CFG* cfg,
    const DFG* dfg,
    PDGNodeID* out_controllers
) {
    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* block = &cfg->blocks[i];
        if (!block->is_reachable || block->outgoing_count < 2) {
            continue;
        }

        size_t branch_edge_count = 0;
        for (size_t j = 0; j < block->outgoing_count; j++) {
            const CFGEdge* edge = cfg_get_edge(cfg, block->outgoing_edges[j]);
            if (has_edge_type(edge)) {
                branch_edge_count++;
            }
        }
        if (branch_edge_count < 2) {
            continue;
        }

        EntityID controller_entity_id = branch_controller_entity(ir, cfg, block);
        PDGNodeID controller_id = find_dfg_operation_for_entity(
            dfg,
            controller_entity_id,
            block->id
        );
        if (controller_id == PDG_NODE_INVALID_ID) {
            const IREntity* entity = ir_get_entity_const(ir, controller_entity_id);
            controller_id = append_node(
                pdg,
                PDG_NODE_CONTROL_PREDICATE,
                DFG_NODE_INVALID_ID,
                DFG_OP_INVALID,
                controller_entity_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                block->id,
                entity != NULL ? entity->type_id : TYPE_INVALID_ID
            );
            if (controller_id == PDG_NODE_INVALID_ID) {
                return -1;
            }
            if (entity == NULL) {
                pdg->status = PDG_STATUS_PARTIAL;
            }
        }
        out_controllers[i] = controller_id;
    }
    return 0;
}

static int append_dfg_edges(PDG* pdg, const DFG* dfg) {
    for (size_t i = 0; i < dfg->arc_count; i++) {
        const DFGArc* arc = &dfg->arcs[i];
        PDGEdge edge;
        memset(&edge, 0, sizeof(edge));
        edge.source = arc->source;
        edge.target = arc->target;
        edge.kind = arc->kind == DFG_EDGE_DATA_FLOW
            ? PDG_EDGE_DATA_FLOW
            : arc->kind == DFG_EDGE_MEMORY_DEP
                ? PDG_EDGE_MEMORY_DEP
                : PDG_EDGE_UNKNOWN;
        edge.dfg_arc_id = arc->id;
        edge.data_certainty = arc->certainty;
        edge.has_operand_index = arc->has_operand_index;
        edge.operand_index = arc->operand_index;
        edge.is_callee_target = arc->is_callee_target;
        edge.variable_id = arc->variable_id;
        edge.mem_loc_id = arc->mem_loc_id;
        edge.alias_kind = arc->alias_kind;
        edge.cfg_pred_block_id = arc->cfg_pred_block_id;
        edge.cfg_pred_edge_id = arc->cfg_pred_edge_id;
        edge.control_certainty = CFG_CERTAINTY_INVALID;
        if (append_edge(pdg, edge) != 0) {
            return -1;
        }
    }
    return 0;
}

static int postdominators_init(const CFG* cfg, PostDominators* info) {
    if (cfg == NULL || info == NULL || cfg->block_count == 0 ||
        cfg->entry_block == BB_INVALID_ID || cfg->exit_block == BB_INVALID_ID) {
        return -1;
    }

    memset(info, 0, sizeof(*info));
    info->block_count = cfg->block_count;
    info->matrix_size = cfg->block_count + 1;
    size_t n = info->matrix_size;
    if (n > SIZE_MAX / n || n * n > SIZE_MAX / sizeof(bool) ||
        n > SIZE_MAX / sizeof(BasicBlockID)) {
        return -1;
    }

    info->reachable = (bool*)calloc(n, sizeof(bool));
    info->reaches_exit = (bool*)calloc(n, sizeof(bool));
    info->postdominates = (bool*)calloc(n * n, sizeof(bool));
    info->immediate_postdominator = (BasicBlockID*)calloc(n, sizeof(BasicBlockID));
    if (info->reachable == NULL || info->reaches_exit == NULL ||
        info->postdominates == NULL || info->immediate_postdominator == NULL) {
        return -1;
    }

    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* block = &cfg->blocks[i];
        info->reachable[i] = block->is_reachable;
    }
    if ((size_t)cfg->exit_block > cfg->block_count ||
        !info->reachable[cfg->exit_block - 1]) {
        return -1;
    }

    size_t exit_index = (size_t)cfg->exit_block - 1;
    info->reaches_exit[exit_index] = true;
    bool changed;
    do {
        changed = false;
        for (size_t i = 0; i < cfg->block_count; i++) {
            if (!info->reachable[i] || info->reaches_exit[i]) {
                continue;
            }
            const BasicBlock* block = &cfg->blocks[i];
            for (size_t j = 0; j < block->outgoing_count; j++) {
                const CFGEdge* edge = cfg_get_edge(cfg, block->outgoing_edges[j]);
                if (edge != NULL && edge->target != BB_INVALID_ID &&
                    (size_t)edge->target <= cfg->block_count &&
                    info->reaches_exit[edge->target - 1]) {
                    info->reaches_exit[i] = true;
                    changed = true;
                    break;
                }
            }
        }
    } while (changed);

    for (size_t i = 0; i < cfg->block_count; i++) {
        if (info->reachable[i] && !info->reaches_exit[i]) {
            info->has_nonterminating_region = true;
            break;
        }
    }

    size_t sink_index = cfg->block_count;
    info->postdominates[sink_index * n + sink_index] = true;
    for (size_t i = 0; i < cfg->block_count; i++) {
        if (!info->reachable[i]) {
            continue;
        }
        bool* row = &info->postdominates[i * n];
        if (i == exit_index || !info->reaches_exit[i]) {
            row[i] = true;
            continue;
        }
        for (size_t j = 0; j < cfg->block_count; j++) {
            if (info->reachable[j] && info->reaches_exit[j]) {
                row[j] = true;
            }
        }
        row[sink_index] = true;
    }

    do {
        changed = false;
        for (size_t i = 0; i < cfg->block_count; i++) {
            if (!info->reachable[i] || !info->reaches_exit[i] || i == exit_index) {
                continue;
            }
            const BasicBlock* block = &cfg->blocks[i];
            bool* row = &info->postdominates[i * n];
            bool* next = (bool*)calloc(n, sizeof(bool));
            if (next == NULL) {
                return -1;
            }

            bool has_successor = false;
            for (size_t j = 0; j < block->outgoing_count; j++) {
                const CFGEdge* edge = cfg_get_edge(cfg, block->outgoing_edges[j]);
                size_t successor_index = sink_index;
                if (edge != NULL && edge->target != BB_INVALID_ID &&
                    (size_t)edge->target <= cfg->block_count &&
                    info->reachable[edge->target - 1]) {
                    successor_index = (size_t)edge->target - 1;
                }
                const bool* successor_row = &info->postdominates[successor_index * n];
                if (!has_successor) {
                    memcpy(next, successor_row, n * sizeof(bool));
                    has_successor = true;
                } else {
                    for (size_t k = 0; k < n; k++) {
                        next[k] = next[k] && successor_row[k];
                    }
                }
            }
            if (!has_successor) {
                next[sink_index] = true;
            }
            next[i] = true;

            if (memcmp(row, next, n * sizeof(bool)) != 0) {
                memcpy(row, next, n * sizeof(bool));
                changed = true;
            }
            free(next);
        }
    } while (changed);

    for (size_t i = 0; i < cfg->block_count; i++) {
        if (!info->reachable[i] || !info->reaches_exit[i] || i == exit_index) {
            continue;
        }
        const bool* row = &info->postdominates[i * n];
        size_t immediate = SIZE_MAX;
        for (size_t candidate = 0; candidate < n; candidate++) {
            if (candidate == i || !row[candidate]) {
                continue;
            }
            bool is_immediate = true;
            for (size_t other = 0; other < n; other++) {
                if (other == i || other == candidate || !row[other]) {
                    continue;
                }
                if (!info->postdominates[candidate * n + other]) {
                    is_immediate = false;
                    break;
                }
            }
            if (is_immediate) {
                immediate = candidate;
                break;
            }
        }
        if (immediate < cfg->block_count) {
            info->immediate_postdominator[i] = (BasicBlockID)(immediate + 1);
        }
    }
    return 0;
}

static void postdominators_destroy(PostDominators* info) {
    if (info == NULL) {
        return;
    }
    free(info->reachable);
    free(info->reaches_exit);
    free(info->postdominates);
    free(info->immediate_postdominator);
    memset(info, 0, sizeof(*info));
}

static int append_entry_control_edges(PDG* pdg, const CFG* cfg) {
    const BasicBlock* entry = cfg_get_block(cfg, cfg->entry_block);
    if (entry == NULL) {
        return -1;
    }

    for (size_t successor_index = 0;
         successor_index <= entry->outgoing_count;
         successor_index++) {
        BasicBlockID block_id = cfg->entry_block;
        CFGEdgeID cfg_edge_id = CFG_EDGE_INVALID_ID;
        if (successor_index < entry->outgoing_count) {
            cfg_edge_id = entry->outgoing_edges[successor_index];
            const CFGEdge* cfg_edge = cfg_get_edge(cfg, cfg_edge_id);
            if (cfg_edge == NULL || cfg_edge->target == BB_INVALID_ID) {
                continue;
            }
            block_id = cfg_edge->target;
        }

        for (size_t node_index = 0; node_index < pdg->node_count; node_index++) {
            const PDGNode* node = &pdg->nodes[node_index];
            if (node->id == pdg->entry_node_id || node->block_id != block_id) {
                continue;
            }
            PDGEdge edge;
            memset(&edge, 0, sizeof(edge));
            edge.source = pdg->entry_node_id;
            edge.target = node->id;
            edge.kind = PDG_EDGE_CONTROL_DEP;
            edge.control_cfg_edge_id = cfg_edge_id;
            edge.control_edge_type = EDGE_UNCONDITIONAL;
            edge.control_certainty = CFG_CERTAINTY_CONFIRMED;
            edge.is_entry_control = true;
            edge.data_certainty = DFG_CERTAINTY_INVALID;
            if (append_edge(pdg, edge) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

static int append_control_dependences(
    PDG* pdg,
    const CFG* cfg,
    const PDGNodeID* controllers,
    const PostDominators* postdom
) {
    size_t block_count = cfg->block_count;
    bool* visited = (bool*)calloc(block_count, sizeof(bool));
    if (visited == NULL) {
        return -1;
    }

    for (size_t source_index = 0; source_index < block_count; source_index++) {
        const BasicBlock* source_block = &cfg->blocks[source_index];
        PDGNodeID controller_id = controllers[source_index];
        if (controller_id == PDG_NODE_INVALID_ID || !source_block->is_reachable) {
            continue;
        }

        for (size_t edge_index = 0; edge_index < source_block->outgoing_count; edge_index++) {
            CFGEdgeID cfg_edge_id = source_block->outgoing_edges[edge_index];
            const CFGEdge* cfg_edge = cfg_get_edge(cfg, cfg_edge_id);
            if (!has_edge_type(cfg_edge)) {
                continue;
            }
            if (cfg_edge->target == BB_INVALID_ID ||
                (size_t)cfg_edge->target > block_count ||
                !postdom->reachable[cfg_edge->target - 1]) {
                pdg->status = PDG_STATUS_PARTIAL;
                continue;
            }

            memset(visited, 0, block_count * sizeof(bool));
            BasicBlockID stop_block = postdom->immediate_postdominator[source_index];
            BasicBlockID current_block = cfg_edge->target;
            while (current_block != BB_INVALID_ID && current_block != stop_block &&
                   (size_t)current_block <= block_count &&
                   !visited[current_block - 1]) {
                visited[current_block - 1] = true;
                for (size_t node_index = 0; node_index < pdg->node_count; node_index++) {
                    const PDGNode* target_node = &pdg->nodes[node_index];
                    if (target_node->block_id != current_block ||
                        target_node->id == controller_id) {
                        continue;
                    }
                    PDGEdge edge;
                    memset(&edge, 0, sizeof(edge));
                    edge.source = controller_id;
                    edge.target = target_node->id;
                    edge.kind = PDG_EDGE_CONTROL_DEP;
                    edge.control_cfg_edge_id = cfg_edge_id;
                    edge.control_edge_type = cfg_edge->type;
                    edge.control_trigger_id = cfg_edge->trigger_id;
                    edge.control_certainty = cfg_edge->certainty;
                    edge.data_certainty = DFG_CERTAINTY_INVALID;
                    if (append_edge(pdg, edge) != 0) {
                        free(visited);
                        return -1;
                    }
                }

                current_block = postdom->immediate_postdominator[current_block - 1];
            }
            if (current_block != stop_block && current_block != BB_INVALID_ID) {
                pdg->status = PDG_STATUS_PARTIAL;
            }
        }
    }

    free(visited);
    return 0;
}

static void free_contents(PDG* pdg) {
    if (pdg == NULL) {
        return;
    }
    for (size_t i = 0; i < pdg->node_count; i++) {
        free(pdg->nodes[i].incoming_edges);
        free(pdg->nodes[i].outgoing_edges);
    }
    free(pdg->nodes);
    free(pdg->edges);
    memset(pdg, 0, sizeof(*pdg));
}

PDG* pdg_build_function(const IR* ir, const CFG* cfg, const DFG* dfg) {
    if (ir == NULL || cfg == NULL || dfg == NULL ||
        cfg->function_id == IR_INVALID_ID ||
        cfg->function_id != dfg->function_id ||
        (dfg->cfg_id != CFG_INVALID_ID && dfg->cfg_id != cfg->id) ||
        cfg_validate(cfg, ir, NULL) != 0 ||
        dfg_validate(dfg, ir, cfg, NULL) != 0 ||
        dfg->status == DFG_STATUS_INVALID ||
        dfg->status == DFG_STATUS_UNANALYZED) {
        return NULL;
    }

    PDG* pdg = (PDG*)calloc(1, sizeof(PDG));
    if (pdg == NULL) {
        return NULL;
    }
    pdg->function_id = dfg->function_id;
    pdg->cfg_id = cfg->id;
    pdg->dfg_id = dfg->id;
    pdg->status = cfg->status == CFG_STATUS_COMPLETE &&
                  dfg->status == DFG_STATUS_COMPLETE
        ? PDG_STATUS_COMPLETE
        : PDG_STATUS_PARTIAL;

    for (size_t i = 0; i < dfg->node_count; i++) {
        const DFGNode* dfg_node = &dfg->nodes[i];
        PDGNodeID node_id = append_node(
            pdg,
            PDG_NODE_OPERATION,
            dfg_node->id,
            dfg_node->op,
            dfg_node->ir_entity_id,
            dfg_node->variable_id,
            dfg_node->mem_loc_id,
            dfg_node->block_id,
            dfg_node->type_id
        );
        if (node_id == PDG_NODE_INVALID_ID || node_id != dfg_node->id) {
            free_contents(pdg);
            free(pdg);
            return NULL;
        }
    }
    pdg->dfg_node_count = pdg->node_count;

    pdg->entry_node_id = append_node(
        pdg,
        PDG_NODE_ENTRY,
        DFG_NODE_INVALID_ID,
        DFG_OP_INVALID,
        dfg->function_id,
        IR_INVALID_ID,
        MEM_LOC_INVALID_ID,
        cfg->entry_block,
        TYPE_INVALID_ID
    );
    if (pdg->entry_node_id == PDG_NODE_INVALID_ID ||
        append_unrepresented_jumps(pdg, ir, cfg, dfg) != 0) {
        free_contents(pdg);
        free(pdg);
        return NULL;
    }

    PDGNodeID* controllers = cfg->block_count > 0
        ? (PDGNodeID*)calloc(cfg->block_count, sizeof(PDGNodeID))
        : NULL;
    if (cfg->block_count > 0 && controllers == NULL) {
        free_contents(pdg);
        free(pdg);
        return NULL;
    }

    PostDominators postdom;
    memset(&postdom, 0, sizeof(postdom));
    if (postdominators_init(cfg, &postdom) != 0) {
        free(controllers);
        postdominators_destroy(&postdom);
        free_contents(pdg);
        free(pdg);
        return NULL;
    }
    if (postdom.has_nonterminating_region) {
        pdg->status = PDG_STATUS_PARTIAL;
    }

    int result = append_branch_controllers(pdg, ir, cfg, dfg, controllers);
    if (result == 0) {
        result = append_dfg_edges(pdg, dfg);
    }
    if (result == 0) {
        result = append_entry_control_edges(pdg, cfg);
    }
    if (result == 0) {
        result = append_control_dependences(pdg, cfg, controllers, &postdom);
    }

    free(controllers);
    postdominators_destroy(&postdom);
    if (result != 0) {
        free_contents(pdg);
        free(pdg);
        return NULL;
    }
    return pdg;
}

void pdg_destroy(PDG* pdg) {
    if (pdg == NULL) {
        return;
    }
    free_contents(pdg);
    free(pdg);
}

const PDGNode* pdg_get_node(const PDG* pdg, PDGNodeID node_id) {
    return get_node_internal(pdg, node_id);
}

const PDGEdge* pdg_get_edge(const PDG* pdg, PDGEdgeID edge_id) {
    if (pdg == NULL || edge_id == PDG_EDGE_INVALID_ID ||
        (size_t)edge_id > pdg->edge_count) {
        return NULL;
    }
    return &pdg->edges[edge_id - 1];
}

PDGNodeID pdg_get_node_for_dfg(const PDG* pdg, DFGNodeID dfg_node_id) {
    if (pdg == NULL || dfg_node_id == DFG_NODE_INVALID_ID ||
        (size_t)dfg_node_id > pdg->dfg_node_count) {
        return PDG_NODE_INVALID_ID;
    }
    const PDGNode* node = get_node_internal(pdg, (PDGNodeID)dfg_node_id);
    return node != NULL && node->kind == PDG_NODE_OPERATION &&
           node->dfg_node_id == dfg_node_id
        ? node->id
        : PDG_NODE_INVALID_ID;
}

size_t pdg_node_count(const PDG* pdg) {
    return pdg != NULL ? pdg->node_count : 0;
}

size_t pdg_edge_count(const PDG* pdg) {
    return pdg != NULL ? pdg->edge_count : 0;
}

static bool adjacency_contains_once(const PDGEdgeID* edges, size_t count, PDGEdgeID wanted) {
    size_t matches = 0;
    for (size_t i = 0; i < count; i++) {
        if (edges[i] == wanted) {
            matches++;
        }
    }
    return matches == 1;
}

static int fail_validation(
    PDGValidationResult* result,
    PDGValidationCode code,
    PDGNodeID node_id,
    PDGEdgeID edge_id
) {
    if (result != NULL) {
        result->is_valid = false;
        result->code = code;
        result->offending_node_id = node_id;
        result->offending_edge_id = edge_id;
    }
    return -1;
}

int pdg_validate(
    const PDG* pdg,
    const IR* ir,
    const CFG* cfg,
    const DFG* dfg,
    PDGValidationResult* out_result
) {
    PDGValidationResult local = {
        .is_valid = true,
        .code = PDG_VALID_OK,
        .offending_node_id = PDG_NODE_INVALID_ID,
        .offending_edge_id = PDG_EDGE_INVALID_ID
    };
    if (out_result != NULL) {
        *out_result = local;
    }
    if (pdg == NULL || ir == NULL || cfg == NULL || dfg == NULL) {
        return fail_validation(out_result, PDG_VALID_ERR_NULL, PDG_NODE_INVALID_ID, PDG_EDGE_INVALID_ID);
    }
    if (pdg->function_id == IR_INVALID_ID ||
        pdg->function_id != cfg->function_id ||
        pdg->function_id != dfg->function_id ||
        pdg->cfg_id != cfg->id ||
        pdg->dfg_id != dfg->id ||
        pdg->entry_node_id == PDG_NODE_INVALID_ID ||
        pdg->dfg_node_count != dfg->node_count ||
        pdg->node_count < pdg->dfg_node_count + 1) {
        return fail_validation(out_result, PDG_VALID_ERR_IDENTITY, PDG_NODE_INVALID_ID, PDG_EDGE_INVALID_ID);
    }

    for (size_t i = 0; i < pdg->node_count; i++) {
        const PDGNode* node = &pdg->nodes[i];
        PDGNodeID expected = (PDGNodeID)(i + 1);
        if (node->id != expected || node->kind == PDG_NODE_INVALID) {
            return fail_validation(out_result, PDG_VALID_ERR_IDENTITY, expected, PDG_EDGE_INVALID_ID);
        }
        if (i < pdg->dfg_node_count) {
            const DFGNode* dfg_node = dfg_get_node(dfg, (DFGNodeID)(i + 1));
            if (node->kind != PDG_NODE_OPERATION ||
                node->dfg_node_id != (DFGNodeID)(i + 1) ||
                dfg_node == NULL ||
                node->operation != dfg_node->op ||
                node->ir_entity_id != dfg_node->ir_entity_id ||
                node->variable_id != dfg_node->variable_id ||
                node->mem_loc_id != dfg_node->mem_loc_id ||
                node->block_id != dfg_node->block_id ||
                node->type_id != dfg_node->type_id) {
                return fail_validation(out_result, PDG_VALID_ERR_DFG_MAPPING, expected, PDG_EDGE_INVALID_ID);
            }
        } else if (node->dfg_node_id != DFG_NODE_INVALID_ID) {
            return fail_validation(out_result, PDG_VALID_ERR_DFG_MAPPING, expected, PDG_EDGE_INVALID_ID);
        }
        if (node->ir_entity_id != IR_INVALID_ID &&
            ir_get_entity_const(ir, node->ir_entity_id) == NULL) {
            return fail_validation(out_result, PDG_VALID_ERR_IR_REFERENCE, node->id, PDG_EDGE_INVALID_ID);
        }
        if (node->block_id != BB_INVALID_ID && cfg_get_block(cfg, node->block_id) == NULL) {
            return fail_validation(out_result, PDG_VALID_ERR_ENDPOINT, node->id, PDG_EDGE_INVALID_ID);
        }
        for (size_t j = 0; j < node->outgoing_count; j++) {
            const PDGEdge* edge = pdg_get_edge(pdg, node->outgoing_edges[j]);
            if (edge == NULL || edge->source != node->id) {
                return fail_validation(
                    out_result,
                    PDG_VALID_ERR_ADJACENCY,
                    node->id,
                    node->outgoing_edges[j]
                );
            }
        }
        for (size_t j = 0; j < node->incoming_count; j++) {
            const PDGEdge* edge = pdg_get_edge(pdg, node->incoming_edges[j]);
            if (edge == NULL || edge->target != node->id) {
                return fail_validation(
                    out_result,
                    PDG_VALID_ERR_ADJACENCY,
                    node->id,
                    node->incoming_edges[j]
                );
            }
        }
    }

    if (pdg_get_node(pdg, pdg->entry_node_id)->kind != PDG_NODE_ENTRY) {
        return fail_validation(out_result, PDG_VALID_ERR_IDENTITY, pdg->entry_node_id, PDG_EDGE_INVALID_ID);
    }

    for (size_t i = 0; i < pdg->edge_count; i++) {
        const PDGEdge* edge = &pdg->edges[i];
        PDGEdgeID expected = (PDGEdgeID)(i + 1);
        const PDGNode* source = get_node_internal(pdg, edge->source);
        const PDGNode* target = get_node_internal(pdg, edge->target);
        if (edge->id != expected || source == NULL || target == NULL) {
            return fail_validation(out_result, PDG_VALID_ERR_ENDPOINT, PDG_NODE_INVALID_ID, expected);
        }
        if (!adjacency_contains_once(source->outgoing_edges, source->outgoing_count, edge->id) ||
            !adjacency_contains_once(target->incoming_edges, target->incoming_count, edge->id)) {
            return fail_validation(out_result, PDG_VALID_ERR_ADJACENCY, PDG_NODE_INVALID_ID, edge->id);
        }

        if (edge->kind == PDG_EDGE_DATA_FLOW || edge->kind == PDG_EDGE_MEMORY_DEP) {
            const DFGArc* arc = dfg_get_arc(dfg, edge->dfg_arc_id);
            if (arc == NULL || arc->source != edge->source || arc->target != edge->target ||
                (edge->kind == PDG_EDGE_DATA_FLOW && arc->kind != DFG_EDGE_DATA_FLOW) ||
                (edge->kind == PDG_EDGE_MEMORY_DEP && arc->kind != DFG_EDGE_MEMORY_DEP) ||
                edge->data_certainty != arc->certainty ||
                edge->has_operand_index != arc->has_operand_index ||
                edge->operand_index != arc->operand_index ||
                edge->is_callee_target != arc->is_callee_target ||
                edge->variable_id != arc->variable_id ||
                edge->mem_loc_id != arc->mem_loc_id ||
                edge->alias_kind != arc->alias_kind ||
                edge->cfg_pred_block_id != arc->cfg_pred_block_id ||
                edge->cfg_pred_edge_id != arc->cfg_pred_edge_id) {
                return fail_validation(out_result, PDG_VALID_ERR_DFG_EDGE, PDG_NODE_INVALID_ID, edge->id);
            }
        } else if (edge->kind == PDG_EDGE_UNKNOWN) {
            const DFGArc* arc = dfg_get_arc(dfg, edge->dfg_arc_id);
            if (arc == NULL || arc->kind != DFG_EDGE_UNKNOWN ||
                arc->source != edge->source || arc->target != edge->target) {
                return fail_validation(out_result, PDG_VALID_ERR_DFG_EDGE, PDG_NODE_INVALID_ID, edge->id);
            }
        } else if (edge->kind == PDG_EDGE_CONTROL_DEP) {
            if (edge->is_entry_control) {
                if (edge->source != pdg->entry_node_id) {
                    return fail_validation(out_result, PDG_VALID_ERR_CFG_EDGE, PDG_NODE_INVALID_ID, edge->id);
                }
            } else if (cfg_get_edge(cfg, edge->control_cfg_edge_id) == NULL) {
                return fail_validation(out_result, PDG_VALID_ERR_CFG_EDGE, PDG_NODE_INVALID_ID, edge->id);
            }
        } else {
            return fail_validation(out_result, PDG_VALID_ERR_IDENTITY, PDG_NODE_INVALID_ID, edge->id);
        }
    }

    for (size_t i = 0; i < dfg->arc_count; i++) {
        DFGArcID arc_id = dfg->arcs[i].id;
        size_t matches = 0;
        for (size_t j = 0; j < pdg->edge_count; j++) {
            if (pdg->edges[j].dfg_arc_id == arc_id) {
                matches++;
            }
        }
        if (matches != 1) {
            return fail_validation(out_result, PDG_VALID_ERR_DFG_EDGE, PDG_NODE_INVALID_ID, PDG_EDGE_INVALID_ID);
        }
    }

    if (out_result != NULL) {
        *out_result = local;
    }
    return 0;
}
