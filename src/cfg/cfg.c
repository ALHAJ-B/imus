#include "../../include/cfg/cfg.h"

#include <stdlib.h>
#include <string.h>

#define CFG_INITIAL_BLOCK_CAPACITY      8
#define CFG_INITIAL_EDGE_CAPACITY       12
#define CFG_INITIAL_STMT_CAPACITY       8
#define CFG_INITIAL_ADJ_CAPACITY        4
#define CFG_INITIAL_PENDING_CAPACITY    8
#define CFG_INITIAL_LABEL_CAPACITY      8
#define CFG_INITIAL_TABLE_CAPACITY      16
#define CFG_INITIAL_FUNC_MAP_CAPACITY   64

/*
 * ============================================================================
 * Internal Builder Data Structures
 * ============================================================================
 */

typedef struct {
    BasicBlockID from_bb;
    EdgeType edge_type;
    EntityID trigger_id;
    CFGEdgeCertainty certainty;
    bool is_back_edge;
} PendingExit;

typedef struct {
    BasicBlockID current_bb;    /* Active open block, or BB_INVALID_ID */
    PendingExit* pending;       /* Open incoming transfers awaiting the next block */
    size_t pending_count;
    size_t pending_capacity;
} FlowState;

typedef struct LoopSwitchCtx {
    bool is_loop;
    bool is_switch;
    EntityID construct_id;

    /* Break transfers collected inside this loop or switch */
    PendingExit* break_exits;
    size_t break_count;
    size_t break_capacity;

    /* Continue transfers collected inside this loop (unused for switch) */
    PendingExit* continue_exits;
    size_t continue_count;
    size_t continue_capacity;

    /* Active switch dispatch state (used when is_switch == true) */
    BasicBlockID switch_cond_bb;
    bool switch_has_default;

    struct LoopSwitchCtx* parent;
} LoopSwitchCtx;

typedef struct {
    const char* name;
    BasicBlockID block_id;
} LabelEntry;

typedef struct {
    BasicBlockID source_bb;
    EntityID goto_entity_id;
    const char* target_label;
} PendingGoto;

typedef struct {
    const IR* ir;
    CFG* cfg;
    LoopSwitchCtx* control_stack;

    LabelEntry* labels;
    size_t label_count;
    size_t label_capacity;

    PendingGoto* gotos;
    size_t goto_count;
    size_t goto_capacity;

    bool has_partial_or_error;
    bool oom_error;
} CFGBuilderCtx;

struct CFGTable {
    CFG* cfgs;                  /* Contiguous array indexed by (cfg_id - 1) */
    size_t cfg_count;
    size_t cfg_capacity;

    CfgID* func_to_cfg;         /* Contiguous array indexed by (function_id - 1) */
    size_t func_map_capacity;
};

/*
 * ============================================================================
 * Memory & Dynamic Array Helpers
 * ============================================================================
 */

static void cfg_free_block_contents(BasicBlock* block) {
    if (block == NULL) {
        return;
    }
    free(block->statements);
    free(block->incoming_edges);
    free(block->outgoing_edges);
    memset(block, 0, sizeof(*block));
}

static void cfg_free_contents(CFG* cfg) {
    if (cfg == NULL) {
        return;
    }
    for (size_t i = 0; i < cfg->block_count; i++) {
        cfg_free_block_contents(&cfg->blocks[i]);
    }
    free(cfg->blocks);
    free(cfg->edges);
    memset(cfg, 0, sizeof(*cfg));
}

static void flow_state_init(FlowState* state) {
    state->current_bb = BB_INVALID_ID;
    state->pending = NULL;
    state->pending_count = 0;
    state->pending_capacity = 0;
}

static void flow_state_destroy(FlowState* state) {
    free(state->pending);
    state->pending = NULL;
    state->pending_count = 0;
    state->pending_capacity = 0;
    state->current_bb = BB_INVALID_ID;
}

static int pending_array_push(
    PendingExit** arr,
    size_t* count,
    size_t* capacity,
    PendingExit item
) {
    if (*count >= *capacity) {
        size_t new_cap = (*capacity == 0) ? CFG_INITIAL_PENDING_CAPACITY : (*capacity * 2);
        if (new_cap < *capacity || new_cap > SIZE_MAX / sizeof(PendingExit)) {
            return -1;
        }
        PendingExit* grown = (PendingExit*)realloc(*arr, new_cap * sizeof(PendingExit));
        if (grown == NULL) {
            return -1;
        }
        *arr = grown;
        *capacity = new_cap;
    }
    (*arr)[(*count)++] = item;
    return 0;
}

static int flow_state_add_pending(FlowState* state, PendingExit item) {
    return pending_array_push(
        &state->pending,
        &state->pending_count,
        &state->pending_capacity,
        item
    );
}

static int flow_state_fold_current_to_pending(FlowState* state) {
    if (state->current_bb != BB_INVALID_ID) {
        PendingExit p = {
            .from_bb = state->current_bb,
            .edge_type = EDGE_UNCONDITIONAL,
            .trigger_id = IR_INVALID_ID,
            .certainty = CFG_CERTAINTY_CONFIRMED,
            .is_back_edge = false
        };
        if (flow_state_add_pending(state, p) != 0) {
            return -1;
        }
        state->current_bb = BB_INVALID_ID;
    }
    return 0;
}

static int flow_state_append_from(FlowState* dst, FlowState* src) {
    if (flow_state_fold_current_to_pending(src) != 0) {
        return -1;
    }
    for (size_t i = 0; i < src->pending_count; i++) {
        if (flow_state_add_pending(dst, src->pending[i]) != 0) {
            return -1;
        }
    }
    return 0;
}

static BasicBlockID cfg_alloc_block(CFG* cfg, BasicBlockKind kind) {
    if (cfg == NULL || kind == BB_KIND_INVALID || cfg->block_count >= (size_t)UINT32_MAX) {
        return BB_INVALID_ID;
    }

    if (cfg->block_count >= cfg->block_capacity) {
        size_t new_cap = (cfg->block_capacity == 0)
            ? CFG_INITIAL_BLOCK_CAPACITY
            : (cfg->block_capacity * 2);
        if (new_cap < cfg->block_capacity || new_cap > SIZE_MAX / sizeof(BasicBlock)) {
            return BB_INVALID_ID;
        }
        BasicBlock* grown = (BasicBlock*)realloc(cfg->blocks, new_cap * sizeof(BasicBlock));
        if (grown == NULL) {
            return BB_INVALID_ID;
        }
        cfg->blocks = grown;
        cfg->block_capacity = new_cap;
    }

    BasicBlockID new_id = (BasicBlockID)(cfg->block_count + 1);
    BasicBlock* bb = &cfg->blocks[cfg->block_count++];
    memset(bb, 0, sizeof(*bb));
    bb->id = new_id;
    bb->kind = kind;
    bb->is_reachable = false;
    bb->terminator_id = IR_INVALID_ID;
    return new_id;
}

static int cfg_block_append_stmt(CFG* cfg, BasicBlockID bb_id, EntityID stmt_id) {
    if (cfg == NULL || bb_id == BB_INVALID_ID || (size_t)bb_id > cfg->block_count ||
        stmt_id == IR_INVALID_ID) {
        return -1;
    }

    BasicBlock* bb = &cfg->blocks[bb_id - 1];
    if (bb->statement_count >= bb->statement_capacity) {
        size_t new_cap = (bb->statement_capacity == 0)
            ? CFG_INITIAL_STMT_CAPACITY
            : (bb->statement_capacity * 2);
        if (new_cap < bb->statement_capacity || new_cap > SIZE_MAX / sizeof(EntityID)) {
            return -1;
        }
        EntityID* grown = (EntityID*)realloc(bb->statements, new_cap * sizeof(EntityID));
        if (grown == NULL) {
            return -1;
        }
        bb->statements = grown;
        bb->statement_capacity = new_cap;
    }

    bb->statements[bb->statement_count++] = stmt_id;
    return 0;
}

static int adj_array_push(CFGEdgeID** arr, size_t* count, size_t* capacity, CFGEdgeID edge_id) {
    if (*count >= *capacity) {
        size_t new_cap = (*capacity == 0) ? CFG_INITIAL_ADJ_CAPACITY : (*capacity * 2);
        if (new_cap < *capacity || new_cap > SIZE_MAX / sizeof(CFGEdgeID)) {
            return -1;
        }
        CFGEdgeID* grown = (CFGEdgeID*)realloc(*arr, new_cap * sizeof(CFGEdgeID));
        if (grown == NULL) {
            return -1;
        }
        *arr = grown;
        *capacity = new_cap;
    }
    (*arr)[(*count)++] = edge_id;
    return 0;
}

static CFGEdgeID cfg_add_edge_internal(
    CFG* cfg,
    BasicBlockID source,
    BasicBlockID target,
    EdgeType type,
    EntityID trigger_id,
    CFGEdgeCertainty certainty,
    bool is_back_edge
) {
    if (cfg == NULL ||
        source == BB_INVALID_ID || (size_t)source > cfg->block_count ||
        (target != BB_INVALID_ID && (size_t)target > cfg->block_count) ||
        (target == BB_INVALID_ID && certainty != CFG_CERTAINTY_UNRESOLVED) ||
        type == EDGE_INVALID ||
        certainty == CFG_CERTAINTY_INVALID ||
        cfg->edge_count >= (size_t)UINT32_MAX) {
        return CFG_EDGE_INVALID_ID;
    }

    if (cfg->edge_count >= cfg->edge_capacity) {
        size_t new_cap = (cfg->edge_capacity == 0)
            ? CFG_INITIAL_EDGE_CAPACITY
            : (cfg->edge_capacity * 2);
        if (new_cap < cfg->edge_capacity || new_cap > SIZE_MAX / sizeof(CFGEdge)) {
            return CFG_EDGE_INVALID_ID;
        }
        CFGEdge* grown = (CFGEdge*)realloc(cfg->edges, new_cap * sizeof(CFGEdge));
        if (grown == NULL) {
            return CFG_EDGE_INVALID_ID;
        }
        cfg->edges = grown;
        cfg->edge_capacity = new_cap;
    }

    CFGEdgeID new_id = (CFGEdgeID)(cfg->edge_count + 1);
    BasicBlock* src_bb = &cfg->blocks[source - 1];
    if (adj_array_push(
            &src_bb->outgoing_edges,
            &src_bb->outgoing_count,
            &src_bb->outgoing_capacity,
            new_id) != 0) {
        return CFG_EDGE_INVALID_ID;
    }

    if (target != BB_INVALID_ID) {
        BasicBlock* dst_bb = &cfg->blocks[target - 1];
        if (adj_array_push(
                &dst_bb->incoming_edges,
                &dst_bb->incoming_count,
                &dst_bb->incoming_capacity,
                new_id) != 0) {
            src_bb->outgoing_count--;
            return CFG_EDGE_INVALID_ID;
        }
    }

    CFGEdge* edge = &cfg->edges[cfg->edge_count++];
    edge->id = new_id;
    edge->source = source;
    edge->target = target;
    edge->trigger_id = trigger_id;
    edge->type = type;
    edge->certainty = certainty;
    edge->is_back_edge = is_back_edge;
    return new_id;
}

/*
 * ============================================================================
 * Builder Block Transition & IR Inspection Helpers
 * ============================================================================
 */

static int flush_pending_to_block(
    CFGBuilderCtx* ctx,
    FlowState* state,
    BasicBlockID target_bb,
    bool force_back_edge
) {
    for (size_t i = 0; i < state->pending_count; i++) {
        PendingExit p = state->pending[i];
        EdgeType etype = p.edge_type;
        bool back = p.is_back_edge || force_back_edge;
        if (force_back_edge && etype == EDGE_UNCONDITIONAL) {
            etype = EDGE_BACK_EDGE;
        }
        if (cfg_add_edge_internal(
                ctx->cfg,
                p.from_bb,
                target_bb,
                etype,
                p.trigger_id,
                p.certainty,
                back) == CFG_EDGE_INVALID_ID) {
            ctx->oom_error = true;
            return -1;
        }
    }
    state->pending_count = 0;
    return 0;
}

static BasicBlockID ensure_open_block(CFGBuilderCtx* ctx, FlowState* state) {
    if (state->current_bb != BB_INVALID_ID) {
        return state->current_bb;
    }

    BasicBlockID bb = cfg_alloc_block(ctx->cfg, BB_KIND_NORMAL);
    if (bb == BB_INVALID_ID) {
        ctx->oom_error = true;
        return BB_INVALID_ID;
    }

    if (flush_pending_to_block(ctx, state, bb, false) != 0) {
        return BB_INVALID_ID;
    }

    state->current_bb = bb;
    return bb;
}

static BasicBlockID start_leader_block(CFGBuilderCtx* ctx, FlowState* state) {
    if (state->current_bb != BB_INVALID_ID) {
        const BasicBlock* cur = &ctx->cfg->blocks[state->current_bb - 1];
        if (cur->statement_count == 0 &&
            cur->terminator_id == IR_INVALID_ID &&
            state->pending_count == 0) {
            return state->current_bb;
        }
        if (flow_state_fold_current_to_pending(state) != 0) {
            ctx->oom_error = true;
            return BB_INVALID_ID;
        }
    }

    return ensure_open_block(ctx, state);
}

static bool bb_contains_only_labels(const CFG* cfg, const IR* ir, BasicBlockID bb_id) {
    if (bb_id == BB_INVALID_ID || (size_t)bb_id > cfg->block_count) {
        return false;
    }
    const BasicBlock* bb = &cfg->blocks[bb_id - 1];
    if (bb->terminator_id != IR_INVALID_ID) {
        return false;
    }
    for (size_t i = 0; i < bb->statement_count; i++) {
        const IREntity* ent = ir_get_entity_const(ir, bb->statements[i]);
        if (ent == NULL) {
            return false;
        }
        if (ent->type != IR_TYPE_CASE_STMT &&
            ent->type != IR_TYPE_DEFAULT_STMT &&
            ent->type != IR_TYPE_LABEL_STMT) {
            return false;
        }
    }
    return true;
}

static EntityID find_first_child_with_role(
    const IR* ir,
    EntityID parent_id,
    IRChildRole wanted_role
) {
    EntityID child_id = ir_get_first_child(ir, parent_id);
    while (child_id != IR_INVALID_ID) {
        const IREntity* child = ir_get_entity_const(ir, child_id);
        if (child != NULL && child->role == wanted_role) {
            return child_id;
        }
        child_id = ir_get_next_sibling(ir, child_id);
    }
    return IR_INVALID_ID;
}

static bool has_child_with_role(const IR* ir, EntityID parent_id, IRChildRole wanted_role) {
    return find_first_child_with_role(ir, parent_id, wanted_role) != IR_INVALID_ID;
}

static bool is_non_executable_decl(IRType type) {
    switch (type) {
        case IR_TYPE_PARAMETER:
        case IR_TYPE_FUNCTION_DECL:
        case IR_TYPE_STRUCT_DEF:
        case IR_TYPE_UNION_DEF:
        case IR_TYPE_ENUM_DEF:
        case IR_TYPE_ENUM_MEMBER:
        case IR_TYPE_FIELD:
        case IR_TYPE_TYPEDEF:
        case IR_TYPE_COMMENT:
        case IR_TYPE_PREPROC_DIRECTIVE:
            return true;
        default:
            return false;
    }
}

static LoopSwitchCtx* find_enclosing_breakable(LoopSwitchCtx* top) {
    for (LoopSwitchCtx* cur = top; cur != NULL; cur = cur->parent) {
        if (cur->is_loop || cur->is_switch) {
            return cur;
        }
    }
    return NULL;
}

static LoopSwitchCtx* find_enclosing_loop(LoopSwitchCtx* top) {
    for (LoopSwitchCtx* cur = top; cur != NULL; cur = cur->parent) {
        if (cur->is_loop) {
            return cur;
        }
    }
    return NULL;
}

static LoopSwitchCtx* find_enclosing_switch(LoopSwitchCtx* top) {
    for (LoopSwitchCtx* cur = top; cur != NULL; cur = cur->parent) {
        if (cur->is_switch) {
            return cur;
        }
    }
    return NULL;
}

static int record_label(CFGBuilderCtx* ctx, const char* name, BasicBlockID bb_id) {
    if (name == NULL || name[0] == '\0') {
        ctx->has_partial_or_error = true;
        return 0;
    }

    for (size_t i = 0; i < ctx->label_count; i++) {
        if (strcmp(ctx->labels[i].name, name) == 0) {
            /* Duplicate label in malformed C: keep first, mark partial */
            ctx->has_partial_or_error = true;
            return 0;
        }
    }

    if (ctx->label_count >= ctx->label_capacity) {
        size_t new_cap = (ctx->label_capacity == 0)
            ? CFG_INITIAL_LABEL_CAPACITY
            : (ctx->label_capacity * 2);
        if (new_cap < ctx->label_capacity || new_cap > SIZE_MAX / sizeof(LabelEntry)) {
            ctx->oom_error = true;
            return -1;
        }
        LabelEntry* grown = (LabelEntry*)realloc(ctx->labels, new_cap * sizeof(LabelEntry));
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->labels = grown;
        ctx->label_capacity = new_cap;
    }

    ctx->labels[ctx->label_count].name = name;
    ctx->labels[ctx->label_count].block_id = bb_id;
    ctx->label_count++;
    return 0;
}

static int record_goto(CFGBuilderCtx* ctx, BasicBlockID source_bb, EntityID goto_id, const char* target_label) {
    if (ctx->goto_count >= ctx->goto_capacity) {
        size_t new_cap = (ctx->goto_capacity == 0)
            ? CFG_INITIAL_LABEL_CAPACITY
            : (ctx->goto_capacity * 2);
        if (new_cap < ctx->goto_capacity || new_cap > SIZE_MAX / sizeof(PendingGoto)) {
            ctx->oom_error = true;
            return -1;
        }
        PendingGoto* grown = (PendingGoto*)realloc(ctx->gotos, new_cap * sizeof(PendingGoto));
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->gotos = grown;
        ctx->goto_capacity = new_cap;
    }

    ctx->gotos[ctx->goto_count].source_bb = source_bb;
    ctx->gotos[ctx->goto_count].goto_entity_id = goto_id;
    ctx->gotos[ctx->goto_count].target_label = target_label;
    ctx->goto_count++;
    return 0;
}

static void inspect_subtree_status(CFGBuilderCtx* ctx, EntityID root_id) {
    const IREntity* ent = ir_get_entity_const(ctx->ir, root_id);
    if (ent == NULL) {
        return;
    }
    if (ent->status != IR_STATUS_VALID || ent->type == IR_TYPE_UNKNOWN) {
        ctx->has_partial_or_error = true;
    }
    EntityID child = ir_get_first_child(ctx->ir, root_id);
    while (child != IR_INVALID_ID) {
        inspect_subtree_status(ctx, child);
        child = ir_get_next_sibling(ctx->ir, child);
    }
}

/*
 * ============================================================================
 * Recursive Statement & Control-Construct CFG Lowering
 * ============================================================================
 */

static int cfg_visit_entity(CFGBuilderCtx* ctx, EntityID entity_id, FlowState* state);

static int cfg_visit_children_sequence(CFGBuilderCtx* ctx, EntityID parent_id, FlowState* state) {
    EntityID child_id = ir_get_first_child(ctx->ir, parent_id);
    while (child_id != IR_INVALID_ID) {
        if (cfg_visit_entity(ctx, child_id, state) != 0) {
            return -1;
        }
        child_id = ir_get_next_sibling(ctx->ir, child_id);
    }
    return 0;
}

static int cfg_handle_if(CFGBuilderCtx* ctx, EntityID if_id, FlowState* state) {
    EntityID cond_id = find_first_child_with_role(ctx->ir, if_id, IR_ROLE_CONDITION);
    EntityID then_id = find_first_child_with_role(ctx->ir, if_id, IR_ROLE_THEN);
    EntityID else_id = find_first_child_with_role(ctx->ir, if_id, IR_ROLE_ELSE);
    const IREntity* if_entity = ir_get_entity_const(ctx->ir, if_id);
    bool is_preproc_branch = (if_entity != NULL && if_entity->name != NULL && if_entity->name[0] == '#');

    CFGEdgeCertainty cert = is_preproc_branch ? CFG_CERTAINTY_POSSIBLE : CFG_CERTAINTY_CONFIRMED;
    if (cond_id == IR_INVALID_ID) {
        ctx->has_partial_or_error = true;
        cert = CFG_CERTAINTY_POSSIBLE;
    } else {
        inspect_subtree_status(ctx, cond_id);
    }

    BasicBlockID bb_cond = ensure_open_block(ctx, state);
    if (bb_cond == BB_INVALID_ID) {
        return -1;
    }
    if (cond_id != IR_INVALID_ID && cfg_block_append_stmt(ctx->cfg, bb_cond, cond_id) != 0) {
        ctx->oom_error = true;
        return -1;
    }
    ctx->cfg->blocks[bb_cond - 1].terminator_id = if_id;
    state->current_bb = BB_INVALID_ID;
    state->pending_count = 0;

    FlowState then_state;
    FlowState else_state;
    flow_state_init(&then_state);
    flow_state_init(&else_state);

    PendingExit true_exit = {
        .from_bb = bb_cond,
        .edge_type = EDGE_TRUE,
        .trigger_id = cond_id,
        .certainty = cert,
        .is_back_edge = false
    };
    PendingExit false_exit = {
        .from_bb = bb_cond,
        .edge_type = EDGE_FALSE,
        .trigger_id = cond_id,
        .certainty = cert,
        .is_back_edge = false
    };

    int rc = 0;
    if (flow_state_add_pending(&then_state, true_exit) != 0 ||
        flow_state_add_pending(&else_state, false_exit) != 0) {
        ctx->oom_error = true;
        rc = -1;
    }

    if (rc == 0 && then_id != IR_INVALID_ID) {
        rc = cfg_visit_entity(ctx, then_id, &then_state);
    }
    if (rc == 0 && else_id != IR_INVALID_ID) {
        rc = cfg_visit_entity(ctx, else_id, &else_state);
    }

    if (rc == 0) {
        if (flow_state_append_from(state, &then_state) != 0 ||
            flow_state_append_from(state, &else_state) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
    }

    flow_state_destroy(&then_state);
    flow_state_destroy(&else_state);
    return rc;
}

static int cfg_handle_while(CFGBuilderCtx* ctx, EntityID while_id, FlowState* state) {
    EntityID cond_id = find_first_child_with_role(ctx->ir, while_id, IR_ROLE_CONDITION);
    EntityID body_id = find_first_child_with_role(ctx->ir, while_id, IR_ROLE_BODY);

    CFGEdgeCertainty cert = CFG_CERTAINTY_CONFIRMED;
    if (cond_id == IR_INVALID_ID) {
        ctx->has_partial_or_error = true;
        cert = CFG_CERTAINTY_POSSIBLE;
    } else {
        inspect_subtree_status(ctx, cond_id);
    }

    BasicBlockID bb_cond = start_leader_block(ctx, state);
    if (bb_cond == BB_INVALID_ID) {
        return -1;
    }
    if (cond_id != IR_INVALID_ID && cfg_block_append_stmt(ctx->cfg, bb_cond, cond_id) != 0) {
        ctx->oom_error = true;
        return -1;
    }
    ctx->cfg->blocks[bb_cond - 1].terminator_id = while_id;
    state->current_bb = BB_INVALID_ID;
    state->pending_count = 0;

    LoopSwitchCtx loop_ctx;
    memset(&loop_ctx, 0, sizeof(loop_ctx));
    loop_ctx.is_loop = true;
    loop_ctx.construct_id = while_id;
    loop_ctx.parent = ctx->control_stack;
    ctx->control_stack = &loop_ctx;

    FlowState body_state;
    flow_state_init(&body_state);
    PendingExit true_exit = {
        .from_bb = bb_cond,
        .edge_type = EDGE_TRUE,
        .trigger_id = cond_id,
        .certainty = cert,
        .is_back_edge = false
    };

    int rc = 0;
    if (flow_state_add_pending(&body_state, true_exit) != 0) {
        ctx->oom_error = true;
        rc = -1;
    }

    if (rc == 0 && body_id != IR_INVALID_ID) {
        rc = cfg_visit_entity(ctx, body_id, &body_state);
    }

    ctx->control_stack = loop_ctx.parent;

    if (rc == 0) {
        if (flow_state_fold_current_to_pending(&body_state) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        for (size_t i = 0; rc == 0 && i < loop_ctx.continue_count; i++) {
            if (flow_state_add_pending(&body_state, loop_ctx.continue_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
        if (rc == 0 && flush_pending_to_block(ctx, &body_state, bb_cond, true) != 0) {
            rc = -1;
        }
    }

    if (rc == 0) {
        PendingExit false_exit = {
            .from_bb = bb_cond,
            .edge_type = EDGE_FALSE,
            .trigger_id = cond_id,
            .certainty = cert,
            .is_back_edge = false
        };
        if (flow_state_add_pending(state, false_exit) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        for (size_t i = 0; rc == 0 && i < loop_ctx.break_count; i++) {
            if (flow_state_add_pending(state, loop_ctx.break_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
    }

    flow_state_destroy(&body_state);
    free(loop_ctx.break_exits);
    free(loop_ctx.continue_exits);
    return rc;
}

static int cfg_handle_do_while(CFGBuilderCtx* ctx, EntityID do_id, FlowState* state) {
    EntityID body_id = find_first_child_with_role(ctx->ir, do_id, IR_ROLE_BODY);
    EntityID cond_id = find_first_child_with_role(ctx->ir, do_id, IR_ROLE_CONDITION);

    CFGEdgeCertainty cert = CFG_CERTAINTY_CONFIRMED;
    if (cond_id == IR_INVALID_ID) {
        ctx->has_partial_or_error = true;
        cert = CFG_CERTAINTY_POSSIBLE;
    } else {
        inspect_subtree_status(ctx, cond_id);
    }

    BasicBlockID bb_body_entry = start_leader_block(ctx, state);
    if (bb_body_entry == BB_INVALID_ID) {
        return -1;
    }

    LoopSwitchCtx loop_ctx;
    memset(&loop_ctx, 0, sizeof(loop_ctx));
    loop_ctx.is_loop = true;
    loop_ctx.construct_id = do_id;
    loop_ctx.parent = ctx->control_stack;
    ctx->control_stack = &loop_ctx;

    int rc = 0;
    if (body_id != IR_INVALID_ID) {
        rc = cfg_visit_entity(ctx, body_id, state);
    }

    ctx->control_stack = loop_ctx.parent;

    if (rc == 0) {
        if (flow_state_fold_current_to_pending(state) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        for (size_t i = 0; rc == 0 && i < loop_ctx.continue_count; i++) {
            if (flow_state_add_pending(state, loop_ctx.continue_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
    }

    BasicBlockID bb_cond = BB_INVALID_ID;
    if (rc == 0) {
        bb_cond = start_leader_block(ctx, state);
        if (bb_cond == BB_INVALID_ID) {
            rc = -1;
        }
    }

    if (rc == 0) {
        if (cond_id != IR_INVALID_ID && cfg_block_append_stmt(ctx->cfg, bb_cond, cond_id) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        ctx->cfg->blocks[bb_cond - 1].terminator_id = do_id;
        state->current_bb = BB_INVALID_ID;
        state->pending_count = 0;

        if (rc == 0 &&
            cfg_add_edge_internal(
                ctx->cfg,
                bb_cond,
                bb_body_entry,
                EDGE_TRUE,
                cond_id,
                cert,
                true) == CFG_EDGE_INVALID_ID) {
            ctx->oom_error = true;
            rc = -1;
        }

        if (rc == 0) {
            PendingExit false_exit = {
                .from_bb = bb_cond,
                .edge_type = EDGE_FALSE,
                .trigger_id = cond_id,
                .certainty = cert,
                .is_back_edge = false
            };
            if (flow_state_add_pending(state, false_exit) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
            for (size_t i = 0; rc == 0 && i < loop_ctx.break_count; i++) {
                if (flow_state_add_pending(state, loop_ctx.break_exits[i]) != 0) {
                    ctx->oom_error = true;
                    rc = -1;
                }
            }
        }
    }

    free(loop_ctx.break_exits);
    free(loop_ctx.continue_exits);
    return rc;
}

static int cfg_handle_for(CFGBuilderCtx* ctx, EntityID for_id, FlowState* state) {
    /* 1. Initialization clause(s) execute once prior to loop condition */
    EntityID child_id = ir_get_first_child(ctx->ir, for_id);
    while (child_id != IR_INVALID_ID) {
        const IREntity* child = ir_get_entity_const(ctx->ir, child_id);
        if (child != NULL && child->role == IR_ROLE_INIT) {
            if (cfg_visit_entity(ctx, child_id, state) != 0) {
                return -1;
            }
        }
        child_id = ir_get_next_sibling(ctx->ir, child_id);
    }

    EntityID cond_id = find_first_child_with_role(ctx->ir, for_id, IR_ROLE_CONDITION);
    bool has_update = has_child_with_role(ctx->ir, for_id, IR_ROLE_UPDATE);
    EntityID body_id = find_first_child_with_role(ctx->ir, for_id, IR_ROLE_BODY);

    BasicBlockID loop_header_bb = BB_INVALID_ID;
    FlowState body_state;
    flow_state_init(&body_state);

    int rc = 0;
    if (cond_id != IR_INVALID_ID) {
        inspect_subtree_status(ctx, cond_id);
        BasicBlockID bb_cond = start_leader_block(ctx, state);
        if (bb_cond == BB_INVALID_ID) {
            flow_state_destroy(&body_state);
            return -1;
        }
        if (cfg_block_append_stmt(ctx->cfg, bb_cond, cond_id) != 0) {
            ctx->oom_error = true;
            flow_state_destroy(&body_state);
            return -1;
        }
        ctx->cfg->blocks[bb_cond - 1].terminator_id = for_id;
        state->current_bb = BB_INVALID_ID;
        state->pending_count = 0;

        loop_header_bb = bb_cond;
        PendingExit true_exit = {
            .from_bb = bb_cond,
            .edge_type = EDGE_TRUE,
            .trigger_id = cond_id,
            .certainty = CFG_CERTAINTY_CONFIRMED,
            .is_back_edge = false
        };
        if (flow_state_add_pending(&body_state, true_exit) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
    } else {
        /* Omitted for-condition (`for (;;)`): unconditionally true in C */
        loop_header_bb = start_leader_block(ctx, state);
        if (loop_header_bb == BB_INVALID_ID) {
            flow_state_destroy(&body_state);
            return -1;
        }
        body_state.current_bb = loop_header_bb;
        state->current_bb = BB_INVALID_ID;
        state->pending_count = 0;
    }

    LoopSwitchCtx loop_ctx;
    memset(&loop_ctx, 0, sizeof(loop_ctx));
    loop_ctx.is_loop = true;
    loop_ctx.construct_id = for_id;
    loop_ctx.parent = ctx->control_stack;
    ctx->control_stack = &loop_ctx;

    if (rc == 0 && body_id != IR_INVALID_ID) {
        rc = cfg_visit_entity(ctx, body_id, &body_state);
    }

    ctx->control_stack = loop_ctx.parent;

    /* 3. Continuation / update latch: receives normal body end + all `continue` transfers */
    if (rc == 0) {
        if (flow_state_fold_current_to_pending(&body_state) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        for (size_t i = 0; rc == 0 && i < loop_ctx.continue_count; i++) {
            if (flow_state_add_pending(&body_state, loop_ctx.continue_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }

        if (rc == 0 && has_update) {
            BasicBlockID bb_update = start_leader_block(ctx, &body_state);
            if (bb_update == BB_INVALID_ID) {
                rc = -1;
            } else {
                EntityID u_id = ir_get_first_child(ctx->ir, for_id);
                while (rc == 0 && u_id != IR_INVALID_ID) {
                    const IREntity* u_ent = ir_get_entity_const(ctx->ir, u_id);
                    if (u_ent != NULL && u_ent->role == IR_ROLE_UPDATE) {
                        rc = cfg_visit_entity(ctx, u_id, &body_state);
                    }
                    u_id = ir_get_next_sibling(ctx->ir, u_id);
                }
                if (rc == 0 && flow_state_fold_current_to_pending(&body_state) != 0) {
                    ctx->oom_error = true;
                    rc = -1;
                }
            }
        }

        if (rc == 0 && flush_pending_to_block(ctx, &body_state, loop_header_bb, true) != 0) {
            rc = -1;
        }
    }

    /* 4. Loop exits: condition FALSE (when condition exists) + all `break` transfers */
    if (rc == 0) {
        if (cond_id != IR_INVALID_ID) {
            PendingExit false_exit = {
                .from_bb = loop_header_bb,
                .edge_type = EDGE_FALSE,
                .trigger_id = cond_id,
                .certainty = CFG_CERTAINTY_CONFIRMED,
                .is_back_edge = false
            };
            if (flow_state_add_pending(state, false_exit) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
        for (size_t i = 0; rc == 0 && i < loop_ctx.break_count; i++) {
            if (flow_state_add_pending(state, loop_ctx.break_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
    }

    flow_state_destroy(&body_state);
    free(loop_ctx.break_exits);
    free(loop_ctx.continue_exits);
    return rc;
}

static int cfg_handle_switch(CFGBuilderCtx* ctx, EntityID switch_id, FlowState* state) {
    EntityID cond_id = find_first_child_with_role(ctx->ir, switch_id, IR_ROLE_CONDITION);
    if (cond_id == IR_INVALID_ID) {
        ctx->has_partial_or_error = true;
    } else {
        inspect_subtree_status(ctx, cond_id);
    }

    BasicBlockID bb_switch = ensure_open_block(ctx, state);
    if (bb_switch == BB_INVALID_ID) {
        return -1;
    }
    if (cond_id != IR_INVALID_ID && cfg_block_append_stmt(ctx->cfg, bb_switch, cond_id) != 0) {
        ctx->oom_error = true;
        return -1;
    }
    ctx->cfg->blocks[bb_switch - 1].terminator_id = switch_id;
    state->current_bb = BB_INVALID_ID;
    state->pending_count = 0;

    LoopSwitchCtx sw_ctx;
    memset(&sw_ctx, 0, sizeof(sw_ctx));
    sw_ctx.is_switch = true;
    sw_ctx.construct_id = switch_id;
    sw_ctx.switch_cond_bb = bb_switch;
    sw_ctx.switch_has_default = false;
    sw_ctx.parent = ctx->control_stack;
    ctx->control_stack = &sw_ctx;

    FlowState body_state;
    flow_state_init(&body_state);

    int rc = 0;
    EntityID child_id = ir_get_first_child(ctx->ir, switch_id);
    while (rc == 0 && child_id != IR_INVALID_ID) {
        if (child_id != cond_id) {
            rc = cfg_visit_entity(ctx, child_id, &body_state);
        }
        child_id = ir_get_next_sibling(ctx->ir, child_id);
    }

    ctx->control_stack = sw_ctx.parent;

    if (rc == 0) {
        /* Last case falls out of the switch if not terminated by break/return/goto */
        if (flow_state_append_from(state, &body_state) != 0) {
            ctx->oom_error = true;
            rc = -1;
        }
        for (size_t i = 0; rc == 0 && i < sw_ctx.break_count; i++) {
            if (flow_state_add_pending(state, sw_ctx.break_exits[i]) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
        /* Switch without explicit `default:` can skip directly past the switch */
        if (rc == 0 && !sw_ctx.switch_has_default) {
            PendingExit no_match_exit = {
                .from_bb = bb_switch,
                .edge_type = EDGE_SWITCH_DEFAULT,
                .trigger_id = IR_INVALID_ID,
                .certainty = CFG_CERTAINTY_CONFIRMED,
                .is_back_edge = false
            };
            if (flow_state_add_pending(state, no_match_exit) != 0) {
                ctx->oom_error = true;
                rc = -1;
            }
        }
    }

    flow_state_destroy(&body_state);
    free(sw_ctx.break_exits);
    return rc;
}

static int cfg_handle_case_or_default(
    CFGBuilderCtx* ctx,
    EntityID entity_id,
    bool is_default,
    FlowState* state
) {
    inspect_subtree_status(ctx, entity_id);

    BasicBlockID target_bb = BB_INVALID_ID;
    if (state->current_bb != BB_INVALID_ID &&
        state->pending_count == 0 &&
        bb_contains_only_labels(ctx->cfg, ctx->ir, state->current_bb)) {
        target_bb = state->current_bb;
    } else {
        target_bb = start_leader_block(ctx, state);
    }
    if (target_bb == BB_INVALID_ID) {
        return -1;
    }

    if (cfg_block_append_stmt(ctx->cfg, target_bb, entity_id) != 0) {
        ctx->oom_error = true;
        return -1;
    }

    LoopSwitchCtx* sw = find_enclosing_switch(ctx->control_stack);
    if (sw == NULL) {
        ctx->has_partial_or_error = true;
    } else {
        if (is_default) {
            sw->switch_has_default = true;
        }
        if (cfg_add_edge_internal(
                ctx->cfg,
                sw->switch_cond_bb,
                target_bb,
                is_default ? EDGE_SWITCH_DEFAULT : EDGE_SWITCH_CASE,
                entity_id,
                CFG_CERTAINTY_CONFIRMED,
                false) == CFG_EDGE_INVALID_ID) {
            ctx->oom_error = true;
            return -1;
        }
    }

    /* Visit any non-CASE_VALUE children attached directly to CASE_STMT/DEFAULT_STMT */
    EntityID child_id = ir_get_first_child(ctx->ir, entity_id);
    while (child_id != IR_INVALID_ID) {
        const IREntity* child = ir_get_entity_const(ctx->ir, child_id);
        if (child != NULL && child->role != IR_ROLE_CASE_VALUE) {
            if (cfg_visit_entity(ctx, child_id, state) != 0) {
                return -1;
            }
        }
        child_id = ir_get_next_sibling(ctx->ir, child_id);
    }
    return 0;
}

static int cfg_visit_entity(CFGBuilderCtx* ctx, EntityID entity_id, FlowState* state) {
    const IREntity* entity = ir_get_entity_const(ctx->ir, entity_id);
    if (entity == NULL) {
        return 0;
    }

    if (entity->status != IR_STATUS_VALID) {
        ctx->has_partial_or_error = true;
    }

    if (is_non_executable_decl(entity->type)) {
        return 0;
    }

    switch (entity->type) {
        case IR_TYPE_COMPOUND_STMT:
            return cfg_visit_children_sequence(ctx, entity_id, state);

        case IR_TYPE_IF_STMT:
            return cfg_handle_if(ctx, entity_id, state);

        case IR_TYPE_WHILE_STMT:
            return cfg_handle_while(ctx, entity_id, state);

        case IR_TYPE_DO_WHILE_STMT:
            return cfg_handle_do_while(ctx, entity_id, state);

        case IR_TYPE_FOR_STMT:
            return cfg_handle_for(ctx, entity_id, state);

        case IR_TYPE_SWITCH_STMT:
            return cfg_handle_switch(ctx, entity_id, state);

        case IR_TYPE_CASE_STMT:
            return cfg_handle_case_or_default(ctx, entity_id, false, state);

        case IR_TYPE_DEFAULT_STMT:
            return cfg_handle_case_or_default(ctx, entity_id, true, state);

        case IR_TYPE_LABEL_STMT: {
            BasicBlockID bb_lbl = BB_INVALID_ID;
            if (state->current_bb != BB_INVALID_ID &&
                state->pending_count == 0 &&
                bb_contains_only_labels(ctx->cfg, ctx->ir, state->current_bb)) {
                bb_lbl = state->current_bb;
            } else {
                bb_lbl = start_leader_block(ctx, state);
            }
            if (bb_lbl == BB_INVALID_ID) {
                return -1;
            }
            if (record_label(ctx, entity->name, bb_lbl) != 0) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb_lbl, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            return cfg_visit_children_sequence(ctx, entity_id, state);
        }

        case IR_TYPE_RETURN_STMT: {
            inspect_subtree_status(ctx, entity_id);
            BasicBlockID bb = ensure_open_block(ctx, state);
            if (bb == BB_INVALID_ID) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            ctx->cfg->blocks[bb - 1].terminator_id = entity_id;
            if (cfg_add_edge_internal(
                    ctx->cfg,
                    bb,
                    ctx->cfg->exit_block,
                    EDGE_RETURN,
                    entity_id,
                    CFG_CERTAINTY_CONFIRMED,
                    false) == CFG_EDGE_INVALID_ID) {
                ctx->oom_error = true;
                return -1;
            }
            state->current_bb = BB_INVALID_ID;
            state->pending_count = 0;
            return 0;
        }

        case IR_TYPE_BREAK_STMT: {
            BasicBlockID bb = ensure_open_block(ctx, state);
            if (bb == BB_INVALID_ID) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            ctx->cfg->blocks[bb - 1].terminator_id = entity_id;

            LoopSwitchCtx* target_ctx = find_enclosing_breakable(ctx->control_stack);
            if (target_ctx != NULL) {
                PendingExit brk = {
                    .from_bb = bb,
                    .edge_type = EDGE_UNCONDITIONAL,
                    .trigger_id = entity_id,
                    .certainty = CFG_CERTAINTY_CONFIRMED,
                    .is_back_edge = false
                };
                if (pending_array_push(
                        &target_ctx->break_exits,
                        &target_ctx->break_count,
                        &target_ctx->break_capacity,
                        brk) != 0) {
                    ctx->oom_error = true;
                    return -1;
                }
            } else {
                ctx->has_partial_or_error = true;
                if (cfg_add_edge_internal(
                        ctx->cfg,
                        bb,
                        BB_INVALID_ID,
                        EDGE_UNKNOWN,
                        entity_id,
                        CFG_CERTAINTY_UNRESOLVED,
                        false) == CFG_EDGE_INVALID_ID) {
                    ctx->oom_error = true;
                    return -1;
                }
            }

            state->current_bb = BB_INVALID_ID;
            state->pending_count = 0;
            return 0;
        }

        case IR_TYPE_CONTINUE_STMT: {
            BasicBlockID bb = ensure_open_block(ctx, state);
            if (bb == BB_INVALID_ID) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            ctx->cfg->blocks[bb - 1].terminator_id = entity_id;

            LoopSwitchCtx* loop_ctx = find_enclosing_loop(ctx->control_stack);
            if (loop_ctx != NULL) {
                PendingExit cont = {
                    .from_bb = bb,
                    .edge_type = EDGE_UNCONDITIONAL,
                    .trigger_id = entity_id,
                    .certainty = CFG_CERTAINTY_CONFIRMED,
                    .is_back_edge = false
                };
                if (pending_array_push(
                        &loop_ctx->continue_exits,
                        &loop_ctx->continue_count,
                        &loop_ctx->continue_capacity,
                        cont) != 0) {
                    ctx->oom_error = true;
                    return -1;
                }
            } else {
                ctx->has_partial_or_error = true;
                if (cfg_add_edge_internal(
                        ctx->cfg,
                        bb,
                        BB_INVALID_ID,
                        EDGE_UNKNOWN,
                        entity_id,
                        CFG_CERTAINTY_UNRESOLVED,
                        false) == CFG_EDGE_INVALID_ID) {
                    ctx->oom_error = true;
                    return -1;
                }
            }

            state->current_bb = BB_INVALID_ID;
            state->pending_count = 0;
            return 0;
        }

        case IR_TYPE_GOTO_STMT: {
            BasicBlockID bb = ensure_open_block(ctx, state);
            if (bb == BB_INVALID_ID) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            ctx->cfg->blocks[bb - 1].terminator_id = entity_id;
            if (record_goto(ctx, bb, entity_id, entity->name) != 0) {
                return -1;
            }

            state->current_bb = BB_INVALID_ID;
            state->pending_count = 0;
            return 0;
        }

        default: {
            /* Straight-line statement, local variable declaration, or root expression */
            inspect_subtree_status(ctx, entity_id);
            BasicBlockID bb = ensure_open_block(ctx, state);
            if (bb == BB_INVALID_ID) {
                return -1;
            }
            if (cfg_block_append_stmt(ctx->cfg, bb, entity_id) != 0) {
                ctx->oom_error = true;
                return -1;
            }
            return 0;
        }
    }
}

static int resolve_pending_gotos(CFGBuilderCtx* ctx) {
    for (size_t i = 0; i < ctx->goto_count; i++) {
        const PendingGoto* g = &ctx->gotos[i];
        BasicBlockID target_bb = BB_INVALID_ID;

        if (g->target_label != NULL && g->target_label[0] != '\0') {
            for (size_t j = 0; j < ctx->label_count; j++) {
                if (strcmp(ctx->labels[j].name, g->target_label) == 0) {
                    target_bb = ctx->labels[j].block_id;
                    break;
                }
            }
        }

        if (target_bb != BB_INVALID_ID) {
            if (cfg_add_edge_internal(
                    ctx->cfg,
                    g->source_bb,
                    target_bb,
                    EDGE_UNCONDITIONAL,
                    g->goto_entity_id,
                    CFG_CERTAINTY_CONFIRMED,
                    false) == CFG_EDGE_INVALID_ID) {
                ctx->oom_error = true;
                return -1;
            }
        } else {
            ctx->has_partial_or_error = true;
            if (cfg_add_edge_internal(
                    ctx->cfg,
                    g->source_bb,
                    BB_INVALID_ID,
                    EDGE_UNKNOWN,
                    g->goto_entity_id,
                    CFG_CERTAINTY_UNRESOLVED,
                    false) == CFG_EDGE_INVALID_ID) {
                ctx->oom_error = true;
                return -1;
            }
        }
    }
    return 0;
}

/*
 * ============================================================================
 * Reachability & Cycle Back-Edge Pass
 * ============================================================================
 */

static void cfg_dfs_reachability(CFG* cfg, BasicBlockID bb_id, uint8_t* colors) {
    colors[bb_id - 1] = 1; /* Gray: currently on DFS recursion stack */
    BasicBlock* bb = &cfg->blocks[bb_id - 1];
    bb->is_reachable = true;

    for (size_t i = 0; i < bb->outgoing_count; i++) {
        CFGEdgeID eid = bb->outgoing_edges[i];
        if (eid == CFG_EDGE_INVALID_ID || (size_t)eid > cfg->edge_count) {
            continue;
        }
        CFGEdge* edge = &cfg->edges[eid - 1];
        if (edge->target == BB_INVALID_ID || (size_t)edge->target > cfg->block_count) {
            continue;
        }

        uint8_t target_color = colors[edge->target - 1];
        if (target_color == 1) {
            edge->is_back_edge = true;
        } else if (target_color == 0) {
            cfg_dfs_reachability(cfg, edge->target, colors);
        }
    }

    colors[bb_id - 1] = 2; /* Black: finished */
}

int cfg_compute_reachability(CFG* cfg) {
    if (cfg == NULL || cfg->entry_block == BB_INVALID_ID ||
        (size_t)cfg->entry_block > cfg->block_count) {
        return -1;
    }

    for (size_t i = 0; i < cfg->block_count; i++) {
        cfg->blocks[i].is_reachable = false;
    }

    uint8_t* colors = (uint8_t*)calloc(cfg->block_count, sizeof(uint8_t));
    if (colors == NULL) {
        return -1;
    }

    cfg_dfs_reachability(cfg, cfg->entry_block, colors);
    free(colors);
    return 0;
}

/*
 * ============================================================================
 * Core Function CFG Builder
 * ============================================================================
 */

static int cfg_populate_function(CFG* out_cfg, CfgID cfg_id, const IR* ir, EntityID function_id) {
    if (out_cfg == NULL || ir == NULL || function_id == IR_INVALID_ID) {
        return -1;
    }

    const IREntity* fn = ir_get_entity_const(ir, function_id);
    if (fn == NULL || fn->type != IR_TYPE_FUNCTION_DEF) {
        return -1;
    }

    memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->id = cfg_id;
    out_cfg->function_id = function_id;
    out_cfg->abstraction = ABSTRACTION_IR;
    out_cfg->status = CFG_STATUS_UNANALYZED;

    out_cfg->entry_block = cfg_alloc_block(out_cfg, BB_KIND_ENTRY);
    out_cfg->exit_block = cfg_alloc_block(out_cfg, BB_KIND_EXIT);
    if (out_cfg->entry_block == BB_INVALID_ID || out_cfg->exit_block == BB_INVALID_ID) {
        cfg_free_contents(out_cfg);
        return -1;
    }

    CFGBuilderCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ir = ir;
    ctx.cfg = out_cfg;

    if (fn->status != IR_STATUS_VALID) {
        ctx.has_partial_or_error = true;
    }
    if (fn->parent_id != IR_INVALID_ID) {
        const IREntity* parent_ent = ir_get_entity_const(ir, fn->parent_id);
        if (parent_ent != NULL && parent_ent->status != IR_STATUS_VALID) {
            ctx.has_partial_or_error = true;
        }
    }

    FlowState state;
    flow_state_init(&state);
    PendingExit initial_entry = {
        .from_bb = out_cfg->entry_block,
        .edge_type = EDGE_UNCONDITIONAL,
        .trigger_id = IR_INVALID_ID,
        .certainty = CFG_CERTAINTY_CONFIRMED,
        .is_back_edge = false
    };

    int rc = 0;
    if (flow_state_add_pending(&state, initial_entry) != 0) {
        rc = -1;
    }

    if (rc == 0) {
        rc = cfg_visit_children_sequence(&ctx, function_id, &state);
    }

    /* Connect any fallthrough reaching the end of the function body into exit_block */
    if (rc == 0) {
        if (flow_state_fold_current_to_pending(&state) != 0) {
            rc = -1;
        }
        if (rc == 0 && flush_pending_to_block(&ctx, &state, out_cfg->exit_block, false) != 0) {
            rc = -1;
        }
    }

    if (rc == 0) {
        rc = resolve_pending_gotos(&ctx);
    }

    if (rc == 0) {
        rc = cfg_compute_reachability(out_cfg);
    }

    flow_state_destroy(&state);
    free(ctx.labels);
    free(ctx.gotos);

    if (rc != 0 || ctx.oom_error) {
        cfg_free_contents(out_cfg);
        return -1;
    }

    out_cfg->status = ctx.has_partial_or_error ? CFG_STATUS_PARTIAL : CFG_STATUS_COMPLETE;
    return 0;
}

/*
 * ============================================================================
 * Public Standalone CFG API
 * ============================================================================
 */

CFG* cfg_build_function(const IR* ir, EntityID function_id) {
    CFG* cfg = (CFG*)calloc(1, sizeof(CFG));
    if (cfg == NULL) {
        return NULL;
    }

    if (cfg_populate_function(cfg, (CfgID)1, ir, function_id) != 0) {
        free(cfg);
        return NULL;
    }

    return cfg;
}

void cfg_destroy(CFG* cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg_free_contents(cfg);
    free(cfg);
}

const BasicBlock* cfg_get_block(const CFG* cfg, BasicBlockID block_id) {
    if (cfg == NULL || block_id == BB_INVALID_ID || (size_t)block_id > cfg->block_count) {
        return NULL;
    }
    return &cfg->blocks[block_id - 1];
}

const CFGEdge* cfg_get_edge(const CFG* cfg, CFGEdgeID edge_id) {
    if (cfg == NULL || edge_id == CFG_EDGE_INVALID_ID || (size_t)edge_id > cfg->edge_count) {
        return NULL;
    }
    return &cfg->edges[edge_id - 1];
}

size_t cfg_block_count(const CFG* cfg) {
    return cfg != NULL ? cfg->block_count : 0;
}

size_t cfg_edge_count(const CFG* cfg) {
    return cfg != NULL ? cfg->edge_count : 0;
}

bool cfg_has_unreturned_exit_path(const CFG* cfg) {
    const BasicBlock* exit_bb = cfg_get_block(cfg, cfg != NULL ? cfg->exit_block : BB_INVALID_ID);
    if (exit_bb == NULL) {
        return false;
    }

    for (size_t i = 0; i < exit_bb->incoming_count; i++) {
        const CFGEdge* edge = cfg_get_edge(cfg, exit_bb->incoming_edges[i]);
        if (edge == NULL || edge->type == EDGE_RETURN) {
            continue;
        }
        const BasicBlock* pred = cfg_get_block(cfg, edge->source);
        if (pred != NULL && pred->is_reachable) {
            return true;
        }
    }
    return false;
}

/*
 * ============================================================================
 * CFG–DFG / PDG Integration Contract Helpers
 * ============================================================================
 */

static BasicBlockID cfg_find_direct_block_for_entity(const CFG* cfg, EntityID entity_id) {
    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* bb = &cfg->blocks[i];
        if (bb->terminator_id == entity_id) {
            return bb->id;
        }
        for (size_t j = 0; j < bb->statement_count; j++) {
            if (bb->statements[j] == entity_id) {
                return bb->id;
            }
        }
    }
    return BB_INVALID_ID;
}

static bool is_multi_block_container(IRType type) {
    switch (type) {
        case IR_TYPE_TRANSLATION_UNIT:
        case IR_TYPE_FUNCTION:
        case IR_TYPE_FUNCTION_DEF:
        case IR_TYPE_FUNCTION_DECL:
        case IR_TYPE_COMPOUND_STMT:
        case IR_TYPE_IF_STMT:
        case IR_TYPE_SWITCH_STMT:
        case IR_TYPE_FOR_STMT:
        case IR_TYPE_WHILE_STMT:
        case IR_TYPE_DO_WHILE_STMT:
            return true;
        default:
            return false;
    }
}

BasicBlockID cfg_find_block_for_entity(const CFG* cfg, const IR* ir, EntityID entity_id) {
    if (cfg == NULL || entity_id == IR_INVALID_ID) {
        return BB_INVALID_ID;
    }

    BasicBlockID direct = cfg_find_direct_block_for_entity(cfg, entity_id);
    if (direct != BB_INVALID_ID || ir == NULL) {
        return direct;
    }

    EntityID cur_id = entity_id;
    size_t guard = 0;
    size_t limit = ir_entity_count(ir);
    while (cur_id != IR_INVALID_ID && guard <= limit) {
        const IREntity* ent = ir_get_entity_const(ir, cur_id);
        if (ent == NULL || is_multi_block_container(ent->type)) {
            break;
        }
        BasicBlockID found = cfg_find_direct_block_for_entity(cfg, cur_id);
        if (found != BB_INVALID_ID) {
            return found;
        }
        cur_id = ent->parent_id;
        guard++;
    }
    return BB_INVALID_ID;
}

size_t cfg_block_predecessor_count(const CFG* cfg, BasicBlockID block_id) {
    const BasicBlock* bb = cfg_get_block(cfg, block_id);
    return bb != NULL ? bb->incoming_count : 0;
}

BasicBlockID cfg_block_get_predecessor(
    const CFG* cfg,
    BasicBlockID block_id,
    size_t index,
    CFGEdgeID* out_edge_id
) {
    if (out_edge_id != NULL) {
        *out_edge_id = CFG_EDGE_INVALID_ID;
    }

    const BasicBlock* bb = cfg_get_block(cfg, block_id);
    if (bb == NULL || index >= bb->incoming_count) {
        return BB_INVALID_ID;
    }

    CFGEdgeID eid = bb->incoming_edges[index];
    const CFGEdge* edge = cfg_get_edge(cfg, eid);
    if (edge == NULL) {
        return BB_INVALID_ID;
    }

    if (out_edge_id != NULL) {
        *out_edge_id = eid;
    }
    return edge->source;
}

size_t cfg_block_successor_count(const CFG* cfg, BasicBlockID block_id) {
    const BasicBlock* bb = cfg_get_block(cfg, block_id);
    return bb != NULL ? bb->outgoing_count : 0;
}

BasicBlockID cfg_block_get_successor(
    const CFG* cfg,
    BasicBlockID block_id,
    size_t index,
    CFGEdgeID* out_edge_id
) {
    if (out_edge_id != NULL) {
        *out_edge_id = CFG_EDGE_INVALID_ID;
    }

    const BasicBlock* bb = cfg_get_block(cfg, block_id);
    if (bb == NULL || index >= bb->outgoing_count) {
        return BB_INVALID_ID;
    }

    CFGEdgeID eid = bb->outgoing_edges[index];
    const CFGEdge* edge = cfg_get_edge(cfg, eid);
    if (edge == NULL) {
        return BB_INVALID_ID;
    }

    if (out_edge_id != NULL) {
        *out_edge_id = eid;
    }
    return edge->target;
}

/*
 * ============================================================================
 * Structural Graph Validation
 * ============================================================================
 */

static bool adj_contains_edge(const CFGEdgeID* list, size_t count, CFGEdgeID target) {
    for (size_t i = 0; i < count; i++) {
        if (list[i] == target) {
            return true;
        }
    }
    return false;
}

static int fail_validation(
    CFGValidationResult* res,
    CFGValidationCode code,
    BasicBlockID bb_id,
    CFGEdgeID edge_id
) {
    if (res != NULL) {
        res->is_valid = false;
        res->code = code;
        res->offending_block_id = bb_id;
        res->offending_edge_id = edge_id;
    }
    return -1;
}

int cfg_validate(const CFG* cfg, const IR* ir, CFGValidationResult* out_result) {
    CFGValidationResult local;
    memset(&local, 0, sizeof(local));
    local.is_valid = true;
    local.code = CFG_VALID_OK;

    if (cfg == NULL) {
        if (out_result != NULL) {
            *out_result = local;
        }
        return fail_validation(out_result, CFG_VALID_ERR_NULL, BB_INVALID_ID, CFG_EDGE_INVALID_ID);
    }

    if (cfg->id == CFG_INVALID_ID ||
        cfg->function_id == IR_INVALID_ID ||
        cfg->abstraction == ABSTRACTION_INVALID ||
        cfg->status == CFG_STATUS_INVALID) {
        if (out_result != NULL) *out_result = local;
        return fail_validation(out_result, CFG_VALID_ERR_IDENTITY, BB_INVALID_ID, CFG_EDGE_INVALID_ID);
    }

    if (cfg->entry_block == BB_INVALID_ID || (size_t)cfg->entry_block > cfg->block_count ||
        cfg->exit_block == BB_INVALID_ID || (size_t)cfg->exit_block > cfg->block_count ||
        cfg->entry_block == cfg->exit_block) {
        if (out_result != NULL) *out_result = local;
        return fail_validation(out_result, CFG_VALID_ERR_ENTRY_EXIT, BB_INVALID_ID, CFG_EDGE_INVALID_ID);
    }

    const BasicBlock* entry_bb = &cfg->blocks[cfg->entry_block - 1];
    const BasicBlock* exit_bb = &cfg->blocks[cfg->exit_block - 1];
    if (entry_bb->kind != BB_KIND_ENTRY || entry_bb->incoming_count != 0 ||
        exit_bb->kind != BB_KIND_EXIT || exit_bb->outgoing_count != 0) {
        if (out_result != NULL) *out_result = local;
        return fail_validation(out_result, CFG_VALID_ERR_ENTRY_EXIT, entry_bb->id, CFG_EDGE_INVALID_ID);
    }

    if (ir != NULL) {
        const IREntity* fn = ir_get_entity_const(ir, cfg->function_id);
        if (fn == NULL || fn->type != IR_TYPE_FUNCTION_DEF) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_IR_REFERENCE, BB_INVALID_ID, CFG_EDGE_INVALID_ID);
        }
    }

    /* Validate edges & bidirectional block adjacency */
    for (size_t i = 0; i < cfg->edge_count; i++) {
        const CFGEdge* e = &cfg->edges[i];
        CFGEdgeID expected_id = (CFGEdgeID)(i + 1);
        if (e->id != expected_id || e->type == EDGE_INVALID || e->certainty == CFG_CERTAINTY_INVALID) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_IDENTITY, BB_INVALID_ID, expected_id);
        }

        if (e->source == BB_INVALID_ID || (size_t)e->source > cfg->block_count) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_EDGE_ENDPOINT, e->source, e->id);
        }

        if (e->target == BB_INVALID_ID) {
            if (e->certainty != CFG_CERTAINTY_UNRESOLVED || cfg->status != CFG_STATUS_PARTIAL) {
                if (out_result != NULL) *out_result = local;
                return fail_validation(out_result, CFG_VALID_ERR_EDGE_ENDPOINT, e->source, e->id);
            }
            local.unresolved_edge_count++;
        } else {
            if ((size_t)e->target > cfg->block_count) {
                if (out_result != NULL) *out_result = local;
                return fail_validation(out_result, CFG_VALID_ERR_EDGE_ENDPOINT, e->target, e->id);
            }
            const BasicBlock* dst = &cfg->blocks[e->target - 1];
            if (!adj_contains_edge(dst->incoming_edges, dst->incoming_count, e->id)) {
                if (out_result != NULL) *out_result = local;
                return fail_validation(out_result, CFG_VALID_ERR_ADJACENCY, dst->id, e->id);
            }
        }

        const BasicBlock* src = &cfg->blocks[e->source - 1];
        if (!adj_contains_edge(src->outgoing_edges, src->outgoing_count, e->id)) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_ADJACENCY, src->id, e->id);
        }

        if (ir != NULL && e->trigger_id != IR_INVALID_ID &&
            ir_get_entity_const(ir, e->trigger_id) == NULL) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_IR_REFERENCE, e->source, e->id);
        }
    }

    /* Validate basic blocks, statement IR refs, and terminator/branch semantics */
    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* bb = &cfg->blocks[i];
        BasicBlockID expected_bb_id = (BasicBlockID)(i + 1);
        if (bb->id != expected_bb_id || bb->kind == BB_KIND_INVALID) {
            if (out_result != NULL) *out_result = local;
            return fail_validation(out_result, CFG_VALID_ERR_IDENTITY, expected_bb_id, CFG_EDGE_INVALID_ID);
        }

        if (!bb->is_reachable) {
            local.unreachable_block_count++;
        }

        for (size_t j = 0; j < bb->incoming_count; j++) {
            const CFGEdge* e = cfg_get_edge(cfg, bb->incoming_edges[j]);
            if (e == NULL || e->target != bb->id) {
                if (out_result != NULL) *out_result = local;
                return fail_validation(out_result, CFG_VALID_ERR_ADJACENCY, bb->id, bb->incoming_edges[j]);
            }
        }

        for (size_t j = 0; j < bb->outgoing_count; j++) {
            const CFGEdge* e = cfg_get_edge(cfg, bb->outgoing_edges[j]);
            if (e == NULL || e->source != bb->id) {
                if (out_result != NULL) *out_result = local;
                return fail_validation(out_result, CFG_VALID_ERR_ADJACENCY, bb->id, bb->outgoing_edges[j]);
            }
        }

        if (ir != NULL) {
            for (size_t j = 0; j < bb->statement_count; j++) {
                if (ir_get_entity_const(ir, bb->statements[j]) == NULL) {
                    if (out_result != NULL) *out_result = local;
                    return fail_validation(out_result, CFG_VALID_ERR_IR_REFERENCE, bb->id, CFG_EDGE_INVALID_ID);
                }
            }

            if (bb->terminator_id != IR_INVALID_ID) {
                const IREntity* term = ir_get_entity_const(ir, bb->terminator_id);
                if (term == NULL) {
                    if (out_result != NULL) *out_result = local;
                    return fail_validation(out_result, CFG_VALID_ERR_IR_REFERENCE, bb->id, CFG_EDGE_INVALID_ID);
                }

                if (term->type == IR_TYPE_RETURN_STMT) {
                    const CFGEdge* out_e = (bb->outgoing_count == 1)
                        ? cfg_get_edge(cfg, bb->outgoing_edges[0])
                        : NULL;
                    if (out_e == NULL || out_e->type != EDGE_RETURN || out_e->target != cfg->exit_block) {
                        if (out_result != NULL) *out_result = local;
                        return fail_validation(out_result, CFG_VALID_ERR_TERMINATOR_SUCCESSOR, bb->id, CFG_EDGE_INVALID_ID);
                    }
                } else if (term->type == IR_TYPE_BREAK_STMT ||
                           term->type == IR_TYPE_CONTINUE_STMT ||
                           term->type == IR_TYPE_GOTO_STMT) {
                    if (bb->outgoing_count != 1) {
                        if (out_result != NULL) *out_result = local;
                        return fail_validation(out_result, CFG_VALID_ERR_TERMINATOR_SUCCESSOR, bb->id, CFG_EDGE_INVALID_ID);
                    }
                } else if (term->type == IR_TYPE_IF_STMT ||
                           term->type == IR_TYPE_WHILE_STMT ||
                           term->type == IR_TYPE_DO_WHILE_STMT ||
                           term->type == IR_TYPE_FOR_STMT) {
                    bool has_true = false;
                    bool has_false = false;
                    for (size_t j = 0; j < bb->outgoing_count; j++) {
                        const CFGEdge* out_e = cfg_get_edge(cfg, bb->outgoing_edges[j]);
                        if (out_e != NULL && out_e->type == EDGE_TRUE) has_true = true;
                        if (out_e != NULL && out_e->type == EDGE_FALSE) has_false = true;
                    }
                    if (bb->outgoing_count != 2 || !has_true || !has_false) {
                        if (out_result != NULL) *out_result = local;
                        return fail_validation(out_result, CFG_VALID_ERR_BRANCH_SUCCESSORS, bb->id, CFG_EDGE_INVALID_ID);
                    }
                } else if (term->type == IR_TYPE_SWITCH_STMT) {
                    if (bb->outgoing_count < 1) {
                        if (out_result != NULL) *out_result = local;
                        return fail_validation(out_result, CFG_VALID_ERR_BRANCH_SUCCESSORS, bb->id, CFG_EDGE_INVALID_ID);
                    }
                }
            }
        }
    }

    if (out_result != NULL) {
        *out_result = local;
    }
    return 0;
}

/*
 * ============================================================================
 * Multi-Function CFGTable Implementation
 * ============================================================================
 */

static int ensure_table_cfgs_capacity(CFGTable* table) {
    if (table->cfg_count < table->cfg_capacity) {
        return 0;
    }

    size_t new_cap = (table->cfg_capacity == 0)
        ? CFG_INITIAL_TABLE_CAPACITY
        : (table->cfg_capacity * 2);
    if (new_cap < table->cfg_capacity || new_cap > SIZE_MAX / sizeof(CFG)) {
        return -1;
    }

    CFG* grown = (CFG*)realloc(table->cfgs, new_cap * sizeof(CFG));
    if (grown == NULL) {
        return -1;
    }

    table->cfgs = grown;
    table->cfg_capacity = new_cap;
    return 0;
}

static int ensure_func_map_capacity(CFGTable* table, EntityID function_id) {
    if (function_id == IR_INVALID_ID || (uint64_t)function_id > (uint64_t)(SIZE_MAX / sizeof(CfgID))) {
        return -1;
    }

    size_t needed = (size_t)function_id;
    if (needed <= table->func_map_capacity) {
        return 0;
    }

    size_t new_cap = (table->func_map_capacity == 0)
        ? CFG_INITIAL_FUNC_MAP_CAPACITY
        : table->func_map_capacity;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    if (new_cap > SIZE_MAX / sizeof(CfgID)) {
        return -1;
    }

    CfgID* grown = (CfgID*)realloc(table->func_to_cfg, new_cap * sizeof(CfgID));
    if (grown == NULL) {
        return -1;
    }

    memset(
        grown + table->func_map_capacity,
        0,
        (new_cap - table->func_map_capacity) * sizeof(CfgID)
    );
    table->func_to_cfg = grown;
    table->func_map_capacity = new_cap;
    return 0;
}

CFGTable* cfg_table_create(void) {
    return (CFGTable*)calloc(1, sizeof(CFGTable));
}

void cfg_table_destroy(CFGTable* table) {
    if (table == NULL) {
        return;
    }

    for (size_t i = 0; i < table->cfg_count; i++) {
        cfg_free_contents(&table->cfgs[i]);
    }
    free(table->cfgs);
    free(table->func_to_cfg);
    free(table);
}

CfgID cfg_table_build_function(CFGTable* table, const IR* ir, EntityID function_id) {
    if (table == NULL || ir == NULL || function_id == IR_INVALID_ID) {
        return CFG_INVALID_ID;
    }

    if ((size_t)function_id <= table->func_map_capacity) {
        CfgID existing = table->func_to_cfg[(size_t)function_id - 1];
        if (existing != CFG_INVALID_ID) {
            return existing;
        }
    }

    if (table->cfg_count >= (size_t)UINT32_MAX ||
        ensure_table_cfgs_capacity(table) != 0 ||
        ensure_func_map_capacity(table, function_id) != 0) {
        return CFG_INVALID_ID;
    }

    CfgID new_id = (CfgID)(table->cfg_count + 1);
    CFG temp;
    if (cfg_populate_function(&temp, new_id, ir, function_id) != 0) {
        return CFG_INVALID_ID;
    }

    table->cfgs[table->cfg_count++] = temp;
    table->func_to_cfg[(size_t)function_id - 1] = new_id;
    return new_id;
}

int cfg_table_build_from_ir(CFGTable* table, const IR* ir) {
    if (table == NULL || ir == NULL) {
        return -1;
    }

    int built_count = 0;
    size_t entity_total = ir_entity_count(ir);
    for (EntityID id = 1; id <= (EntityID)entity_total; id++) {
        const IREntity* ent = ir_get_entity_const(ir, id);
        if (ent != NULL && ent->type == IR_TYPE_FUNCTION_DEF) {
            if (cfg_table_build_function(table, ir, id) == CFG_INVALID_ID) {
                return -1;
            }
            built_count++;
        }
    }
    return built_count;
}

const CFG* cfg_table_get(const CFGTable* table, CfgID cfg_id) {
    if (table == NULL || cfg_id == CFG_INVALID_ID || (size_t)cfg_id > table->cfg_count) {
        return NULL;
    }
    return &table->cfgs[cfg_id - 1];
}

const CFG* cfg_table_get_for_function(const CFGTable* table, EntityID function_id) {
    if (table == NULL || function_id == IR_INVALID_ID ||
        (size_t)function_id > table->func_map_capacity) {
        return NULL;
    }
    CfgID cfg_id = table->func_to_cfg[(size_t)function_id - 1];
    return cfg_table_get(table, cfg_id);
}

size_t cfg_table_count(const CFGTable* table) {
    return table != NULL ? table->cfg_count : 0;
}
