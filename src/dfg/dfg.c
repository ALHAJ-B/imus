#include "../../include/dfg/dfg.h"

#include <stdlib.h>
#include <string.h>

#define DFG_INITIAL_NODE_CAPACITY       16
#define DFG_INITIAL_ARC_CAPACITY        24
#define DFG_INITIAL_LOC_CAPACITY        8
#define DFG_INITIAL_ADJ_CAPACITY        4
#define DFG_INITIAL_VAR_CAPACITY        16
#define DFG_INITIAL_TABLE_CAPACITY      16
#define DFG_INITIAL_FUNC_MAP_CAPACITY   64
#define DFG_MAX_INLINE_TARGETS          8

/*
 * ============================================================================
 * Internal Builder Types
 * ============================================================================
 */

typedef struct {
    MemoryLocationID ids[DFG_MAX_INLINE_TARGETS];
    size_t count;
    bool has_unknown;
} LocTargetSet;

typedef struct {
    EntityID entity_id;
    bool is_memory_tracked;
    bool is_parameter;
    MemoryLocationID stack_or_global_loc;
    LocTargetSet current_pts;       /* Points-to summary for direct pointer variables */
} TrackedVar;

typedef struct {
    DFGNodeID consumer_node;
    uint32_t operand_index;
    bool has_operand_index;
    bool is_callee_target;
    BasicBlockID block_id;
    size_t var_index;
} DeferredVarUse;

typedef struct {
    DFGNodeID node_id;
    BasicBlockID block_id;
    LocTargetSet targets;
    bool is_weak_call_effect;
    bool is_unknown_callee;
    bool is_unknown_entry_seed;
} MemAccessEvent;

typedef struct {
    DFGNodeID value_node;
    LocTargetSet pts;
} EvalResult;

typedef struct {
    bool is_direct_var;
    bool force_block_entry_def;
    size_t var_index;
    EvalResult eval;
} OperandSource;

typedef struct {
    bool is_direct_var;
    size_t var_index;
    EntityID var_entity_id;
    bool has_addr_src;
    OperandSource addr_src;         /* Address/index computation feeding LOAD/STORE */
    LocTargetSet mem_targets;
} LValueInfo;

typedef struct {
    const IR* ir;
    const CFG* cfg;
    DFG* dfg;
    EntityID function_id;

    TrackedVar* vars;
    size_t var_count;
    size_t var_capacity;

    /* Per-block latest definition for direct variables: [block_count * var_count] */
    DFGNodeID* block_out_defs;
    DFGNodeID* block_phi_nodes;
    DFGNodeID* active_block_defs;

    /* Points-to summary indexed by (node_id - 1) */
    LocTargetSet* node_pts;
    size_t node_pts_capacity;

    DeferredVarUse* deferred_uses;
    size_t deferred_use_count;
    size_t deferred_use_capacity;

    /* Ordered memory events per block for forward reaching-writes pass */
    MemAccessEvent* mem_writes;
    size_t mem_write_count;
    size_t mem_write_capacity;

    MemAccessEvent* mem_reads;
    size_t mem_read_count;
    size_t mem_read_capacity;

    /* Per-block sequence of memory event indices (positive = write+1, negative = -(read+1)) */
    int32_t** block_mem_events;
    size_t* block_mem_event_counts;
    size_t* block_mem_event_caps;

    bool has_partial_or_error;
    bool oom_error;
} DFGBuilderCtx;

struct DFGTable {
    DFG* dfgs;                      /* Contiguous array indexed by (dfg_id - 1) */
    size_t dfg_count;
    size_t dfg_capacity;

    DfgID* func_to_dfg;             /* Contiguous array indexed by (function_id - 1) */
    size_t func_map_capacity;
};

/*
 * ============================================================================
 * Target Set & Cleanup Helpers
 * ============================================================================
 */

static void loc_set_clear(LocTargetSet* set) {
    set->count = 0;
    set->has_unknown = false;
}

static void loc_set_add(LocTargetSet* set, MemoryLocationID loc_id, MemoryLocationID unknown_id) {
    if (loc_id == MEM_LOC_INVALID_ID) {
        return;
    }
    if (loc_id == unknown_id) {
        set->has_unknown = true;
    }
    for (size_t i = 0; i < set->count; i++) {
        if (set->ids[i] == loc_id) {
            return;
        }
    }
    if (set->count < DFG_MAX_INLINE_TARGETS) {
        set->ids[set->count++] = loc_id;
    } else {
        set->has_unknown = true;
    }
}

static void loc_set_merge(LocTargetSet* dst, const LocTargetSet* src, MemoryLocationID unknown_id) {
    if (src->has_unknown) {
        dst->has_unknown = true;
    }
    for (size_t i = 0; i < src->count; i++) {
        loc_set_add(dst, src->ids[i], unknown_id);
    }
}

static bool loc_set_equals(const LocTargetSet* a, const LocTargetSet* b) {
    if (a->has_unknown != b->has_unknown || a->count != b->count) {
        return false;
    }
    for (size_t i = 0; i < a->count; i++) {
        bool found = false;
        for (size_t j = 0; j < b->count; j++) {
            if (a->ids[i] == b->ids[j]) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static void dfg_free_node_contents(DFGNode* node) {
    if (node == NULL) {
        return;
    }
    free(node->incoming_arcs);
    free(node->outgoing_arcs);
    memset(node, 0, sizeof(*node));
}

static void dfg_free_contents(DFG* dfg) {
    if (dfg == NULL) {
        return;
    }
    for (size_t i = 0; i < dfg->node_count; i++) {
        dfg_free_node_contents(&dfg->nodes[i]);
    }
    free(dfg->nodes);
    free(dfg->arcs);
    free(dfg->locations);
    memset(dfg, 0, sizeof(*dfg));
}

/*
 * ============================================================================
 * Core Graph Element Allocation (Nodes, Arcs, Memory Locations)
 * ============================================================================
 */

static int dfg_adj_push(DFGArcID** arr, size_t* count, size_t* capacity, DFGArcID arc_id) {
    if (*count >= *capacity) {
        size_t new_cap = (*capacity == 0) ? DFG_INITIAL_ADJ_CAPACITY : (*capacity * 2);
        if (new_cap < *capacity || new_cap > SIZE_MAX / sizeof(DFGArcID)) {
            return -1;
        }
        DFGArcID* grown = (DFGArcID*)realloc(*arr, new_cap * sizeof(DFGArcID));
        if (grown == NULL) {
            return -1;
        }
        *arr = grown;
        *capacity = new_cap;
    }
    (*arr)[(*count)++] = arc_id;
    return 0;
}

static int ensure_node_pts_capacity(DFGBuilderCtx* ctx, DFGNodeID node_id) {
    size_t needed = (size_t)node_id;
    if (needed <= ctx->node_pts_capacity) {
        return 0;
    }
    size_t new_cap = ctx->node_pts_capacity == 0 ? DFG_INITIAL_NODE_CAPACITY : ctx->node_pts_capacity;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    LocTargetSet* grown = (LocTargetSet*)realloc(ctx->node_pts, new_cap * sizeof(LocTargetSet));
    if (grown == NULL) {
        ctx->oom_error = true;
        return -1;
    }
    memset(
        grown + ctx->node_pts_capacity,
        0,
        (new_cap - ctx->node_pts_capacity) * sizeof(LocTargetSet)
    );
    ctx->node_pts = grown;
    ctx->node_pts_capacity = new_cap;
    return 0;
}

static DFGNodeID dfg_add_node(
    DFGBuilderCtx* ctx,
    DFGOperation op,
    EntityID ir_entity_id,
    EntityID variable_id,
    MemoryLocationID mem_loc_id,
    BasicBlockID block_id,
    TypeID type_id
) {
    DFG* dfg = ctx->dfg;
    if (dfg == NULL || op == DFG_OP_INVALID || dfg->node_count >= (size_t)UINT32_MAX) {
        return DFG_NODE_INVALID_ID;
    }

    if (dfg->node_count >= dfg->node_capacity) {
        size_t new_cap = (dfg->node_capacity == 0)
            ? DFG_INITIAL_NODE_CAPACITY
            : (dfg->node_capacity * 2);
        if (new_cap < dfg->node_capacity || new_cap > SIZE_MAX / sizeof(DFGNode)) {
            ctx->oom_error = true;
            return DFG_NODE_INVALID_ID;
        }
        DFGNode* grown = (DFGNode*)realloc(dfg->nodes, new_cap * sizeof(DFGNode));
        if (grown == NULL) {
            ctx->oom_error = true;
            return DFG_NODE_INVALID_ID;
        }
        dfg->nodes = grown;
        dfg->node_capacity = new_cap;
    }

    DFGNodeID new_id = (DFGNodeID)(dfg->node_count + 1);
    if (ensure_node_pts_capacity(ctx, new_id) != 0) {
        return DFG_NODE_INVALID_ID;
    }

    DFGNode* node = &dfg->nodes[dfg->node_count++];
    memset(node, 0, sizeof(*node));
    node->id = new_id;
    node->op = op;
    node->ir_entity_id = ir_entity_id;
    node->variable_id = variable_id;
    node->mem_loc_id = mem_loc_id;
    node->block_id = block_id;
    node->type_id = type_id;
    return new_id;
}

static DFGArcID dfg_add_arc_full(
    DFGBuilderCtx* ctx,
    DFGNodeID source,
    DFGNodeID target,
    DFGEdgeKind kind,
    DFGCertainty certainty,
    bool has_operand_index,
    uint32_t operand_index,
    bool is_callee_target,
    EntityID variable_id,
    MemoryLocationID mem_loc_id,
    DFGAliasKind alias_kind,
    BasicBlockID cfg_pred_block_id,
    CFGEdgeID cfg_pred_edge_id
) {
    DFG* dfg = ctx->dfg;
    if (dfg == NULL ||
        source == DFG_NODE_INVALID_ID || (size_t)source > dfg->node_count ||
        target == DFG_NODE_INVALID_ID || (size_t)target > dfg->node_count ||
        kind == DFG_EDGE_INVALID || certainty == DFG_CERTAINTY_INVALID ||
        dfg->arc_count >= (size_t)UINT32_MAX) {
        return DFG_ARC_INVALID_ID;
    }

    if (dfg->arc_count >= dfg->arc_capacity) {
        size_t new_cap = (dfg->arc_capacity == 0)
            ? DFG_INITIAL_ARC_CAPACITY
            : (dfg->arc_capacity * 2);
        if (new_cap < dfg->arc_capacity || new_cap > SIZE_MAX / sizeof(DFGArc)) {
            ctx->oom_error = true;
            return DFG_ARC_INVALID_ID;
        }
        DFGArc* grown = (DFGArc*)realloc(dfg->arcs, new_cap * sizeof(DFGArc));
        if (grown == NULL) {
            ctx->oom_error = true;
            return DFG_ARC_INVALID_ID;
        }
        dfg->arcs = grown;
        dfg->arc_capacity = new_cap;
    }

    DFGArcID new_id = (DFGArcID)(dfg->arc_count + 1);
    DFGNode* src_node = &dfg->nodes[source - 1];
    DFGNode* dst_node = &dfg->nodes[target - 1];

    if (dfg_adj_push(
            &src_node->outgoing_arcs,
            &src_node->outgoing_count,
            &src_node->outgoing_capacity,
            new_id) != 0) {
        ctx->oom_error = true;
        return DFG_ARC_INVALID_ID;
    }

    if (dfg_adj_push(
            &dst_node->incoming_arcs,
            &dst_node->incoming_count,
            &dst_node->incoming_capacity,
            new_id) != 0) {
        src_node->outgoing_count--;
        ctx->oom_error = true;
        return DFG_ARC_INVALID_ID;
    }

    DFGArc* arc = &dfg->arcs[dfg->arc_count++];
    arc->id = new_id;
    arc->source = source;
    arc->target = target;
    arc->kind = kind;
    arc->certainty = certainty;
    arc->has_operand_index = has_operand_index;
    arc->operand_index = has_operand_index ? operand_index : 0;
    arc->is_callee_target = is_callee_target;
    arc->variable_id = variable_id;
    arc->mem_loc_id = mem_loc_id;
    arc->alias_kind = alias_kind;
    arc->cfg_pred_block_id = cfg_pred_block_id;
    arc->cfg_pred_edge_id = cfg_pred_edge_id;
    return new_id;
}

static DFGArcID dfg_add_data_arc(
    DFGBuilderCtx* ctx,
    DFGNodeID source,
    DFGNodeID target,
    uint32_t operand_index,
    EntityID variable_id
) {
    return dfg_add_arc_full(
        ctx,
        source,
        target,
        DFG_EDGE_DATA_FLOW,
        DFG_CERTAINTY_CONFIRMED,
        true,
        operand_index,
        false,
        variable_id,
        MEM_LOC_INVALID_ID,
        DFG_ALIAS_NONE,
        BB_INVALID_ID,
        CFG_EDGE_INVALID_ID
    );
}

static MemoryLocationID dfg_intern_location(
    DFGBuilderCtx* ctx,
    MemoryLocKind kind,
    EntityID base_entity_id,
    MemoryLocationID parent_loc_id,
    const char* field_name,
    bool is_union_member,
    bool has_const_index,
    int64_t const_index
) {
    DFG* dfg = ctx->dfg;
    if (dfg == NULL || kind == MEM_LOC_KIND_INVALID) {
        return MEM_LOC_INVALID_ID;
    }

    for (size_t i = 0; i < dfg->location_count; i++) {
        const MemoryLocation* m = &dfg->locations[i];
        if (m->kind != kind ||
            m->base_entity_id != base_entity_id ||
            m->parent_loc_id != parent_loc_id ||
            m->is_union_member != is_union_member ||
            m->has_const_index != has_const_index) {
            continue;
        }
        if (has_const_index && m->const_index != const_index) {
            continue;
        }
        if (kind == MEM_LOC_FIELD) {
            if (m->field_name == NULL && field_name == NULL) {
                return m->id;
            }
            if (m->field_name != NULL && field_name != NULL &&
                strcmp(m->field_name, field_name) == 0) {
                return m->id;
            }
            continue;
        }
        return m->id;
    }

    if (dfg->location_count >= (size_t)UINT32_MAX) {
        return MEM_LOC_INVALID_ID;
    }
    if (dfg->location_count >= dfg->location_capacity) {
        size_t new_cap = (dfg->location_capacity == 0)
            ? DFG_INITIAL_LOC_CAPACITY
            : (dfg->location_capacity * 2);
        if (new_cap < dfg->location_capacity || new_cap > SIZE_MAX / sizeof(MemoryLocation)) {
            ctx->oom_error = true;
            return MEM_LOC_INVALID_ID;
        }
        MemoryLocation* grown = (MemoryLocation*)realloc(
            dfg->locations,
            new_cap * sizeof(MemoryLocation)
        );
        if (grown == NULL) {
            ctx->oom_error = true;
            return MEM_LOC_INVALID_ID;
        }
        dfg->locations = grown;
        dfg->location_capacity = new_cap;
    }

    MemoryLocationID new_id = (MemoryLocationID)(dfg->location_count + 1);
    MemoryLocation* loc = &dfg->locations[dfg->location_count++];
    loc->id = new_id;
    loc->kind = kind;
    loc->base_entity_id = base_entity_id;
    loc->parent_loc_id = parent_loc_id;
    loc->field_name = field_name;
    loc->is_union_member = is_union_member;
    loc->has_const_index = has_const_index;
    loc->const_index = has_const_index ? const_index : 0;

    if (kind == MEM_LOC_UNKNOWN) {
        dfg->unknown_loc_id = new_id;
    }
    return new_id;
}

static MemoryLocationID dfg_get_or_create_unknown_loc(DFGBuilderCtx* ctx) {
    if (ctx->dfg->unknown_loc_id != MEM_LOC_INVALID_ID) {
        return ctx->dfg->unknown_loc_id;
    }
    return dfg_intern_location(
        ctx,
        MEM_LOC_UNKNOWN,
        IR_INVALID_ID,
        MEM_LOC_INVALID_ID,
        NULL,
        false,
        false,
        0
    );
}

/*
 * ============================================================================
 * Lexical Reference & Type Inspection Helpers (Pure Core IR, Zero Frontend Coupling)
 * ============================================================================
 */

static bool is_lexical_scope(IRType type) {
    return type == IR_TYPE_COMPOUND_STMT ||
           type == IR_TYPE_FOR_STMT ||
           type == IR_TYPE_FUNCTION_DEF ||
           type == IR_TYPE_TRANSLATION_UNIT;
}

static EntityID dfg_resolve_reference(const IR* ir, EntityID ref_id) {
    const IREntity* ref = ir_get_entity_const(ir, ref_id);
    if (ref == NULL) {
        return IR_INVALID_ID;
    }
    if (ref->definition_id != IR_INVALID_ID) {
        return ref->definition_id;
    }
    if (ref->resolution_state == RES_EXTERNAL || ref->resolution_state == RES_AMBIGUOUS) {
        return IR_INVALID_ID;
    }
    if (ref->name == NULL || ref->name[0] == '\0') {
        return IR_INVALID_ID;
    }

    uint64_t ref_byte = ref->source_range.start_byte;
    EntityID cur_id = ref->parent_id;
    EntityID tu_id = IR_INVALID_ID;
    FileID ref_file = ref->source_range.file_id;
    size_t guard = 0;
    size_t total = ir_entity_count(ir);

    while (cur_id != IR_INVALID_ID && guard <= total) {
        const IREntity* scope = ir_get_entity_const(ir, cur_id);
        if (scope == NULL) {
            break;
        }
        if (scope->type == IR_TYPE_TRANSLATION_UNIT) {
            tu_id = cur_id;
            break;
        }
        if (is_lexical_scope(scope->type)) {
            EntityID best = IR_INVALID_ID;
            uint64_t best_byte = 0;
            for (EntityID c = ir_get_first_child(ir, cur_id);
                 c != IR_INVALID_ID;
                 c = ir_get_next_sibling(ir, c)) {
                const IREntity* cand = ir_get_entity_const(ir, c);
                if (cand == NULL) continue;
                if (cand->type == IR_TYPE_ENUM_DEF) {
                    for (EntityID m = ir_get_first_child(ir, c);
                         m != IR_INVALID_ID;
                         m = ir_get_next_sibling(ir, m)) {
                        const IREntity* me = ir_get_entity_const(ir, m);
                        if (me != NULL && me->name != NULL && strcmp(me->name, ref->name) == 0) {
                            return m;
                        }
                    }
                }
                if (cand->name != NULL &&
                    strcmp(cand->name, ref->name) == 0 &&
                    (cand->type == IR_TYPE_VARIABLE ||
                     cand->type == IR_TYPE_PARAMETER ||
                     cand->type == IR_TYPE_FUNCTION_DECL) &&
                    cand->source_range.start_byte <= ref_byte) {
                    if (best == IR_INVALID_ID || cand->source_range.start_byte >= best_byte) {
                        best = cand->id;
                        best_byte = cand->source_range.start_byte;
                    }
                }
            }
            if (best != IR_INVALID_ID) {
                const IREntity* bent = ir_get_entity_const(ir, best);
                EntityID def = resolve_definition(ir, bent);
                return def != IR_INVALID_ID ? def : best;
            }
        }
        cur_id = scope->parent_id;
        guard++;
    }

    /* Same-file global / enum / function fallback: walk ONLY the enclosing TU's top-level
     * declarations (O(decls_in_file) instead of O(total_ir_entities) on partial ingestion!) */
    EntityID fallback_decl = IR_INVALID_ID;
    if (tu_id != IR_INVALID_ID) {
        for (EntityID c = ir_get_first_child(ir, tu_id);
             c != IR_INVALID_ID;
             c = ir_get_next_sibling(ir, c)) {
            const IREntity* cand = ir_get_entity_const(ir, c);
            if (cand == NULL) continue;
            if (cand->type == IR_TYPE_ENUM_DEF) {
                for (EntityID m = ir_get_first_child(ir, c);
                     m != IR_INVALID_ID;
                     m = ir_get_next_sibling(ir, m)) {
                    const IREntity* me = ir_get_entity_const(ir, m);
                    if (me != NULL && me->name != NULL && strcmp(me->name, ref->name) == 0) {
                        return m;
                    }
                }
                continue;
            }
            if (cand->name == NULL || strcmp(cand->name, ref->name) != 0) {
                continue;
            }
            if (cand->type == IR_TYPE_GLOBAL_VARIABLE ||
                cand->type == IR_TYPE_FUNCTION_DEF ||
                cand->type == IR_TYPE_FUNCTION_DECL) {
                EntityID def = resolve_definition(ir, cand);
                if (def != IR_INVALID_ID) {
                    return def;
                }
                if (cand->type != IR_TYPE_FUNCTION_DECL) {
                    return cand->id;
                }
                fallback_decl = cand->id;
            }
        }
        return fallback_decl;
    }

    /* Legacy fallback only when entity has no enclosing TRANSLATION_UNIT root */
    for (EntityID id = 1; id <= (EntityID)total; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL || cand->name == NULL || strcmp(cand->name, ref->name) != 0) {
            continue;
        }
        if (cand->source_range.file_id != ref_file) {
            continue;
        }
        if (cand->type == IR_TYPE_ENUM_MEMBER) {
            return cand->id;
        }
        if (cand->type == IR_TYPE_GLOBAL_VARIABLE ||
            cand->type == IR_TYPE_FUNCTION_DEF ||
            cand->type == IR_TYPE_FUNCTION_DECL) {
            EntityID def = resolve_definition(ir, cand);
            if (def != IR_INVALID_ID) {
                return def;
            }
            if (cand->type != IR_TYPE_FUNCTION_DECL) {
                return cand->id;
            }
            fallback_decl = cand->id;
        }
    }
    return fallback_decl;
}

static const TypeNode* get_canonical_type_node(const IR* ir, TypeID type_id) {
    if (ir == NULL || type_id == TYPE_INVALID_ID) {
        return NULL;
    }
    const TypeTable* tt = ir_get_type_table_const(ir);
    if (tt == NULL) {
        return NULL;
    }
    TypeID canon = type_table_get_canonical(tt, type_id);
    return type_table_get(tt, canon);
}

static bool type_is_aggregate_or_array(const IR* ir, TypeID type_id) {
    const TypeNode* tn = get_canonical_type_node(ir, type_id);
    return tn != NULL && (tn->kind == TYPE_RECORD || tn->kind == TYPE_ARRAY);
}

static bool type_is_pointer(const IR* ir, TypeID type_id) {
    const TypeNode* tn = get_canonical_type_node(ir, type_id);
    return tn != NULL && tn->kind == TYPE_POINTER;
}

static bool type_is_union_or_ptr_to_union(const IR* ir, TypeID type_id) {
    const TypeNode* tn = get_canonical_type_node(ir, type_id);
    if (tn == NULL) {
        return false;
    }
    if (tn->kind == TYPE_POINTER) {
        tn = get_canonical_type_node(ir, tn->as.inner_type);
    }
    if (tn != NULL && tn->kind == TYPE_RECORD) {
        const IREntity* rec = ir_get_entity_const(ir, (EntityID)tn->as.symbol_id);
        return rec != NULL && rec->type == IR_TYPE_UNION_DEF;
    }
    return false;
}

static bool is_heap_alloc_call_name(const char* name) {
    if (name == NULL) {
        return false;
    }
    return strcmp(name, "malloc") == 0 ||
           strcmp(name, "calloc") == 0 ||
           strcmp(name, "realloc") == 0 ||
           strcmp(name, "strdup") == 0;
}

/*
 * ============================================================================
 * Tracked Variable Registration & Function-Wide Memory Classification (§8.2)
 * ============================================================================
 */

static int find_tracked_var(const DFGBuilderCtx* ctx, EntityID var_entity_id) {
    for (size_t i = 0; i < ctx->var_count; i++) {
        if (ctx->vars[i].entity_id == var_entity_id) {
            return (int)i;
        }
    }
    return -1;
}

static int register_tracked_var(
    DFGBuilderCtx* ctx,
    EntityID entity_id,
    bool is_parameter,
    bool force_memory
) {
    int existing = find_tracked_var(ctx, entity_id);
    if (existing >= 0) {
        if (force_memory) {
            ctx->vars[existing].is_memory_tracked = true;
        }
        return existing;
    }

    if (ctx->var_count >= ctx->var_capacity) {
        size_t new_cap = (ctx->var_capacity == 0)
            ? DFG_INITIAL_VAR_CAPACITY
            : (ctx->var_capacity * 2);
        TrackedVar* grown = (TrackedVar*)realloc(ctx->vars, new_cap * sizeof(TrackedVar));
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->vars = grown;
        ctx->var_capacity = new_cap;
    }

    int idx = (int)ctx->var_count++;
    TrackedVar* tv = &ctx->vars[idx];
    memset(tv, 0, sizeof(*tv));
    tv->entity_id = entity_id;
    tv->is_parameter = is_parameter;
    tv->is_memory_tracked = force_memory;
    tv->stack_or_global_loc = MEM_LOC_INVALID_ID;
    return idx;
}

static EntityID find_base_reference_entity(const IR* ir, EntityID expr_id) {
    const IREntity* ent = ir_get_entity_const(ir, expr_id);
    if (ent == NULL) {
        return IR_INVALID_ID;
    }
    if (ent->type == IR_TYPE_REFERENCE_EXPR) {
        return dfg_resolve_reference(ir, expr_id);
    }
    if (ent->type == IR_TYPE_MEMBER_EXPR) {
        EntityID base_child = ir_get_first_child(ir, expr_id);
        const IREntity* bc = ir_get_entity_const(ir, base_child);
        if (bc != NULL && bc->role == IR_ROLE_MEMBER_BASE) {
            return find_base_reference_entity(ir, base_child);
        }
    } else if (ent->type == IR_TYPE_INDEX_EXPR) {
        EntityID base_child = ir_get_first_child(ir, expr_id);
        return find_base_reference_entity(ir, base_child);
    }
    return IR_INVALID_ID;
}

static void prescan_function_variables(DFGBuilderCtx* ctx, EntityID entity_id) {
    const IREntity* ent = ir_get_entity_const(ctx->ir, entity_id);
    if (ent == NULL || ctx->oom_error) {
        return;
    }

    if (ent->status != IR_STATUS_VALID || ent->type == IR_TYPE_UNKNOWN) {
        ctx->has_partial_or_error = true;
    }

    if (ent->type == IR_TYPE_PARAMETER) {
        bool mem = type_is_aggregate_or_array(ctx->ir, ent->type_id);
        (void)register_tracked_var(ctx, entity_id, true, mem);
    } else if (ent->type == IR_TYPE_VARIABLE) {
        bool is_static = (ent->storage_duration == IR_DURATION_STATIC ||
                          ent->storage_duration == IR_DURATION_THREAD ||
                          ent->storage_class == IR_STORAGE_STATIC ||
                          ent->storage_class == IR_STORAGE_EXTERN);
        bool mem = is_static || type_is_aggregate_or_array(ctx->ir, ent->type_id);
        (void)register_tracked_var(ctx, entity_id, false, mem);
    } else if (ent->type == IR_TYPE_REFERENCE_EXPR) {
        EntityID target_id = dfg_resolve_reference(ctx->ir, entity_id);
        const IREntity* target = ir_get_entity_const(ctx->ir, target_id);
        if (target != NULL && target->type == IR_TYPE_GLOBAL_VARIABLE) {
            (void)register_tracked_var(ctx, target_id, false, true);
        }
    } else if (ent->type == IR_TYPE_UNARY_EXPR &&
               ent->name != NULL && strcmp(ent->name, "&") == 0) {
        /* Address-taken classification applies across the entire function (§8.2.B) */
        EntityID op_child = ir_get_first_child(ctx->ir, entity_id);
        EntityID base_var = find_base_reference_entity(ctx->ir, op_child);
        const IREntity* b_ent = ir_get_entity_const(ctx->ir, base_var);
        if (b_ent != NULL &&
            (b_ent->type == IR_TYPE_VARIABLE ||
             b_ent->type == IR_TYPE_PARAMETER ||
             b_ent->type == IR_TYPE_GLOBAL_VARIABLE)) {
            (void)register_tracked_var(
                ctx,
                base_var,
                b_ent->type == IR_TYPE_PARAMETER,
                true
            );
        }
    } else if (ent->type == IR_TYPE_MEMBER_EXPR) {
        /* Direct `.` field access requires aggregate base variable to be memory-backed */
        EntityID base_child = ir_get_first_child(ctx->ir, entity_id);
        const IREntity* bc = ir_get_entity_const(ctx->ir, base_child);
        if (bc != NULL && bc->role == IR_ROLE_MEMBER_BASE) {
            EntityID base_var = find_base_reference_entity(ctx->ir, base_child);
            const IREntity* b_ent = ir_get_entity_const(ctx->ir, base_var);
            if (b_ent != NULL &&
                (b_ent->type == IR_TYPE_VARIABLE ||
                 b_ent->type == IR_TYPE_PARAMETER ||
                 b_ent->type == IR_TYPE_GLOBAL_VARIABLE)) {
                (void)register_tracked_var(
                    ctx,
                    base_var,
                    b_ent->type == IR_TYPE_PARAMETER,
                    true
                );
            }
        }
    } else if (ent->type == IR_TYPE_INDEX_EXPR) {
        EntityID base_child = ir_get_first_child(ctx->ir, entity_id);
        EntityID base_var = find_base_reference_entity(ctx->ir, base_child);
        const IREntity* b_ent = ir_get_entity_const(ctx->ir, base_var);
        if (b_ent != NULL && b_ent->type == IR_TYPE_VARIABLE &&
            !type_is_pointer(ctx->ir, b_ent->type_id)) {
            const TypeNode* tn = get_canonical_type_node(ctx->ir, b_ent->type_id);
            if (tn != NULL && tn->kind == TYPE_ARRAY) {
                (void)register_tracked_var(ctx, base_var, false, true);
            }
        }
    }

    for (EntityID c = ir_get_first_child(ctx->ir, entity_id);
         c != IR_INVALID_ID;
         c = ir_get_next_sibling(ctx->ir, c)) {
        prescan_function_variables(ctx, c);
    }
}

/*
 * ============================================================================
 * Memory Event Recording & Alias Analysis (§8, §9, §10)
 * ============================================================================
 */

static int append_block_mem_event(DFGBuilderCtx* ctx, BasicBlockID bb_id, int32_t code) {
    if (bb_id == BB_INVALID_ID || (size_t)bb_id > ctx->cfg->block_count) {
        return 0;
    }
    size_t idx = (size_t)bb_id - 1;
    if (ctx->block_mem_event_counts[idx] >= ctx->block_mem_event_caps[idx]) {
        size_t new_cap = ctx->block_mem_event_caps[idx] == 0
            ? 8
            : ctx->block_mem_event_caps[idx] * 2;
        int32_t* grown = (int32_t*)realloc(ctx->block_mem_events[idx], new_cap * sizeof(int32_t));
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->block_mem_events[idx] = grown;
        ctx->block_mem_event_caps[idx] = new_cap;
    }
    ctx->block_mem_events[idx][ctx->block_mem_event_counts[idx]++] = code;
    return 0;
}

static int record_mem_write(
    DFGBuilderCtx* ctx,
    DFGNodeID node_id,
    BasicBlockID bb_id,
    const LocTargetSet* targets,
    bool is_weak_call_effect,
    bool is_unknown_callee
) {
    if (ctx->mem_write_count >= ctx->mem_write_capacity) {
        size_t new_cap = ctx->mem_write_capacity == 0 ? 16 : ctx->mem_write_capacity * 2;
        MemAccessEvent* grown = (MemAccessEvent*)realloc(
            ctx->mem_writes,
            new_cap * sizeof(MemAccessEvent)
        );
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->mem_writes = grown;
        ctx->mem_write_capacity = new_cap;
    }

    size_t w_idx = ctx->mem_write_count++;
    ctx->mem_writes[w_idx].node_id = node_id;
    ctx->mem_writes[w_idx].block_id = bb_id;
    ctx->mem_writes[w_idx].targets = *targets;
    ctx->mem_writes[w_idx].is_weak_call_effect = is_weak_call_effect;
    ctx->mem_writes[w_idx].is_unknown_callee = is_unknown_callee;
    ctx->mem_writes[w_idx].is_unknown_entry_seed = false;

    return append_block_mem_event(ctx, bb_id, (int32_t)(w_idx + 1));
}

static int record_mem_read(
    DFGBuilderCtx* ctx,
    DFGNodeID node_id,
    BasicBlockID bb_id,
    const LocTargetSet* targets,
    bool is_weak_call_effect,
    bool is_unknown_callee
) {
    if (ctx->mem_read_count >= ctx->mem_read_capacity) {
        size_t new_cap = ctx->mem_read_capacity == 0 ? 16 : ctx->mem_read_capacity * 2;
        MemAccessEvent* grown = (MemAccessEvent*)realloc(
            ctx->mem_reads,
            new_cap * sizeof(MemAccessEvent)
        );
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->mem_reads = grown;
        ctx->mem_read_capacity = new_cap;
    }

    size_t r_idx = ctx->mem_read_count++;
    ctx->mem_reads[r_idx].node_id = node_id;
    ctx->mem_reads[r_idx].block_id = bb_id;
    ctx->mem_reads[r_idx].targets = *targets;
    ctx->mem_reads[r_idx].is_weak_call_effect = is_weak_call_effect;
    ctx->mem_reads[r_idx].is_unknown_callee = is_unknown_callee;

    return append_block_mem_event(ctx, bb_id, -(int32_t)(r_idx + 1));
}

static MemoryLocationID unwrap_root_location(const DFG* dfg, MemoryLocationID loc_id, bool* out_has_dynamic_elem) {
    if (out_has_dynamic_elem != NULL) {
        *out_has_dynamic_elem = false;
    }
    MemoryLocationID cur = loc_id;
    size_t guard = 0;
    while (cur != MEM_LOC_INVALID_ID && (size_t)cur <= dfg->location_count && guard <= dfg->location_count) {
        const MemoryLocation* m = &dfg->locations[cur - 1];
        if (m->kind == MEM_LOC_ELEMENT && !m->has_const_index && out_has_dynamic_elem != NULL) {
            *out_has_dynamic_elem = true;
        }
        if (m->parent_loc_id == MEM_LOC_INVALID_ID) {
            return cur;
        }
        cur = m->parent_loc_id;
        guard++;
    }
    return cur;
}

static bool loc_is_ancestor_of(const DFG* dfg, MemoryLocationID ancestor, MemoryLocationID descendant) {
    MemoryLocationID cur = descendant;
    size_t guard = 0;
    while (cur != MEM_LOC_INVALID_ID && (size_t)cur <= dfg->location_count && guard <= dfg->location_count) {
        const MemoryLocation* m = &dfg->locations[cur - 1];
        if (m->parent_loc_id == ancestor) {
            return true;
        }
        cur = m->parent_loc_id;
        guard++;
    }
    return false;
}

DFGAliasKind dfg_query_alias(const DFG* dfg, MemoryLocationID loc_a, MemoryLocationID loc_b) {
    if (dfg == NULL ||
        loc_a == MEM_LOC_INVALID_ID || (size_t)loc_a > dfg->location_count ||
        loc_b == MEM_LOC_INVALID_ID || (size_t)loc_b > dfg->location_count) {
        return DFG_ALIAS_INVALID;
    }

    bool dyn_a = false;
    bool dyn_b = false;
    MemoryLocationID root_a_id = unwrap_root_location(dfg, loc_a, &dyn_a);
    MemoryLocationID root_b_id = unwrap_root_location(dfg, loc_b, &dyn_b);
    const MemoryLocation* root_a = &dfg->locations[root_a_id - 1];
    const MemoryLocation* root_b = &dfg->locations[root_b_id - 1];

    if (root_a->kind == MEM_LOC_UNKNOWN || root_b->kind == MEM_LOC_UNKNOWN) {
        return DFG_ALIAS_UNKNOWN;
    }

    /* Different root memory objects */
    if (root_a_id != root_b_id) {
        /* Distinct pointer parameters may alias each other or caller-visible globals (§9.3) */
        if (root_a->kind == MEM_LOC_PARAM_POINTED && root_b->kind == MEM_LOC_PARAM_POINTED) {
            return DFG_ALIAS_MAY;
        }
        if ((root_a->kind == MEM_LOC_PARAM_POINTED && root_b->kind == MEM_LOC_GLOBAL) ||
            (root_a->kind == MEM_LOC_GLOBAL && root_b->kind == MEM_LOC_PARAM_POINTED)) {
            return DFG_ALIAS_MAY;
        }
        return DFG_ALIAS_NONE;
    }

    /* Same root memory object */
    if (loc_a == loc_b) {
        /* Dynamic array element or abstract heap allocation site may summarize multiple instances */
        if (dyn_a || root_a->kind == MEM_LOC_HEAP) {
            return DFG_ALIAS_MAY;
        }
        return DFG_ALIAS_MUST;
    }

    /* Whole aggregate/array access overlaps with its own sub-fields or elements */
    if (loc_is_ancestor_of(dfg, loc_a, loc_b) || loc_is_ancestor_of(dfg, loc_b, loc_a)) {
        return DFG_ALIAS_MAY;
    }

    const MemoryLocation* ma = &dfg->locations[loc_a - 1];
    const MemoryLocation* mb = &dfg->locations[loc_b - 1];

    if (ma->parent_loc_id == mb->parent_loc_id && ma->parent_loc_id != MEM_LOC_INVALID_ID) {
        if (ma->kind == MEM_LOC_FIELD && mb->kind == MEM_LOC_FIELD) {
            if (ma->is_union_member || mb->is_union_member) {
                return DFG_ALIAS_MAY;
            }
            if (ma->field_name != NULL && mb->field_name != NULL &&
                strcmp(ma->field_name, mb->field_name) != 0) {
                return DFG_ALIAS_NONE;
            }
            return DFG_ALIAS_MAY;
        }
        if (ma->kind == MEM_LOC_ELEMENT && mb->kind == MEM_LOC_ELEMENT) {
            if (ma->has_const_index && mb->has_const_index) {
                return ma->const_index == mb->const_index ? DFG_ALIAS_MUST : DFG_ALIAS_NONE;
            }
            return DFG_ALIAS_MAY;
        }
    }

    return DFG_ALIAS_MAY;
}

/*
 * ============================================================================
 * Expression Decomposition & Statement Lowering (§4, §5, §6, §7)
 * ============================================================================
 */

static int record_deferred_var_use(
    DFGBuilderCtx* ctx,
    DFGNodeID consumer_node,
    bool has_operand_index,
    uint32_t operand_index,
    bool is_callee_target,
    BasicBlockID bb_id,
    size_t var_index,
    bool force_block_entry_def
) {
    /* If already defined earlier in this basic block (and not bypassed by postfix ++/--), wire immediately! */
    DFGNodeID local_def = force_block_entry_def
        ? DFG_NODE_INVALID_ID
        : ctx->active_block_defs[var_index];
    if (local_def != DFG_NODE_INVALID_ID) {
        if (dfg_add_arc_full(
                ctx,
                local_def,
                consumer_node,
                DFG_EDGE_DATA_FLOW,
                DFG_CERTAINTY_CONFIRMED,
                has_operand_index,
                operand_index,
                is_callee_target,
                ctx->vars[var_index].entity_id,
                MEM_LOC_INVALID_ID,
                DFG_ALIAS_NONE,
                BB_INVALID_ID,
                CFG_EDGE_INVALID_ID) == DFG_ARC_INVALID_ID) {
            return -1;
        }
        return 0;
    }

    if (ctx->deferred_use_count >= ctx->deferred_use_capacity) {
        size_t new_cap = ctx->deferred_use_capacity == 0 ? 16 : ctx->deferred_use_capacity * 2;
        DeferredVarUse* grown = (DeferredVarUse*)realloc(
            ctx->deferred_uses,
            new_cap * sizeof(DeferredVarUse)
        );
        if (grown == NULL) {
            ctx->oom_error = true;
            return -1;
        }
        ctx->deferred_uses = grown;
        ctx->deferred_use_capacity = new_cap;
    }

    DeferredVarUse* u = &ctx->deferred_uses[ctx->deferred_use_count++];
    u->consumer_node = consumer_node;
    u->has_operand_index = has_operand_index;
    u->operand_index = operand_index;
    u->is_callee_target = is_callee_target;
    u->block_id = bb_id;
    u->var_index = var_index;
    return 0;
}

static OperandSource eval_expr_source(DFGBuilderCtx* ctx, EntityID expr_id, BasicBlockID bb_id);

static int attach_operand_to_consumer(
    DFGBuilderCtx* ctx,
    const OperandSource* src,
    DFGNodeID consumer_node,
    bool has_operand_index,
    uint32_t operand_index,
    bool is_callee_target,
    BasicBlockID bb_id
) {
    if (consumer_node == DFG_NODE_INVALID_ID) {
        return -1;
    }
    if (src->is_direct_var) {
        return record_deferred_var_use(
            ctx,
            consumer_node,
            has_operand_index,
            operand_index,
            is_callee_target,
            bb_id,
            src->var_index,
            src->force_block_entry_def
        );
    }
    if (src->eval.value_node != DFG_NODE_INVALID_ID) {
        if (dfg_add_arc_full(
                ctx,
                src->eval.value_node,
                consumer_node,
                DFG_EDGE_DATA_FLOW,
                DFG_CERTAINTY_CONFIRMED,
                has_operand_index,
                operand_index,
                is_callee_target,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                DFG_ALIAS_NONE,
                BB_INVALID_ID,
                CFG_EDGE_INVALID_ID) == DFG_ARC_INVALID_ID) {
            return -1;
        }
    }
    return 0;
}

static bool parse_int64_literal(const IR* ir, EntityID expr_id, int64_t* out_val) {
    const IREntity* e = ir_get_entity_const(ir, expr_id);
    if (e == NULL || e->type != IR_TYPE_LITERAL || e->name == NULL) {
        return false;
    }
    char* endp = NULL;
    long long v = strtoll(e->name, &endp, 0);
    if (endp == e->name) {
        return false;
    }
    *out_val = (int64_t)v;
    return true;
}

static EntityID find_child_by_role(const IR* ir, EntityID parent_id, IRChildRole role) {
    for (EntityID c = ir_get_first_child(ir, parent_id);
         c != IR_INVALID_ID;
         c = ir_get_next_sibling(ir, c)) {
        const IREntity* ce = ir_get_entity_const(ir, c);
        if (ce != NULL && ce->role == role) {
            return c;
        }
    }
    return IR_INVALID_ID;
}

static OperandSource make_node_source(DFGNodeID node_id, const LocTargetSet* pts) {
    OperandSource s;
    memset(&s, 0, sizeof(s));
    s.is_direct_var = false;
    s.eval.value_node = node_id;
    if (pts != NULL) {
        s.eval.pts = *pts;
    }
    return s;
}

static LValueInfo resolve_lvalue(DFGBuilderCtx* ctx, EntityID expr_id, BasicBlockID bb_id) {
    LValueInfo info;
    memset(&info, 0, sizeof(info));
    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);

    const IREntity* ent = ir_get_entity_const(ctx->ir, expr_id);
    if (ent == NULL) {
        loc_set_add(&info.mem_targets, unk_id, unk_id);
        return info;
    }

    if (ent->type == IR_TYPE_REFERENCE_EXPR) {
        EntityID target_id = dfg_resolve_reference(ctx->ir, expr_id);
        info.var_entity_id = target_id;
        int v_idx = find_tracked_var(ctx, target_id);
        if (v_idx >= 0) {
            if (!ctx->vars[v_idx].is_memory_tracked) {
                info.is_direct_var = true;
                info.var_index = (size_t)v_idx;
                return info;
            }
            loc_set_add(&info.mem_targets, ctx->vars[v_idx].stack_or_global_loc, unk_id);
            return info;
        }
        ctx->has_partial_or_error = true;
        loc_set_add(&info.mem_targets, unk_id, unk_id);
        return info;
    }

    /* Dereference `*p` */
    if (ent->type == IR_TYPE_UNARY_EXPR && ent->name != NULL && strcmp(ent->name, "*") == 0) {
        EntityID ptr_child = ir_get_first_child(ctx->ir, expr_id);
        OperandSource ptr_src = eval_expr_source(ctx, ptr_child, bb_id);
        info.has_addr_src = true;
        info.addr_src = ptr_src;
        info.mem_targets = ptr_src.is_direct_var
            ? ctx->vars[ptr_src.var_index].current_pts
            : ptr_src.eval.pts;
        if (info.mem_targets.count == 0) {
            loc_set_add(&info.mem_targets, unk_id, unk_id);
        }
        return info;
    }

    /* Field access `s.field` or `p->field` */
    if (ent->type == IR_TYPE_MEMBER_EXPR) {
        EntityID base_child = ir_get_first_child(ctx->ir, expr_id);
        const IREntity* bc = ir_get_entity_const(ctx->ir, base_child);
        bool is_union = bc != NULL && type_is_union_or_ptr_to_union(ctx->ir, bc->type_id);

        if (bc != NULL && bc->role == IR_ROLE_DEREF_BASE) {
            OperandSource ptr_src = eval_expr_source(ctx, base_child, bb_id);
            info.has_addr_src = true;
            info.addr_src = ptr_src;
            LocTargetSet base_pts = ptr_src.is_direct_var
                ? ctx->vars[ptr_src.var_index].current_pts
                : ptr_src.eval.pts;
            if (base_pts.count == 0 || base_pts.has_unknown) {
                loc_set_add(&info.mem_targets, unk_id, unk_id);
            }
            for (size_t i = 0; i < base_pts.count; i++) {
                if (base_pts.ids[i] == unk_id) continue;
                MemoryLocationID floc = dfg_intern_location(
                    ctx,
                    MEM_LOC_FIELD,
                    IR_INVALID_ID,
                    base_pts.ids[i],
                    ent->name,
                    is_union,
                    false,
                    0
                );
                loc_set_add(&info.mem_targets, floc, unk_id);
            }
        } else {
            LValueInfo base_lv = resolve_lvalue(ctx, base_child, bb_id);
            info.has_addr_src = base_lv.has_addr_src;
            info.addr_src = base_lv.addr_src;
            info.var_entity_id = base_lv.var_entity_id;
            for (size_t i = 0; i < base_lv.mem_targets.count; i++) {
                if (base_lv.mem_targets.ids[i] == unk_id) {
                    loc_set_add(&info.mem_targets, unk_id, unk_id);
                    continue;
                }
                MemoryLocationID floc = dfg_intern_location(
                    ctx,
                    MEM_LOC_FIELD,
                    IR_INVALID_ID,
                    base_lv.mem_targets.ids[i],
                    ent->name,
                    is_union,
                    false,
                    0
                );
                loc_set_add(&info.mem_targets, floc, unk_id);
            }
        }
        if (info.mem_targets.count == 0) {
            loc_set_add(&info.mem_targets, unk_id, unk_id);
        }
        return info;
    }

    /* Array / pointer subscript `arr[idx]` */
    if (ent->type == IR_TYPE_INDEX_EXPR) {
        EntityID lhs = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
        EntityID rhs = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
        int64_t cidx = 0;
        bool has_cidx = parse_int64_literal(ctx->ir, rhs, &cidx);

        OperandSource idx_src = eval_expr_source(ctx, rhs, bb_id);
        DFGNodeID idx_node = dfg_add_node(
            ctx,
            DFG_OP_BINARY,
            expr_id,
            IR_INVALID_ID,
            MEM_LOC_INVALID_ID,
            bb_id,
            ent->type_id
        );

        const IREntity* lhs_ent = ir_get_entity_const(ctx->ir, lhs);
        LocTargetSet base_locs;
        loc_set_clear(&base_locs);

        if (lhs_ent != NULL && type_is_pointer(ctx->ir, lhs_ent->type_id)) {
            OperandSource base_src = eval_expr_source(ctx, lhs, bb_id);
            (void)attach_operand_to_consumer(ctx, &base_src, idx_node, true, 0, false, bb_id);
            base_locs = base_src.is_direct_var
                ? ctx->vars[base_src.var_index].current_pts
                : base_src.eval.pts;
            (void)attach_operand_to_consumer(ctx, &idx_src, idx_node, true, 1, false, bb_id);
        } else {
            LValueInfo base_lv = resolve_lvalue(ctx, lhs, bb_id);
            base_locs = base_lv.mem_targets;
            info.var_entity_id = base_lv.var_entity_id;
            if (base_lv.has_addr_src) {
                (void)attach_operand_to_consumer(ctx, &base_lv.addr_src, idx_node, true, 0, false, bb_id);
                (void)attach_operand_to_consumer(ctx, &idx_src, idx_node, true, 1, false, bb_id);
            } else {
                (void)attach_operand_to_consumer(ctx, &idx_src, idx_node, true, 0, false, bb_id);
            }
        }
        info.has_addr_src = true;
        info.addr_src = make_node_source(idx_node, NULL);

        for (size_t i = 0; i < base_locs.count; i++) {
            if (base_locs.ids[i] == unk_id) {
                loc_set_add(&info.mem_targets, unk_id, unk_id);
                continue;
            }
            MemoryLocationID eloc = dfg_intern_location(
                ctx,
                MEM_LOC_ELEMENT,
                IR_INVALID_ID,
                base_locs.ids[i],
                NULL,
                false,
                has_cidx,
                cidx
            );
            loc_set_add(&info.mem_targets, eloc, unk_id);
        }
        if (info.mem_targets.count == 0) {
            loc_set_add(&info.mem_targets, unk_id, unk_id);
        }
        return info;
    }

    loc_set_add(&info.mem_targets, unk_id, unk_id);
    return info;
}

static OperandSource eval_expr_source(DFGBuilderCtx* ctx, EntityID expr_id, BasicBlockID bb_id) {
    OperandSource out;
    memset(&out, 0, sizeof(out));
    if (expr_id == IR_INVALID_ID || ctx->oom_error) {
        return out;
    }

    const IREntity* ent = ir_get_entity_const(ctx->ir, expr_id);
    if (ent == NULL) {
        return out;
    }
    if (ent->status != IR_STATUS_VALID) {
        ctx->has_partial_or_error = true;
    }
    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);

    switch (ent->type) {
        case IR_TYPE_LITERAL: {
            DFGNodeID n = dfg_add_node(
                ctx,
                DFG_OP_LITERAL,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            return make_node_source(n, NULL);
        }

        case IR_TYPE_SIZEOF_EXPR: {
            DFGNodeID n = dfg_add_node(
                ctx,
                DFG_OP_SIZEOF,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            return make_node_source(n, NULL);
        }

        case IR_TYPE_REFERENCE_EXPR: {
            EntityID target_id = dfg_resolve_reference(ctx->ir, expr_id);
            const IREntity* target = ir_get_entity_const(ctx->ir, target_id);

            if (target != NULL &&
                (target->type == IR_TYPE_FUNCTION_DEF || target->type == IR_TYPE_FUNCTION_DECL)) {
                /* §4.3.H: Function referenced as a value (NOT a call boundary) */
                DFGNodeID n = dfg_add_node(
                    ctx,
                    DFG_OP_FUNC_REF,
                    expr_id,
                    target_id,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                return make_node_source(n, NULL);
            }

            if (target != NULL && target->type == IR_TYPE_ENUM_MEMBER) {
                DFGNodeID n = dfg_add_node(
                    ctx,
                    DFG_OP_LITERAL,
                    expr_id,
                    target_id,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                return make_node_source(n, NULL);
            }

            int v_idx = find_tracked_var(ctx, target_id);
            if (v_idx >= 0) {
                if (!ctx->vars[v_idx].is_memory_tracked) {
                    out.is_direct_var = true;
                    out.var_index = (size_t)v_idx;
                    out.eval.pts = ctx->vars[v_idx].current_pts;
                    return out;
                }

                /* Memory-tracked variable read -> explicit DFG_OP_LOAD (§4.3.E, §8.2.B) */
                MemoryLocationID mloc = ctx->vars[v_idx].stack_or_global_loc;
                DFGNodeID load_n = dfg_add_node(
                    ctx,
                    DFG_OP_LOAD,
                    expr_id,
                    target_id,
                    mloc,
                    bb_id,
                    ent->type_id
                );
                LocTargetSet tset;
                loc_set_clear(&tset);
                loc_set_add(&tset, mloc, unk_id);
                (void)record_mem_read(ctx, load_n, bb_id, &tset, false, false);
                return make_node_source(load_n, NULL);
            }

            /* Unresolved external identifier */
            ctx->has_partial_or_error = true;
            DFGNodeID unk_n = dfg_add_node(
                ctx,
                DFG_OP_UNKNOWN,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            return make_node_source(unk_n, NULL);
        }

        case IR_TYPE_BINARY_EXPR: {
            EntityID lhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
            EntityID rhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
            OperandSource lhs_src = eval_expr_source(ctx, lhs_id, bb_id);
            OperandSource rhs_src = eval_expr_source(ctx, rhs_id, bb_id);

            DFGNodeID op_n = dfg_add_node(
                ctx,
                DFG_OP_BINARY,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            (void)attach_operand_to_consumer(ctx, &lhs_src, op_n, true, 0, false, bb_id);
            (void)attach_operand_to_consumer(ctx, &rhs_src, op_n, true, 1, false, bb_id);

            /* Pointer arithmetic (`p + k`) propagates pointer base targets */
            LocTargetSet pts;
            loc_set_clear(&pts);
            loc_set_merge(&pts, &lhs_src.eval.pts, unk_id);
            loc_set_merge(&pts, &rhs_src.eval.pts, unk_id);
            if (op_n != DFG_NODE_INVALID_ID) {
                ctx->node_pts[op_n - 1] = pts;
            }
            return make_node_source(op_n, &pts);
        }

        case IR_TYPE_UNARY_EXPR: {
            EntityID op_child = ir_get_first_child(ctx->ir, expr_id);
            const IREntity* oc_ent = ir_get_entity_const(ctx->ir, op_child);
            bool is_postfix = oc_ent != NULL && oc_ent->role == IR_ROLE_POSTFIX_OPERAND;

            /* 1. Address-of `&x` / `&handler` / `&s.f` */
            if (ent->name != NULL && strcmp(ent->name, "&") == 0) {
                const IREntity* child_e = ir_get_entity_const(ctx->ir, op_child);
                if (child_e != NULL && child_e->type == IR_TYPE_REFERENCE_EXPR) {
                    EntityID ref_t = dfg_resolve_reference(ctx->ir, op_child);
                    const IREntity* te = ir_get_entity_const(ctx->ir, ref_t);
                    if (te != NULL &&
                        (te->type == IR_TYPE_FUNCTION_DEF || te->type == IR_TYPE_FUNCTION_DECL)) {
                        DFGNodeID fn_ref = dfg_add_node(
                            ctx,
                            DFG_OP_FUNC_REF,
                            expr_id,
                            ref_t,
                            MEM_LOC_INVALID_ID,
                            bb_id,
                            ent->type_id
                        );
                        return make_node_source(fn_ref, NULL);
                    }
                }

                LValueInfo lv = resolve_lvalue(ctx, op_child, bb_id);
                MemoryLocationID primary_loc = lv.mem_targets.count == 1
                    ? lv.mem_targets.ids[0]
                    : MEM_LOC_INVALID_ID;
                DFGNodeID addr_n = dfg_add_node(
                    ctx,
                    DFG_OP_ADDRESS_OF,
                    expr_id,
                    lv.var_entity_id,
                    primary_loc,
                    bb_id,
                    ent->type_id
                );
                if (lv.has_addr_src) {
                    (void)attach_operand_to_consumer(ctx, &lv.addr_src, addr_n, true, 0, false, bb_id);
                }
                if (addr_n != DFG_NODE_INVALID_ID) {
                    ctx->node_pts[addr_n - 1] = lv.mem_targets;
                }
                return make_node_source(addr_n, &lv.mem_targets);
            }

            /* 2. Pointer dereference read `*p` */
            if (ent->name != NULL && strcmp(ent->name, "*") == 0) {
                OperandSource ptr_src = eval_expr_source(ctx, op_child, bb_id);
                LocTargetSet targets = ptr_src.is_direct_var
                    ? ctx->vars[ptr_src.var_index].current_pts
                    : ptr_src.eval.pts;
                if (targets.count == 0) {
                    loc_set_add(&targets, unk_id, unk_id);
                }
                MemoryLocationID primary_loc = targets.count == 1
                    ? targets.ids[0]
                    : MEM_LOC_INVALID_ID;
                DFGNodeID load_n = dfg_add_node(
                    ctx,
                    DFG_OP_LOAD,
                    expr_id,
                    IR_INVALID_ID,
                    primary_loc,
                    bb_id,
                    ent->type_id
                );
                (void)attach_operand_to_consumer(ctx, &ptr_src, load_n, true, 0, false, bb_id);
                (void)record_mem_read(ctx, load_n, bb_id, &targets, false, false);
                return make_node_source(load_n, NULL);
            }

            /* 3. Increment / decrement (`++x`, `x++`, `--x`, `x--`) */
            if (ent->name != NULL &&
                (strcmp(ent->name, "++") == 0 || strcmp(ent->name, "--") == 0)) {
                LValueInfo lv = resolve_lvalue(ctx, op_child, bb_id);
                if (lv.is_direct_var) {
                    OperandSource old_src;
                    memset(&old_src, 0, sizeof(old_src));
                    old_src.is_direct_var = true;
                    old_src.var_index = lv.var_index;

                    DFGNodeID prev_local_def = ctx->active_block_defs[lv.var_index];
                    DFGNodeID u_node = dfg_add_node(
                        ctx,
                        DFG_OP_UNARY,
                        expr_id,
                        IR_INVALID_ID,
                        MEM_LOC_INVALID_ID,
                        bb_id,
                        ent->type_id
                    );
                    (void)attach_operand_to_consumer(ctx, &old_src, u_node, true, 0, false, bb_id);

                    DFGNodeID assign_n = dfg_add_node(
                        ctx,
                        DFG_OP_ASSIGN,
                        expr_id,
                        lv.var_entity_id,
                        MEM_LOC_INVALID_ID,
                        bb_id,
                        ent->type_id
                    );
                    (void)dfg_add_data_arc(ctx, u_node, assign_n, 0, lv.var_entity_id);
                    ctx->active_block_defs[lv.var_index] = assign_n;

                    if (is_postfix) {
                        if (prev_local_def != DFG_NODE_INVALID_ID) {
                            return make_node_source(prev_local_def, &ctx->vars[lv.var_index].current_pts);
                        }
                        OperandSource pre_entry_src;
                        memset(&pre_entry_src, 0, sizeof(pre_entry_src));
                        pre_entry_src.is_direct_var = true;
                        pre_entry_src.force_block_entry_def = true;
                        pre_entry_src.var_index = lv.var_index;
                        pre_entry_src.eval.pts = ctx->vars[lv.var_index].current_pts;
                        return pre_entry_src;
                    }
                    if (assign_n != DFG_NODE_INVALID_ID) {
                        ctx->node_pts[assign_n - 1] = ctx->vars[lv.var_index].current_pts;
                    }
                    return make_node_source(assign_n, &ctx->vars[lv.var_index].current_pts);
                }

                MemoryLocationID primary_loc = lv.mem_targets.count == 1
                    ? lv.mem_targets.ids[0]
                    : MEM_LOC_INVALID_ID;
                DFGNodeID load_n = dfg_add_node(
                    ctx,
                    DFG_OP_LOAD,
                    op_child != IR_INVALID_ID ? op_child : expr_id,
                    lv.var_entity_id,
                    primary_loc,
                    bb_id,
                    ent->type_id
                );
                if (lv.has_addr_src) {
                    (void)attach_operand_to_consumer(ctx, &lv.addr_src, load_n, true, 0, false, bb_id);
                }
                (void)record_mem_read(ctx, load_n, bb_id, &lv.mem_targets, false, false);

                DFGNodeID u_node = dfg_add_node(
                    ctx,
                    DFG_OP_UNARY,
                    expr_id,
                    IR_INVALID_ID,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                (void)dfg_add_data_arc(ctx, load_n, u_node, 0, IR_INVALID_ID);

                DFGNodeID store_n = dfg_add_node(
                    ctx,
                    DFG_OP_STORE,
                    expr_id,
                    lv.var_entity_id,
                    primary_loc,
                    bb_id,
                    ent->type_id
                );
                uint32_t val_slot = 0;
                if (lv.has_addr_src) {
                    (void)attach_operand_to_consumer(ctx, &lv.addr_src, store_n, true, 0, false, bb_id);
                    val_slot = 1;
                }
                (void)dfg_add_data_arc(ctx, u_node, store_n, val_slot, IR_INVALID_ID);
                (void)record_mem_write(ctx, store_n, bb_id, &lv.mem_targets, false, false);
                return make_node_source(is_postfix ? load_n : u_node, NULL);
            }

            /* 4. Ordinary pure unary computation (`-x`, `!x`, `~x`, `+x`) */
            OperandSource child_src = eval_expr_source(ctx, op_child, bb_id);
            DFGNodeID u_node = dfg_add_node(
                ctx,
                DFG_OP_UNARY,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            (void)attach_operand_to_consumer(ctx, &child_src, u_node, true, 0, false, bb_id);
            return make_node_source(u_node, NULL);
        }

        case IR_TYPE_MEMBER_EXPR:
        case IR_TYPE_INDEX_EXPR: {
            LValueInfo lv = resolve_lvalue(ctx, expr_id, bb_id);
            MemoryLocationID primary_loc = lv.mem_targets.count == 1
                ? lv.mem_targets.ids[0]
                : MEM_LOC_INVALID_ID;
            DFGNodeID load_n = dfg_add_node(
                ctx,
                DFG_OP_LOAD,
                expr_id,
                lv.var_entity_id,
                primary_loc,
                bb_id,
                ent->type_id
            );
            if (lv.has_addr_src) {
                (void)attach_operand_to_consumer(ctx, &lv.addr_src, load_n, true, 0, false, bb_id);
            }
            (void)record_mem_read(ctx, load_n, bb_id, &lv.mem_targets, false, false);
            return make_node_source(load_n, NULL);
        }

        case IR_TYPE_CAST_EXPR: {
            EntityID val_child = ir_get_first_child(ctx->ir, expr_id);
            OperandSource val_src = eval_expr_source(ctx, val_child, bb_id);
            DFGNodeID cast_n = dfg_add_node(
                ctx,
                DFG_OP_CAST,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            (void)attach_operand_to_consumer(ctx, &val_src, cast_n, true, 0, false, bb_id);
            if (cast_n != DFG_NODE_INVALID_ID) {
                ctx->node_pts[cast_n - 1] = val_src.eval.pts;
            }
            return make_node_source(cast_n, &val_src.eval.pts);
        }

        case IR_TYPE_CONDITIONAL_EXPR: {
            EntityID c_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_CONDITION);
            EntityID t_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_THEN);
            EntityID e_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_ELSE);
            OperandSource c_src = eval_expr_source(ctx, c_id, bb_id);
            OperandSource t_src = eval_expr_source(ctx, t_id, bb_id);
            OperandSource e_src = eval_expr_source(ctx, e_id, bb_id);

            DFGNodeID cond_n = dfg_add_node(
                ctx,
                DFG_OP_CONDITIONAL,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            (void)attach_operand_to_consumer(ctx, &c_src, cond_n, true, 0, false, bb_id);
            (void)attach_operand_to_consumer(ctx, &t_src, cond_n, true, 1, false, bb_id);
            (void)attach_operand_to_consumer(ctx, &e_src, cond_n, true, 2, false, bb_id);

            LocTargetSet pts;
            loc_set_clear(&pts);
            loc_set_merge(&pts, &t_src.eval.pts, unk_id);
            loc_set_merge(&pts, &e_src.eval.pts, unk_id);
            if (cond_n != DFG_NODE_INVALID_ID) {
                ctx->node_pts[cond_n - 1] = pts;
            }
            return make_node_source(cond_n, &pts);
        }

        case IR_TYPE_INIT_LIST_EXPR: {
            DFGNodeID list_n = dfg_add_node(
                ctx,
                DFG_OP_INIT_LIST,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            uint32_t slot = 0;
            for (EntityID c = ir_get_first_child(ctx->ir, expr_id);
                 c != IR_INVALID_ID;
                 c = ir_get_next_sibling(ctx->ir, c)) {
                OperandSource elem_src = eval_expr_source(ctx, c, bb_id);
                (void)attach_operand_to_consumer(ctx, &elem_src, list_n, true, slot++, false, bb_id);
            }
            return make_node_source(list_n, NULL);
        }

        case IR_TYPE_ASSIGNMENT_EXPR: {
            EntityID lhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
            EntityID rhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
            bool is_compound = ent->name != NULL && strcmp(ent->name, "=") != 0;

            OperandSource rhs_src = eval_expr_source(ctx, rhs_id, bb_id);
            LValueInfo lv = resolve_lvalue(ctx, lhs_id, bb_id);

            if (lv.is_direct_var) {
                OperandSource val_to_assign = rhs_src;
                if (is_compound) {
                    OperandSource old_lhs;
                    memset(&old_lhs, 0, sizeof(old_lhs));
                    old_lhs.is_direct_var = true;
                    old_lhs.var_index = lv.var_index;

                    LocTargetSet compound_pts;
                    loc_set_clear(&compound_pts);
                    loc_set_merge(&compound_pts, &ctx->vars[lv.var_index].current_pts, unk_id);
                    loc_set_merge(&compound_pts, &rhs_src.eval.pts, unk_id);

                    DFGNodeID bin_n = dfg_add_node(
                        ctx,
                        DFG_OP_BINARY,
                        expr_id,
                        IR_INVALID_ID,
                        MEM_LOC_INVALID_ID,
                        bb_id,
                        ent->type_id
                    );
                    (void)attach_operand_to_consumer(ctx, &old_lhs, bin_n, true, 0, false, bb_id);
                    (void)attach_operand_to_consumer(ctx, &rhs_src, bin_n, true, 1, false, bb_id);
                    if (bin_n != DFG_NODE_INVALID_ID) {
                        ctx->node_pts[bin_n - 1] = compound_pts;
                    }
                    val_to_assign = make_node_source(bin_n, &compound_pts);
                }

                DFGNodeID assign_n = dfg_add_node(
                    ctx,
                    DFG_OP_ASSIGN,
                    expr_id,
                    lv.var_entity_id,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                (void)attach_operand_to_consumer(ctx, &val_to_assign, assign_n, true, 0, false, bb_id);

                ctx->active_block_defs[lv.var_index] = assign_n;
                ctx->vars[lv.var_index].current_pts = val_to_assign.eval.pts;
                if (assign_n != DFG_NODE_INVALID_ID) {
                    ctx->node_pts[assign_n - 1] = val_to_assign.eval.pts;
                }
                return make_node_source(assign_n, &val_to_assign.eval.pts);
            }

            /* Memory-tracked assignment -> explicit DFG_OP_STORE (§4.3.F) */
            MemoryLocationID primary_loc = lv.mem_targets.count == 1
                ? lv.mem_targets.ids[0]
                : MEM_LOC_INVALID_ID;

            OperandSource stored_val_src = rhs_src;
            if (is_compound) {
                DFGNodeID load_n = dfg_add_node(
                    ctx,
                    DFG_OP_LOAD,
                    lhs_id != IR_INVALID_ID ? lhs_id : expr_id,
                    lv.var_entity_id,
                    primary_loc,
                    bb_id,
                    ent->type_id
                );
                if (lv.has_addr_src) {
                    (void)attach_operand_to_consumer(ctx, &lv.addr_src, load_n, true, 0, false, bb_id);
                }
                (void)record_mem_read(ctx, load_n, bb_id, &lv.mem_targets, false, false);

                DFGNodeID bin_n = dfg_add_node(
                    ctx,
                    DFG_OP_BINARY,
                    expr_id,
                    IR_INVALID_ID,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                (void)dfg_add_data_arc(ctx, load_n, bin_n, 0, IR_INVALID_ID);
                (void)attach_operand_to_consumer(ctx, &rhs_src, bin_n, true, 1, false, bb_id);
                stored_val_src = make_node_source(bin_n, NULL);
            }

            DFGNodeID store_n = dfg_add_node(
                ctx,
                DFG_OP_STORE,
                expr_id,
                lv.var_entity_id,
                primary_loc,
                bb_id,
                ent->type_id
            );
            uint32_t val_slot = 0;
            if (lv.has_addr_src) {
                (void)attach_operand_to_consumer(ctx, &lv.addr_src, store_n, true, 0, false, bb_id);
                val_slot = 1;
            }
            (void)attach_operand_to_consumer(ctx, &stored_val_src, store_n, true, val_slot, false, bb_id);
            (void)record_mem_write(ctx, store_n, bb_id, &lv.mem_targets, false, false);
            return make_node_source(store_n, &stored_val_src.eval.pts);
        }

        case IR_TYPE_CALL_EXPR: {
            /* §4.3.G & §7: Single composite function-call boundary node */
            EntityID callee_child = find_child_by_role(ctx->ir, expr_id, IR_ROLE_CALLEE);
            EntityID resolved_callee = ent->definition_id;
            bool is_indirect_call = false;

            if (callee_child != IR_INVALID_ID) {
                const IREntity* ce = ir_get_entity_const(ctx->ir, callee_child);
                if (ce != NULL && ce->type == IR_TYPE_REFERENCE_EXPR) {
                    EntityID ct = dfg_resolve_reference(ctx->ir, callee_child);
                    const IREntity* cte = ir_get_entity_const(ctx->ir, ct);
                    if (cte != NULL &&
                        (cte->type == IR_TYPE_VARIABLE ||
                         cte->type == IR_TYPE_PARAMETER ||
                         cte->type == IR_TYPE_GLOBAL_VARIABLE)) {
                        is_indirect_call = true;
                    } else if (cte != NULL &&
                               (cte->type == IR_TYPE_FUNCTION_DEF || cte->type == IR_TYPE_FUNCTION_DECL)) {
                        if (resolved_callee == IR_INVALID_ID) {
                            EntityID rdef = resolve_definition(ctx->ir, cte);
                            resolved_callee = rdef != IR_INVALID_ID ? rdef : ct;
                        }
                    }
                } else if (ce != NULL) {
                    is_indirect_call = true;
                }
            } else if (ent->name == NULL || ent->name[0] == '\0') {
                is_indirect_call = true;
            }

            DFGNodeID call_n = dfg_add_node(
                ctx,
                DFG_OP_CALL,
                expr_id,
                resolved_callee,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );

            if (is_indirect_call && callee_child != IR_INVALID_ID) {
                OperandSource callee_src = eval_expr_source(ctx, callee_child, bb_id);
                (void)attach_operand_to_consumer(ctx, &callee_src, call_n, false, 0, true, bb_id);
            }

            LocTargetSet call_mem_targets;
            loc_set_clear(&call_mem_targets);
            uint32_t arg_idx = 0;

            for (EntityID c = ir_get_first_child(ctx->ir, expr_id);
                 c != IR_INVALID_ID;
                 c = ir_get_next_sibling(ctx->ir, c)) {
                const IREntity* ce = ir_get_entity_const(ctx->ir, c);
                if (ce == NULL || ce->role != IR_ROLE_ARG) {
                    continue;
                }
                OperandSource arg_src = eval_expr_source(ctx, c, bb_id);
                (void)attach_operand_to_consumer(ctx, &arg_src, call_n, true, arg_idx++, false, bb_id);
                loc_set_merge(&call_mem_targets, &arg_src.eval.pts, unk_id);
            }

            LocTargetSet ret_pts;
            loc_set_clear(&ret_pts);
            if (!is_indirect_call && is_heap_alloc_call_name(ent->name)) {
                /* §8.4 HEAP: Allocation site produces an abstract heap MemoryLocationID */
                MemoryLocationID heap_loc = dfg_intern_location(
                    ctx,
                    MEM_LOC_HEAP,
                    expr_id,
                    MEM_LOC_INVALID_ID,
                    NULL,
                    false,
                    false,
                    0
                );
                loc_set_add(&ret_pts, heap_loc, unk_id);
            } else {
                /* Include tracked global variables in potential call memory side-effects */
                for (size_t i = 0; i < ctx->var_count; i++) {
                    const IREntity* ve = ir_get_entity_const(ctx->ir, ctx->vars[i].entity_id);
                    if (ve != NULL && ve->type == IR_TYPE_GLOBAL_VARIABLE &&
                        ctx->vars[i].stack_or_global_loc != MEM_LOC_INVALID_ID) {
                        loc_set_add(&call_mem_targets, ctx->vars[i].stack_or_global_loc, unk_id);
                    }
                }

                bool unresolved_target = is_indirect_call || resolved_callee == IR_INVALID_ID;
                if (unresolved_target) {
                    ctx->has_partial_or_error = true;
                }

                if (call_mem_targets.count > 0 || call_mem_targets.has_unknown) {
                    if (call_mem_targets.has_unknown) {
                        loc_set_add(&call_mem_targets, unk_id, unk_id);
                    }
                    (void)record_mem_read(
                        ctx,
                        call_n,
                        bb_id,
                        &call_mem_targets,
                        true,
                        unresolved_target
                    );
                    (void)record_mem_write(
                        ctx,
                        call_n,
                        bb_id,
                        &call_mem_targets,
                        true,
                        unresolved_target
                    );
                }

                if (type_is_pointer(ctx->ir, ent->type_id)) {
                    loc_set_add(&ret_pts, unk_id, unk_id);
                }
            }

            if (call_n != DFG_NODE_INVALID_ID) {
                ctx->node_pts[call_n - 1] = ret_pts;
            }
            return make_node_source(call_n, &ret_pts);
        }

        default: {
            DFGNodeID unk = dfg_add_node(
                ctx,
                DFG_OP_UNKNOWN,
                expr_id,
                IR_INVALID_ID,
                MEM_LOC_INVALID_ID,
                bb_id,
                ent->type_id
            );
            ctx->has_partial_or_error = true;
            return make_node_source(unk, NULL);
        }
    }
}

static void lower_block_statement(DFGBuilderCtx* ctx, EntityID stmt_id, BasicBlockID bb_id) {
    const IREntity* ent = ir_get_entity_const(ctx->ir, stmt_id);
    if (ent == NULL || ctx->oom_error) {
        return;
    }

    switch (ent->type) {
        case IR_TYPE_CASE_STMT:
        case IR_TYPE_DEFAULT_STMT:
        case IR_TYPE_LABEL_STMT:
        case IR_TYPE_BREAK_STMT:
        case IR_TYPE_CONTINUE_STMT:
        case IR_TYPE_GOTO_STMT:
            return;

        case IR_TYPE_VARIABLE: {
            EntityID init_expr = find_child_by_role(ctx->ir, stmt_id, IR_ROLE_INIT);
            if (init_expr == IR_INVALID_ID) {
                /* §4.3.A: Uninitialized declaration establishes no initialized definition */
                return;
            }

            OperandSource init_src = eval_expr_source(ctx, init_expr, bb_id);
            int v_idx = find_tracked_var(ctx, stmt_id);
            if (v_idx >= 0 && !ctx->vars[v_idx].is_memory_tracked) {
                DFGNodeID init_n = dfg_add_node(
                    ctx,
                    DFG_OP_INIT,
                    stmt_id,
                    stmt_id,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                (void)attach_operand_to_consumer(ctx, &init_src, init_n, true, 0, false, bb_id);
                ctx->active_block_defs[v_idx] = init_n;
                ctx->vars[v_idx].current_pts = init_src.eval.pts;
                if (init_n != DFG_NODE_INVALID_ID) {
                    ctx->node_pts[init_n - 1] = init_src.eval.pts;
                }
            } else if (v_idx >= 0) {
                MemoryLocationID mloc = ctx->vars[v_idx].stack_or_global_loc;
                DFGNodeID store_n = dfg_add_node(
                    ctx,
                    DFG_OP_STORE,
                    stmt_id,
                    stmt_id,
                    mloc,
                    bb_id,
                    ent->type_id
                );
                (void)attach_operand_to_consumer(ctx, &init_src, store_n, true, 0, false, bb_id);
                LocTargetSet tset;
                loc_set_clear(&tset);
                loc_set_add(&tset, mloc, dfg_get_or_create_unknown_loc(ctx));
                (void)record_mem_write(ctx, store_n, bb_id, &tset, false, false);
            }
            return;
        }

        case IR_TYPE_RETURN_STMT: {
            EntityID ret_expr = find_child_by_role(ctx->ir, stmt_id, IR_ROLE_RETURN_VALUE);
            if (ret_expr != IR_INVALID_ID) {
                OperandSource r_src = eval_expr_source(ctx, ret_expr, bb_id);
                const IREntity* re = ir_get_entity_const(ctx->ir, ret_expr);
                DFGNodeID ret_n = dfg_add_node(
                    ctx,
                    DFG_OP_RETURN,
                    stmt_id,
                    IR_INVALID_ID,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    re != NULL ? re->type_id : TYPE_INVALID_ID
                );
                (void)attach_operand_to_consumer(ctx, &r_src, ret_n, true, 0, false, bb_id);
            }
            return;
        }

        default: {
            /* Expression statement or branch condition root expression */
            OperandSource src = eval_expr_source(ctx, stmt_id, bb_id);
            const BasicBlock* block = cfg_get_block(ctx->cfg, bb_id);
            EntityID condition_id = block != NULL
                ? find_child_by_role(ctx->ir, block->terminator_id, IR_ROLE_CONDITION)
                : IR_INVALID_ID;
            bool is_control_condition = condition_id == stmt_id;
            if (!is_control_condition && block != NULL) {
                for (size_t i = 0; i < block->outgoing_count; i++) {
                    const CFGEdge* edge = cfg_get_edge(ctx->cfg, block->outgoing_edges[i]);
                    if (edge != NULL &&
                        (edge->type == EDGE_TRUE || edge->type == EDGE_FALSE) &&
                        edge->trigger_id == stmt_id) {
                        is_control_condition = true;
                        break;
                    }
                }
            }

            if (src.is_direct_var && is_control_condition) {
                EntityID variable_id = ctx->vars[src.var_index].entity_id;
                DFGNodeID condition_node = dfg_add_node(
                    ctx,
                    DFG_OP_CONDITION,
                    stmt_id,
                    variable_id,
                    MEM_LOC_INVALID_ID,
                    bb_id,
                    ent->type_id
                );
                (void)attach_operand_to_consumer(
                    ctx,
                    &src,
                    condition_node,
                    true,
                    0,
                    false,
                    bb_id
                );
            }
            return;
        }
    }
}

/*
 * ============================================================================
 * CFG-Integrated PHI Placement & Direct Variable Wiring (§4.3.D, §12.3)
 * ============================================================================
 */

static int resolve_direct_variable_phis_and_uses(DFGBuilderCtx* ctx) {
    size_t B = ctx->cfg->block_count;
    size_t V = ctx->var_count;
    if (B == 0 || V == 0) {
        return 0;
    }

    DFGNodeID* in_defs = (DFGNodeID*)calloc(B * V, sizeof(DFGNodeID));
    DFGNodeID* out_defs = (DFGNodeID*)calloc(B * V, sizeof(DFGNodeID));
    DFGNodeID* uninit_nodes = (DFGNodeID*)calloc(V, sizeof(DFGNodeID));
    if (in_defs == NULL || out_defs == NULL || uninit_nodes == NULL) {
        free(in_defs);
        free(out_defs);
        free(uninit_nodes);
        ctx->oom_error = true;
        return -1;
    }

    /* Sentinel `(DFGNodeID)UINT32_MAX` denotes "uninitialized along entry path" during solver */
    const DFGNodeID UNINIT_SENTINEL = (DFGNodeID)UINT32_MAX;
    size_t entry_idx = (size_t)ctx->cfg->entry_block - 1;
    for (size_t v = 0; v < V; v++) {
        if (ctx->vars[v].is_memory_tracked) {
            continue;
        }
        DFGNodeID entry_local = ctx->block_out_defs[entry_idx * V + v];
        out_defs[entry_idx * V + v] = (entry_local != DFG_NODE_INVALID_ID)
            ? entry_local
            : UNINIT_SENTINEL;
    }

    bool changed = true;
    while (changed && !ctx->oom_error) {
        changed = false;
        for (size_t b = 0; b < B; b++) {
            const BasicBlock* bb = &ctx->cfg->blocks[b];
            if (bb->id == ctx->cfg->entry_block) {
                continue;
            }

            for (size_t v = 0; v < V; v++) {
                if (ctx->vars[v].is_memory_tracked) {
                    continue;
                }

                DFGNodeID existing_phi = ctx->block_phi_nodes[b * V + v];
                DFGNodeID merged_in = DFG_NODE_INVALID_ID;

                if (existing_phi != DFG_NODE_INVALID_ID) {
                    merged_in = existing_phi;
                } else {
                    DFGNodeID first_val = DFG_NODE_INVALID_ID;
                    bool multiple_distinct = false;

                    for (size_t p = 0; p < bb->incoming_count; p++) {
                        BasicBlockID pred_id = cfg_block_get_predecessor(ctx->cfg, bb->id, p, NULL);
                        const BasicBlock* pred_bb = cfg_get_block(ctx->cfg, pred_id);
                        if (pred_bb == NULL || !pred_bb->is_reachable) {
                            continue;
                        }
                        DFGNodeID pval = out_defs[((size_t)pred_id - 1) * V + v];
                        if (pval == DFG_NODE_INVALID_ID) {
                            continue;
                        }
                        if (first_val == DFG_NODE_INVALID_ID) {
                            first_val = pval;
                        } else if (first_val != pval) {
                            multiple_distinct = true;
                            break;
                        }
                    }

                    if (multiple_distinct) {
                        const IREntity* vent = ir_get_entity_const(ctx->ir, ctx->vars[v].entity_id);
                        DFGNodeID phi_n = dfg_add_node(
                            ctx,
                            DFG_OP_PHI,
                            ctx->vars[v].entity_id,
                            ctx->vars[v].entity_id,
                            MEM_LOC_INVALID_ID,
                            bb->id,
                            vent != NULL ? vent->type_id : TYPE_INVALID_ID
                        );
                        ctx->block_phi_nodes[b * V + v] = phi_n;
                        merged_in = phi_n;
                    } else {
                        merged_in = first_val;
                    }
                }

                if (in_defs[b * V + v] != merged_in) {
                    in_defs[b * V + v] = merged_in;
                    changed = true;
                }

                DFGNodeID local_def = ctx->block_out_defs[b * V + v];
                DFGNodeID new_out = (local_def != DFG_NODE_INVALID_ID) ? local_def : merged_in;
                if (out_defs[b * V + v] != new_out) {
                    out_defs[b * V + v] = new_out;
                    changed = true;
                }
            }
        }
    }

    /* Materialize DFG_OP_UNINIT_DEF only when actually reached by a PHI or deferred use */
    for (size_t b = 0; b < B && !ctx->oom_error; b++) {
        const BasicBlock* bb = &ctx->cfg->blocks[b];
        for (size_t v = 0; v < V; v++) {
            DFGNodeID phi_n = ctx->block_phi_nodes[b * V + v];
            if (phi_n == DFG_NODE_INVALID_ID) {
                continue;
            }

            uint32_t slot = 0;
            LocTargetSet merged_pts;
            loc_set_clear(&merged_pts);
            MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);

            for (size_t p = 0; p < bb->incoming_count; p++) {
                CFGEdgeID edge_id = CFG_EDGE_INVALID_ID;
                BasicBlockID pred_id = cfg_block_get_predecessor(ctx->cfg, bb->id, p, &edge_id);
                const BasicBlock* pred_bb = cfg_get_block(ctx->cfg, pred_id);
                if (pred_bb == NULL || !pred_bb->is_reachable) {
                    continue;
                }

                DFGNodeID pval = out_defs[((size_t)pred_id - 1) * V + v];
                if (pval == UNINIT_SENTINEL || pval == DFG_NODE_INVALID_ID) {
                    if (uninit_nodes[v] == DFG_NODE_INVALID_ID) {
                        const IREntity* vent = ir_get_entity_const(ctx->ir, ctx->vars[v].entity_id);
                        uninit_nodes[v] = dfg_add_node(
                            ctx,
                            DFG_OP_UNINIT_DEF,
                            ctx->vars[v].entity_id,
                            ctx->vars[v].entity_id,
                            MEM_LOC_INVALID_ID,
                            ctx->cfg->entry_block,
                            vent != NULL ? vent->type_id : TYPE_INVALID_ID
                        );
                    }
                    pval = uninit_nodes[v];
                }

                (void)dfg_add_arc_full(
                    ctx,
                    pval,
                    phi_n,
                    DFG_EDGE_DATA_FLOW,
                    DFG_CERTAINTY_CONFIRMED,
                    true,
                    slot++,
                    false,
                    ctx->vars[v].entity_id,
                    MEM_LOC_INVALID_ID,
                    DFG_ALIAS_NONE,
                    pred_id,
                    edge_id
                );

                if (pval != DFG_NODE_INVALID_ID && (size_t)pval <= ctx->node_pts_capacity) {
                    loc_set_merge(&merged_pts, &ctx->node_pts[pval - 1], unk_id);
                }
            }
            ctx->node_pts[phi_n - 1] = merged_pts;
        }
    }

    /* Wire all cross-block deferred uses */
    for (size_t i = 0; i < ctx->deferred_use_count && !ctx->oom_error; i++) {
        const DeferredVarUse* u = &ctx->deferred_uses[i];
        size_t b = (size_t)u->block_id - 1;
        size_t v = u->var_index;
        DFGNodeID def_n = in_defs[b * V + v];

        if (def_n == UNINIT_SENTINEL || def_n == DFG_NODE_INVALID_ID) {
            if (uninit_nodes[v] == DFG_NODE_INVALID_ID) {
                const IREntity* vent = ir_get_entity_const(ctx->ir, ctx->vars[v].entity_id);
                uninit_nodes[v] = dfg_add_node(
                    ctx,
                    DFG_OP_UNINIT_DEF,
                    ctx->vars[v].entity_id,
                    ctx->vars[v].entity_id,
                    MEM_LOC_INVALID_ID,
                    u->block_id,
                    vent != NULL ? vent->type_id : TYPE_INVALID_ID
                );
            }
            def_n = uninit_nodes[v];
        }

        (void)dfg_add_arc_full(
            ctx,
            def_n,
            u->consumer_node,
            DFG_EDGE_DATA_FLOW,
            DFG_CERTAINTY_CONFIRMED,
            u->has_operand_index,
            u->operand_index,
            u->is_callee_target,
            ctx->vars[v].entity_id,
            MEM_LOC_INVALID_ID,
            DFG_ALIAS_NONE,
            BB_INVALID_ID,
            CFG_EDGE_INVALID_ID
        );
    }

    free(in_defs);
    free(out_defs);
    free(uninit_nodes);
    return ctx->oom_error ? -1 : 0;
}

/*
 * ============================================================================
 * Forward Reaching-Memory-Writes Dataflow Pass (§9, §10)
 * ============================================================================
 */

static DFGAliasKind query_event_alias(
    const DFG* dfg,
    const LocTargetSet* write_set,
    const LocTargetSet* read_set,
    MemoryLocationID* out_matched_loc
) {
    if (out_matched_loc != NULL) {
        *out_matched_loc = MEM_LOC_INVALID_ID;
    }

    if (write_set->has_unknown || read_set->has_unknown) {
        if (out_matched_loc != NULL) {
            *out_matched_loc = dfg->unknown_loc_id;
        }
        return DFG_ALIAS_UNKNOWN;
    }

    DFGAliasKind best = DFG_ALIAS_NONE;
    for (size_t i = 0; i < write_set->count; i++) {
        for (size_t j = 0; j < read_set->count; j++) {
            DFGAliasKind rel = dfg_query_alias(dfg, write_set->ids[i], read_set->ids[j]);
            if (rel == DFG_ALIAS_NONE || rel == DFG_ALIAS_INVALID) {
                continue;
            }
            if (rel == DFG_ALIAS_UNKNOWN) {
                if (out_matched_loc != NULL) *out_matched_loc = read_set->ids[j];
                return DFG_ALIAS_UNKNOWN;
            }
            if (rel == DFG_ALIAS_MUST && write_set->count == 1 && read_set->count == 1) {
                if (out_matched_loc != NULL) *out_matched_loc = read_set->ids[j];
                return DFG_ALIAS_MUST;
            }
            best = DFG_ALIAS_MAY;
            if (out_matched_loc != NULL && *out_matched_loc == MEM_LOC_INVALID_ID) {
                *out_matched_loc = read_set->ids[j];
            }
        }
    }
    return best;
}

static bool write_must_kills_older(
    const DFG* dfg,
    const MemAccessEvent* newer_w,
    const MemAccessEvent* older_w
) {
    if (newer_w->is_weak_call_effect ||
        newer_w->targets.has_unknown ||
        newer_w->targets.count != 1 ||
        older_w->targets.has_unknown ||
        older_w->targets.count != 1) {
        return false;
    }
    return dfg_query_alias(dfg, newer_w->targets.ids[0], older_w->targets.ids[0]) == DFG_ALIAS_MUST;
}

static void apply_write_to_bitvec(
    const DFG* dfg,
    const MemAccessEvent* writes,
    size_t W,
    size_t w_idx,
    uint8_t* active,
    uint8_t* tainted_by_may
) {
    const MemAccessEvent* nw = &writes[w_idx];
    for (size_t k = 0; k < W; k++) {
        if (!active[k]) {
            continue;
        }
        if (write_must_kills_older(dfg, nw, &writes[k])) {
            active[k] = 0;
            tainted_by_may[k] = 0;
        } else if (!writes[k].is_unknown_entry_seed && !nw->is_unknown_entry_seed) {
            MemoryLocationID dummy = MEM_LOC_INVALID_ID;
            DFGAliasKind rel = query_event_alias(dfg, &nw->targets, &writes[k].targets, &dummy);
            if (rel == DFG_ALIAS_MAY || rel == DFG_ALIAS_UNKNOWN) {
                tainted_by_may[k] = 1;
            }
        }
    }
    active[w_idx] = 1;
    tainted_by_may[w_idx] = 0;
}

static int wire_memory_dependencies(DFGBuilderCtx* ctx) {
    size_t W = ctx->mem_write_count;
    size_t B = ctx->cfg->block_count;
    if (W == 0 || ctx->mem_read_count == 0 || B == 0) {
        return 0;
    }

    uint8_t* in_active = (uint8_t*)calloc(B * W, sizeof(uint8_t));
    uint8_t* out_active = (uint8_t*)calloc(B * W, sizeof(uint8_t));
    uint8_t* in_tainted = (uint8_t*)calloc(B * W, sizeof(uint8_t));
    uint8_t* out_tainted = (uint8_t*)calloc(B * W, sizeof(uint8_t));
    uint8_t* cur_active = (uint8_t*)calloc(W, sizeof(uint8_t));
    uint8_t* cur_tainted = (uint8_t*)calloc(W, sizeof(uint8_t));

    if (!in_active || !out_active || !in_tainted || !out_tainted || !cur_active || !cur_tainted) {
        free(in_active);
        free(out_active);
        free(in_tainted);
        free(out_tainted);
        free(cur_active);
        free(cur_tainted);
        ctx->oom_error = true;
        return -1;
    }

    /* 1. Fixed-point reaching-writes propagation over CFG */
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t b = 0; b < B; b++) {
            const BasicBlock* bb = &ctx->cfg->blocks[b];
            memset(cur_active, 0, W);
            memset(cur_tainted, 0, W);

            size_t active_preds = 0;
            for (size_t p = 0; p < bb->incoming_count; p++) {
                BasicBlockID pred_id = cfg_block_get_predecessor(ctx->cfg, bb->id, p, NULL);
                const BasicBlock* pred_bb = cfg_get_block(ctx->cfg, pred_id);
                if (pred_bb == NULL || !pred_bb->is_reachable) {
                    continue;
                }
                active_preds++;
                size_t pb = (size_t)pred_id - 1;
                for (size_t w = 0; w < W; w++) {
                    if (out_active[pb * W + w]) {
                        cur_active[w] = 1;
                        if (out_tainted[pb * W + w]) {
                            cur_tainted[w] = 1;
                        }
                    }
                }
            }

            /* If a write only reaches along SOME (not all) reachable predecessor paths, it is conditional */
            if (active_preds > 1) {
                for (size_t w = 0; w < W; w++) {
                    if (!cur_active[w]) continue;
                    for (size_t p = 0; p < bb->incoming_count; p++) {
                        BasicBlockID pred_id = cfg_block_get_predecessor(ctx->cfg, bb->id, p, NULL);
                        const BasicBlock* pred_bb = cfg_get_block(ctx->cfg, pred_id);
                        if (pred_bb == NULL || !pred_bb->is_reachable) continue;
                        if (!out_active[((size_t)pred_id - 1) * W + w]) {
                            cur_tainted[w] = 1;
                            break;
                        }
                    }
                }
            }

            for (size_t w = 0; w < W; w++) {
                if (in_active[b * W + w] != cur_active[w] ||
                    in_tainted[b * W + w] != cur_tainted[w]) {
                    in_active[b * W + w] = cur_active[w];
                    in_tainted[b * W + w] = cur_tainted[w];
                    changed = true;
                }
            }

            for (size_t e = 0; e < ctx->block_mem_event_counts[b]; e++) {
                int32_t code = ctx->block_mem_events[b][e];
                if (code > 0) {
                    apply_write_to_bitvec(
                        ctx->dfg,
                        ctx->mem_writes,
                        W,
                        (size_t)(code - 1),
                        cur_active,
                        cur_tainted
                    );
                }
            }

            for (size_t w = 0; w < W; w++) {
                if (out_active[b * W + w] != cur_active[w] ||
                    out_tainted[b * W + w] != cur_tainted[w]) {
                    out_active[b * W + w] = cur_active[w];
                    out_tainted[b * W + w] = cur_tainted[w];
                    changed = true;
                }
            }
        }
    }

    /* 2. Materialize DFG_EDGE_MEMORY_DEP edges at every memory read event */
    for (size_t b = 0; b < B && !ctx->oom_error; b++) {
        memcpy(cur_active, &in_active[b * W], W);
        memcpy(cur_tainted, &in_tainted[b * W], W);

        for (size_t e = 0; e < ctx->block_mem_event_counts[b] && !ctx->oom_error; e++) {
            int32_t code = ctx->block_mem_events[b][e];
            if (code > 0) {
                apply_write_to_bitvec(
                    ctx->dfg,
                    ctx->mem_writes,
                    W,
                    (size_t)(code - 1),
                    cur_active,
                    cur_tainted
                );
            } else if (code < 0) {
                const MemAccessEvent* rd = &ctx->mem_reads[(size_t)(-code - 1)];
                size_t matching_writes = 0;
                for (size_t w = 0; w < W; w++) {
                    if (!cur_active[w]) continue;
                    const MemAccessEvent* wr = &ctx->mem_writes[w];
                    if (wr->node_id == rd->node_id) continue;
                    if (wr->is_unknown_entry_seed && !rd->targets.has_unknown) continue;
                    MemoryLocationID mloc = MEM_LOC_INVALID_ID;
                    DFGAliasKind rel = query_event_alias(ctx->dfg, &wr->targets, &rd->targets, &mloc);
                    if (rel != DFG_ALIAS_NONE && rel != DFG_ALIAS_INVALID) {
                        matching_writes++;
                    }
                }

                for (size_t w = 0; w < W; w++) {
                    if (!cur_active[w]) continue;
                    const MemAccessEvent* wr = &ctx->mem_writes[w];
                    if (wr->node_id == rd->node_id) continue;
                    if (wr->is_unknown_entry_seed && !rd->targets.has_unknown) continue;

                    MemoryLocationID mloc = MEM_LOC_INVALID_ID;
                    DFGAliasKind rel = query_event_alias(ctx->dfg, &wr->targets, &rd->targets, &mloc);
                    if (rel == DFG_ALIAS_NONE || rel == DFG_ALIAS_INVALID) {
                        continue;
                    }

                    DFGCertainty cert = DFG_CERTAINTY_CONFIRMED;
                    if (rel == DFG_ALIAS_UNKNOWN || wr->is_unknown_callee || rd->is_unknown_callee) {
                        cert = DFG_CERTAINTY_UNKNOWN;
                    } else if (rel == DFG_ALIAS_MAY ||
                               wr->is_weak_call_effect ||
                               rd->is_weak_call_effect ||
                               cur_tainted[w] ||
                               matching_writes > 1) {
                        cert = DFG_CERTAINTY_POSSIBLE;
                    }

                    (void)dfg_add_arc_full(
                        ctx,
                        wr->node_id,
                        rd->node_id,
                        DFG_EDGE_MEMORY_DEP,
                        cert,
                        false,
                        0,
                        false,
                        IR_INVALID_ID,
                        mloc,
                        rel,
                        BB_INVALID_ID,
                        CFG_EDGE_INVALID_ID
                    );
                }
            }
        }
    }

    free(in_active);
    free(out_active);
    free(in_tainted);
    free(out_tainted);
    free(cur_active);
    free(cur_tainted);
    return ctx->oom_error ? -1 : 0;
}

/*
 * ============================================================================
 * Core Intraprocedural Function DFG Builder
 * ============================================================================
 */

/*
 * ============================================================================
 * CFG-Wide Points-To Fixed-Point Pre-Pass for Direct Pointer Variables
 * ============================================================================
 * Computes conservative per-block entry points-to sets across branches and loops
 * before lowering indirect `*p` / `p->f` / `p[i]` memory operations.
 */

typedef struct {
    bool may_be_uninit;
    LocTargetSet pts;
} PtrFlowState;

static LocTargetSet effective_ptr_var_pts(const PtrFlowState* st, MemoryLocationID unk_id) {
    LocTargetSet res = st->pts;
    if (st->may_be_uninit && res.count > 0) {
        loc_set_add(&res, unk_id, unk_id);
    }
    return res;
}

static PtrFlowState preview_expr_pts(DFGBuilderCtx* ctx, EntityID expr_id, PtrFlowState* cur_vars);

static LocTargetSet preview_lvalue_targets(
    DFGBuilderCtx* ctx,
    EntityID expr_id,
    PtrFlowState* cur_vars,
    int* out_direct_var_idx
) {
    if (out_direct_var_idx != NULL) {
        *out_direct_var_idx = -1;
    }
    LocTargetSet targets;
    loc_set_clear(&targets);
    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);
    const IREntity* ent = ir_get_entity_const(ctx->ir, expr_id);
    if (ent == NULL) {
        loc_set_add(&targets, unk_id, unk_id);
        return targets;
    }

    if (ent->type == IR_TYPE_REFERENCE_EXPR) {
        EntityID target_id = dfg_resolve_reference(ctx->ir, expr_id);
        int v_idx = find_tracked_var(ctx, target_id);
        if (v_idx >= 0) {
            if (!ctx->vars[v_idx].is_memory_tracked) {
                if (out_direct_var_idx != NULL) {
                    *out_direct_var_idx = v_idx;
                }
                return targets;
            }
            loc_set_add(&targets, ctx->vars[v_idx].stack_or_global_loc, unk_id);
            return targets;
        }
        loc_set_add(&targets, unk_id, unk_id);
        return targets;
    }

    if (ent->type == IR_TYPE_UNARY_EXPR && ent->name != NULL && strcmp(ent->name, "*") == 0) {
        EntityID ptr_child = ir_get_first_child(ctx->ir, expr_id);
        PtrFlowState ptr_st = preview_expr_pts(ctx, ptr_child, cur_vars);
        targets = effective_ptr_var_pts(&ptr_st, unk_id);
        if (targets.count == 0) {
            loc_set_add(&targets, unk_id, unk_id);
        }
        return targets;
    }

    if (ent->type == IR_TYPE_MEMBER_EXPR) {
        EntityID base_child = ir_get_first_child(ctx->ir, expr_id);
        const IREntity* bc = ir_get_entity_const(ctx->ir, base_child);
        bool is_union = bc != NULL && type_is_union_or_ptr_to_union(ctx->ir, bc->type_id);
        LocTargetSet base_pts;
        loc_set_clear(&base_pts);

        if (bc != NULL && bc->role == IR_ROLE_DEREF_BASE) {
            PtrFlowState ptr_st = preview_expr_pts(ctx, base_child, cur_vars);
            base_pts = effective_ptr_var_pts(&ptr_st, unk_id);
        } else {
            base_pts = preview_lvalue_targets(ctx, base_child, cur_vars, NULL);
        }

        if (base_pts.count == 0 || base_pts.has_unknown) {
            loc_set_add(&targets, unk_id, unk_id);
        }
        for (size_t i = 0; i < base_pts.count; i++) {
            if (base_pts.ids[i] == unk_id) continue;
            MemoryLocationID floc = dfg_intern_location(
                ctx,
                MEM_LOC_FIELD,
                IR_INVALID_ID,
                base_pts.ids[i],
                ent->name,
                is_union,
                false,
                0
            );
            loc_set_add(&targets, floc, unk_id);
        }
        if (targets.count == 0) {
            loc_set_add(&targets, unk_id, unk_id);
        }
        return targets;
    }

    if (ent->type == IR_TYPE_INDEX_EXPR) {
        EntityID lhs = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
        EntityID rhs = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
        int64_t cidx = 0;
        bool has_cidx = parse_int64_literal(ctx->ir, rhs, &cidx);
        (void)preview_expr_pts(ctx, rhs, cur_vars);

        const IREntity* lhs_ent = ir_get_entity_const(ctx->ir, lhs);
        LocTargetSet base_locs;
        loc_set_clear(&base_locs);
        if (lhs_ent != NULL && type_is_pointer(ctx->ir, lhs_ent->type_id)) {
            PtrFlowState base_st = preview_expr_pts(ctx, lhs, cur_vars);
            base_locs = effective_ptr_var_pts(&base_st, unk_id);
        } else {
            base_locs = preview_lvalue_targets(ctx, lhs, cur_vars, NULL);
        }

        if (base_locs.has_unknown) {
            loc_set_add(&targets, unk_id, unk_id);
        }
        for (size_t i = 0; i < base_locs.count; i++) {
            if (base_locs.ids[i] == unk_id) {
                loc_set_add(&targets, unk_id, unk_id);
                continue;
            }
            MemoryLocationID eloc = dfg_intern_location(
                ctx,
                MEM_LOC_ELEMENT,
                IR_INVALID_ID,
                base_locs.ids[i],
                NULL,
                false,
                has_cidx,
                cidx
            );
            loc_set_add(&targets, eloc, unk_id);
        }
        if (targets.count == 0) {
            loc_set_add(&targets, unk_id, unk_id);
        }
        return targets;
    }

    loc_set_add(&targets, unk_id, unk_id);
    return targets;
}

static PtrFlowState preview_expr_pts(DFGBuilderCtx* ctx, EntityID expr_id, PtrFlowState* cur_vars) {
    PtrFlowState out;
    memset(&out, 0, sizeof(out));
    if (expr_id == IR_INVALID_ID || ctx->oom_error) {
        return out;
    }
    const IREntity* ent = ir_get_entity_const(ctx->ir, expr_id);
    if (ent == NULL) {
        return out;
    }
    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);

    switch (ent->type) {
        case IR_TYPE_REFERENCE_EXPR: {
            EntityID target_id = dfg_resolve_reference(ctx->ir, expr_id);
            int v_idx = find_tracked_var(ctx, target_id);
            if (v_idx >= 0 && !ctx->vars[v_idx].is_memory_tracked) {
                return cur_vars[v_idx];
            }
            return out;
        }

        case IR_TYPE_BINARY_EXPR: {
            EntityID lhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
            EntityID rhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
            PtrFlowState l_st = preview_expr_pts(ctx, lhs_id, cur_vars);
            PtrFlowState r_st = preview_expr_pts(ctx, rhs_id, cur_vars);
            loc_set_merge(&out.pts, &l_st.pts, unk_id);
            loc_set_merge(&out.pts, &r_st.pts, unk_id);
            if (l_st.pts.count > 0 && r_st.pts.count == 0) {
                out.may_be_uninit = l_st.may_be_uninit;
            } else if (r_st.pts.count > 0 && l_st.pts.count == 0) {
                out.may_be_uninit = r_st.may_be_uninit;
            } else if (out.pts.count > 0) {
                out.may_be_uninit = l_st.may_be_uninit || r_st.may_be_uninit;
            }
            return out;
        }

        case IR_TYPE_UNARY_EXPR: {
            EntityID op_child = ir_get_first_child(ctx->ir, expr_id);
            if (ent->name != NULL && strcmp(ent->name, "&") == 0) {
                const IREntity* child_e = ir_get_entity_const(ctx->ir, op_child);
                if (child_e != NULL && child_e->type == IR_TYPE_REFERENCE_EXPR) {
                    EntityID ref_t = dfg_resolve_reference(ctx->ir, op_child);
                    const IREntity* te = ir_get_entity_const(ctx->ir, ref_t);
                    if (te != NULL &&
                        (te->type == IR_TYPE_FUNCTION_DEF || te->type == IR_TYPE_FUNCTION_DECL)) {
                        return out;
                    }
                }
                out.pts = preview_lvalue_targets(ctx, op_child, cur_vars, NULL);
                out.may_be_uninit = false;
                return out;
            }
            if (ent->name != NULL &&
                (strcmp(ent->name, "++") == 0 || strcmp(ent->name, "--") == 0)) {
                int v_idx = -1;
                (void)preview_lvalue_targets(ctx, op_child, cur_vars, &v_idx);
                if (v_idx >= 0) {
                    return cur_vars[v_idx];
                }
                return out;
            }
            (void)preview_expr_pts(ctx, op_child, cur_vars);
            return out;
        }

        case IR_TYPE_CAST_EXPR: {
            EntityID val_child = ir_get_first_child(ctx->ir, expr_id);
            return preview_expr_pts(ctx, val_child, cur_vars);
        }

        case IR_TYPE_CONDITIONAL_EXPR: {
            EntityID c_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_CONDITION);
            EntityID t_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_THEN);
            EntityID e_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_ELSE);
            (void)preview_expr_pts(ctx, c_id, cur_vars);
            PtrFlowState t_st = preview_expr_pts(ctx, t_id, cur_vars);
            PtrFlowState e_st = preview_expr_pts(ctx, e_id, cur_vars);
            loc_set_merge(&out.pts, &t_st.pts, unk_id);
            loc_set_merge(&out.pts, &e_st.pts, unk_id);
            out.may_be_uninit = t_st.may_be_uninit || e_st.may_be_uninit;
            return out;
        }

        case IR_TYPE_INIT_LIST_EXPR: {
            for (EntityID c = ir_get_first_child(ctx->ir, expr_id);
                 c != IR_INVALID_ID;
                 c = ir_get_next_sibling(ctx->ir, c)) {
                (void)preview_expr_pts(ctx, c, cur_vars);
            }
            return out;
        }

        case IR_TYPE_MEMBER_EXPR:
        case IR_TYPE_INDEX_EXPR: {
            (void)preview_lvalue_targets(ctx, expr_id, cur_vars, NULL);
            return out;
        }

        case IR_TYPE_ASSIGNMENT_EXPR: {
            EntityID lhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_LHS);
            EntityID rhs_id = find_child_by_role(ctx->ir, expr_id, IR_ROLE_RHS);
            bool is_compound = ent->name != NULL && strcmp(ent->name, "=") != 0;
            PtrFlowState rhs_st = preview_expr_pts(ctx, rhs_id, cur_vars);
            int v_idx = -1;
            (void)preview_lvalue_targets(ctx, lhs_id, cur_vars, &v_idx);
            if (v_idx >= 0) {
                if (is_compound) {
                    loc_set_merge(&cur_vars[v_idx].pts, &rhs_st.pts, unk_id);
                } else {
                    cur_vars[v_idx] = rhs_st;
                }
                return cur_vars[v_idx];
            }
            return rhs_st;
        }

        case IR_TYPE_CALL_EXPR: {
            EntityID callee_child = find_child_by_role(ctx->ir, expr_id, IR_ROLE_CALLEE);
            bool is_indirect_call = false;
            if (callee_child != IR_INVALID_ID) {
                const IREntity* ce = ir_get_entity_const(ctx->ir, callee_child);
                if (ce != NULL && ce->type == IR_TYPE_REFERENCE_EXPR) {
                    EntityID ct = dfg_resolve_reference(ctx->ir, callee_child);
                    const IREntity* cte = ir_get_entity_const(ctx->ir, ct);
                    if (cte != NULL &&
                        (cte->type == IR_TYPE_VARIABLE ||
                         cte->type == IR_TYPE_PARAMETER ||
                         cte->type == IR_TYPE_GLOBAL_VARIABLE)) {
                        is_indirect_call = true;
                    }
                } else if (ce != NULL) {
                    is_indirect_call = true;
                }
            } else if (ent->name == NULL || ent->name[0] == '\0') {
                is_indirect_call = true;
            }

            if (is_indirect_call && callee_child != IR_INVALID_ID) {
                (void)preview_expr_pts(ctx, callee_child, cur_vars);
            }
            for (EntityID c = ir_get_first_child(ctx->ir, expr_id);
                 c != IR_INVALID_ID;
                 c = ir_get_next_sibling(ctx->ir, c)) {
                const IREntity* ce = ir_get_entity_const(ctx->ir, c);
                if (ce != NULL && ce->role == IR_ROLE_ARG) {
                    (void)preview_expr_pts(ctx, c, cur_vars);
                }
            }

            if (!is_indirect_call && is_heap_alloc_call_name(ent->name)) {
                MemoryLocationID heap_loc = dfg_intern_location(
                    ctx,
                    MEM_LOC_HEAP,
                    expr_id,
                    MEM_LOC_INVALID_ID,
                    NULL,
                    false,
                    false,
                    0
                );
                loc_set_add(&out.pts, heap_loc, unk_id);
            } else if (type_is_pointer(ctx->ir, ent->type_id)) {
                loc_set_add(&out.pts, unk_id, unk_id);
            }
            return out;
        }

        default:
            return out;
    }
}

static void preview_stmt_pts(DFGBuilderCtx* ctx, EntityID stmt_id, PtrFlowState* cur_vars) {
    const IREntity* ent = ir_get_entity_const(ctx->ir, stmt_id);
    if (ent == NULL || ctx->oom_error) {
        return;
    }
    switch (ent->type) {
        case IR_TYPE_CASE_STMT:
        case IR_TYPE_DEFAULT_STMT:
        case IR_TYPE_LABEL_STMT:
        case IR_TYPE_BREAK_STMT:
        case IR_TYPE_CONTINUE_STMT:
        case IR_TYPE_GOTO_STMT:
            return;

        case IR_TYPE_VARIABLE: {
            EntityID init_expr = find_child_by_role(ctx->ir, stmt_id, IR_ROLE_INIT);
            if (init_expr == IR_INVALID_ID) {
                return;
            }
            PtrFlowState init_st = preview_expr_pts(ctx, init_expr, cur_vars);
            int v_idx = find_tracked_var(ctx, stmt_id);
            if (v_idx >= 0 && !ctx->vars[v_idx].is_memory_tracked) {
                cur_vars[v_idx] = init_st;
            }
            return;
        }

        case IR_TYPE_RETURN_STMT: {
            EntityID ret_expr = find_child_by_role(ctx->ir, stmt_id, IR_ROLE_RETURN_VALUE);
            if (ret_expr != IR_INVALID_ID) {
                (void)preview_expr_pts(ctx, ret_expr, cur_vars);
            }
            return;
        }

        default:
            (void)preview_expr_pts(ctx, stmt_id, cur_vars);
            return;
    }
}

static LocTargetSet* compute_pointer_pts_fixpoint(DFGBuilderCtx* ctx) {
    size_t B = ctx->cfg->block_count;
    size_t V = ctx->var_count;
    if (B == 0 || V == 0 || ctx->oom_error) {
        return NULL;
    }

    LocTargetSet* block_in_pts = (LocTargetSet*)calloc(B * V, sizeof(LocTargetSet));
    PtrFlowState* in_state = (PtrFlowState*)calloc(B * V, sizeof(PtrFlowState));
    PtrFlowState* out_state = (PtrFlowState*)calloc(B * V, sizeof(PtrFlowState));
    PtrFlowState* cur_vars = (PtrFlowState*)calloc(V, sizeof(PtrFlowState));
    uint8_t* out_ready = (uint8_t*)calloc(B, sizeof(uint8_t));

    if (!block_in_pts || !in_state || !out_state || !cur_vars || !out_ready) {
        free(block_in_pts);
        free(in_state);
        free(out_state);
        free(cur_vars);
        free(out_ready);
        ctx->oom_error = true;
        return NULL;
    }

    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(ctx);
    size_t entry_idx = (size_t)ctx->cfg->entry_block - 1;
    out_ready[entry_idx] = 1;
    for (size_t v = 0; v < V; v++) {
        out_state[entry_idx * V + v].pts = ctx->vars[v].current_pts;
        out_state[entry_idx * V + v].may_be_uninit = !ctx->vars[v].is_parameter;
    }

    bool changed = true;
    while (changed && !ctx->oom_error) {
        changed = false;
        for (size_t b = 0; b < B; b++) {
            const BasicBlock* bb = &ctx->cfg->blocks[b];
            if (bb->id == ctx->cfg->entry_block || !bb->is_reachable) {
                continue;
            }

            bool any_pred_ready = false;
            memset(cur_vars, 0, V * sizeof(PtrFlowState));
            for (size_t p = 0; p < bb->incoming_count; p++) {
                BasicBlockID pred_id = cfg_block_get_predecessor(ctx->cfg, bb->id, p, NULL);
                const BasicBlock* pred_bb = cfg_get_block(ctx->cfg, pred_id);
                if (pred_bb == NULL || !pred_bb->is_reachable) {
                    continue;
                }
                size_t pb = (size_t)pred_id - 1;
                if (!out_ready[pb]) {
                    continue;
                }
                any_pred_ready = true;
                for (size_t v = 0; v < V; v++) {
                    if (out_state[pb * V + v].may_be_uninit) {
                        cur_vars[v].may_be_uninit = true;
                    }
                    loc_set_merge(&cur_vars[v].pts, &out_state[pb * V + v].pts, unk_id);
                }
            }

            if (!any_pred_ready) {
                continue;
            }

            for (size_t v = 0; v < V; v++) {
                if (in_state[b * V + v].may_be_uninit != cur_vars[v].may_be_uninit ||
                    !loc_set_equals(&in_state[b * V + v].pts, &cur_vars[v].pts)) {
                    in_state[b * V + v] = cur_vars[v];
                    changed = true;
                }
            }

            if (bb->kind == BB_KIND_NORMAL) {
                for (size_t s = 0; s < bb->statement_count && !ctx->oom_error; s++) {
                    preview_stmt_pts(ctx, bb->statements[s], cur_vars);
                }
            }

            if (!out_ready[b]) {
                out_ready[b] = 1;
                changed = true;
            }
            for (size_t v = 0; v < V; v++) {
                if (out_state[b * V + v].may_be_uninit != cur_vars[v].may_be_uninit ||
                    !loc_set_equals(&out_state[b * V + v].pts, &cur_vars[v].pts)) {
                    out_state[b * V + v] = cur_vars[v];
                    changed = true;
                }
            }
        }
    }

    for (size_t b = 0; b < B; b++) {
        for (size_t v = 0; v < V; v++) {
            block_in_pts[b * V + v] = effective_ptr_var_pts(&in_state[b * V + v], unk_id);
        }
    }

    free(in_state);
    free(out_state);
    free(cur_vars);
    free(out_ready);
    return block_in_pts;
}

static void compute_cfg_rpo(
    const CFG* cfg,
    BasicBlockID bb_id,
    uint8_t* visited,
    BasicBlockID* post_order,
    size_t* post_count
) {
    visited[bb_id - 1] = 1;
    const BasicBlock* bb = cfg_get_block(cfg, bb_id);
    if (bb != NULL) {
        for (size_t i = 0; i < bb->outgoing_count; i++) {
            const CFGEdge* e = cfg_get_edge(cfg, bb->outgoing_edges[i]);
            if (e != NULL && e->target != BB_INVALID_ID && !visited[e->target - 1]) {
                compute_cfg_rpo(cfg, e->target, visited, post_order, post_count);
            }
        }
    }
    post_order[(*post_count)++] = bb_id;
}

static int dfg_populate_function(
    DFG* out_dfg,
    DfgID dfg_id,
    const IR* ir,
    EntityID function_id,
    const CFG* external_cfg
) {
    if (out_dfg == NULL || ir == NULL || function_id == IR_INVALID_ID) {
        return -1;
    }

    const IREntity* fn = ir_get_entity_const(ir, function_id);
    if (fn == NULL || fn->type != IR_TYPE_FUNCTION_DEF) {
        return -1;
    }
    if (external_cfg != NULL && external_cfg->function_id != function_id) {
        return -1;
    }

    CFG* owned_cfg = NULL;
    const CFG* cfg = external_cfg;
    if (cfg == NULL) {
        owned_cfg = cfg_build_function(ir, function_id);
        if (owned_cfg == NULL) {
            return -1;
        }
        cfg = owned_cfg;
    }

    memset(out_dfg, 0, sizeof(*out_dfg));
    out_dfg->id = dfg_id;
    out_dfg->function_id = function_id;
    out_dfg->cfg_id = external_cfg != NULL ? external_cfg->id : CFG_INVALID_ID;
    out_dfg->status = DFG_STATUS_UNANALYZED;

    DFGBuilderCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ir = ir;
    ctx.cfg = cfg;
    ctx.dfg = out_dfg;
    ctx.function_id = function_id;

    if (fn->status != IR_STATUS_VALID || cfg->status != CFG_STATUS_COMPLETE) {
        ctx.has_partial_or_error = true;
    }

    /* 1. Pre-scan function to establish function-scope variable tracking mode (§8.2) */
    prescan_function_variables(&ctx, function_id);

    size_t B = cfg->block_count;
    size_t V = ctx.var_count;

    if (!ctx.oom_error && B > 0) {
        ctx.block_mem_events = (int32_t**)calloc(B, sizeof(int32_t*));
        ctx.block_mem_event_counts = (size_t*)calloc(B, sizeof(size_t));
        ctx.block_mem_event_caps = (size_t*)calloc(B, sizeof(size_t));
        if (!ctx.block_mem_events || !ctx.block_mem_event_counts || !ctx.block_mem_event_caps) {
            ctx.oom_error = true;
        }
    }

    if (!ctx.oom_error && B > 0 && V > 0) {
        ctx.block_out_defs = (DFGNodeID*)calloc(B * V, sizeof(DFGNodeID));
        ctx.block_phi_nodes = (DFGNodeID*)calloc(B * V, sizeof(DFGNodeID));
        ctx.active_block_defs = (DFGNodeID*)calloc(V, sizeof(DFGNodeID));
        if (!ctx.block_out_defs || !ctx.block_phi_nodes || !ctx.active_block_defs) {
            ctx.oom_error = true;
        }
    }

    /* 2. Initialize parameter definitions, memory locations, and live-in MEM_ENTRY nodes */
    MemoryLocationID unk_id = dfg_get_or_create_unknown_loc(&ctx);
    if (!ctx.oom_error) {
        DFGNodeID unk_entry = dfg_add_node(
            &ctx,
            DFG_OP_MEM_ENTRY,
            function_id,
            IR_INVALID_ID,
            unk_id,
            cfg->entry_block,
            TYPE_INVALID_ID
        );
        LocTargetSet unk_set;
        loc_set_clear(&unk_set);
        loc_set_add(&unk_set, unk_id, unk_id);
        (void)record_mem_write(&ctx, unk_entry, cfg->entry_block, &unk_set, false, false);
        if (ctx.mem_write_count > 0) {
            ctx.mem_writes[ctx.mem_write_count - 1].is_unknown_entry_seed = true;
        }
    }

    for (size_t i = 0; i < V && !ctx.oom_error; i++) {
        TrackedVar* tv = &ctx.vars[i];
        const IREntity* vent = ir_get_entity_const(ir, tv->entity_id);
        if (vent == NULL) continue;

        if (tv->is_memory_tracked) {
            bool is_glob = vent->type == IR_TYPE_GLOBAL_VARIABLE ||
                           vent->storage_duration == IR_DURATION_STATIC ||
                           vent->storage_duration == IR_DURATION_THREAD ||
                           vent->storage_class == IR_STORAGE_STATIC ||
                           vent->storage_class == IR_STORAGE_EXTERN;
            tv->stack_or_global_loc = dfg_intern_location(
                &ctx,
                is_glob ? MEM_LOC_GLOBAL : MEM_LOC_STACK,
                tv->entity_id,
                MEM_LOC_INVALID_ID,
                NULL,
                false,
                false,
                0
            );

            /* Globals & address-taken parameters have an initial live-in memory state on entry */
            if (is_glob || tv->is_parameter) {
                DFGNodeID me = dfg_add_node(
                    &ctx,
                    DFG_OP_MEM_ENTRY,
                    tv->entity_id,
                    tv->entity_id,
                    tv->stack_or_global_loc,
                    cfg->entry_block,
                    vent->type_id
                );
                LocTargetSet tset;
                loc_set_clear(&tset);
                loc_set_add(&tset, tv->stack_or_global_loc, unk_id);
                (void)record_mem_write(&ctx, me, cfg->entry_block, &tset, false, false);
            }
        } else if (tv->is_parameter) {
            DFGNodeID pdef = dfg_add_node(
                &ctx,
                DFG_OP_PARAM_DEF,
                tv->entity_id,
                tv->entity_id,
                MEM_LOC_INVALID_ID,
                cfg->entry_block,
                vent->type_id
            );

            if (type_is_pointer(ir, vent->type_id)) {
                MemoryLocationID p_pointee = dfg_intern_location(
                    &ctx,
                    MEM_LOC_PARAM_POINTED,
                    tv->entity_id,
                    MEM_LOC_INVALID_ID,
                    NULL,
                    false,
                    false,
                    0
                );
                loc_set_add(&tv->current_pts, p_pointee, unk_id);
                if (pdef != DFG_NODE_INVALID_ID) {
                    ctx.node_pts[pdef - 1] = tv->current_pts;
                }

                DFGNodeID p_mem_entry = dfg_add_node(
                    &ctx,
                    DFG_OP_MEM_ENTRY,
                    tv->entity_id,
                    tv->entity_id,
                    p_pointee,
                    cfg->entry_block,
                    TYPE_INVALID_ID
                );
                (void)record_mem_write(&ctx, p_mem_entry, cfg->entry_block, &tv->current_pts, false, false);
            }

            ctx.block_out_defs[((size_t)cfg->entry_block - 1) * V + i] = pdef;
        }
    }

    /* 3. Propagate per-block pointer points-to sets to a fixed point, then walk blocks in RPO */
    LocTargetSet* block_in_pts = compute_pointer_pts_fixpoint(&ctx);
    uint8_t* visited = B > 0 ? (uint8_t*)calloc(B, sizeof(uint8_t)) : NULL;
    BasicBlockID* post_order = B > 0 ? (BasicBlockID*)calloc(B, sizeof(BasicBlockID)) : NULL;
    if (B > 0 && (!visited || !post_order)) {
        ctx.oom_error = true;
    }

    size_t post_count = 0;
    if (!ctx.oom_error && B > 0) {
        compute_cfg_rpo(cfg, cfg->entry_block, visited, post_order, &post_count);

        /* Visit reachable blocks in RPO */
        for (size_t idx = post_count; idx > 0 && !ctx.oom_error; idx--) {
            BasicBlockID bb_id = post_order[idx - 1];
            const BasicBlock* bb = cfg_get_block(cfg, bb_id);
            if (bb == NULL || bb->kind != BB_KIND_NORMAL) {
                continue;
            }
            if (V > 0) {
                memset(ctx.active_block_defs, 0, V * sizeof(DFGNodeID));
                if (block_in_pts != NULL) {
                    for (size_t v = 0; v < V; v++) {
                        ctx.vars[v].current_pts = block_in_pts[((size_t)bb_id - 1) * V + v];
                    }
                }
            }
            for (size_t s = 0; s < bb->statement_count && !ctx.oom_error; s++) {
                lower_block_statement(&ctx, bb->statements[s], bb_id);
            }
            if (V > 0) {
                memcpy(&ctx.block_out_defs[((size_t)bb_id - 1) * V], ctx.active_block_defs, V * sizeof(DFGNodeID));
            }
        }

        /* Visit any unreachable blocks so dead code statements still preserve local DFG ops */
        for (size_t b = 0; b < B && !ctx.oom_error; b++) {
            if (visited[b]) continue;
            const BasicBlock* bb = &cfg->blocks[b];
            if (bb->kind != BB_KIND_NORMAL) continue;
            if (V > 0) {
                memset(ctx.active_block_defs, 0, V * sizeof(DFGNodeID));
                for (size_t v = 0; v < V; v++) {
                    loc_set_clear(&ctx.vars[v].current_pts);
                }
            }
            for (size_t s = 0; s < bb->statement_count && !ctx.oom_error; s++) {
                lower_block_statement(&ctx, bb->statements[s], bb->id);
            }
            if (V > 0) {
                memcpy(&ctx.block_out_defs[b * V], ctx.active_block_defs, V * sizeof(DFGNodeID));
            }
        }
    }

    free(block_in_pts);
    free(visited);
    free(post_order);

    /* 4. Insert CFG-integrated PHI nodes and wire cross-block direct variable uses */
    int rc = ctx.oom_error ? -1 : 0;
    if (rc == 0) {
        rc = resolve_direct_variable_phis_and_uses(&ctx);
    }

    /* 5. Wire reaching memory writes -> memory reads across the CFG */
    if (rc == 0) {
        rc = wire_memory_dependencies(&ctx);
    }

    /* Cleanup builder scratch buffers */
    free(ctx.vars);
    free(ctx.block_out_defs);
    free(ctx.block_phi_nodes);
    free(ctx.active_block_defs);
    free(ctx.node_pts);
    free(ctx.deferred_uses);
    free(ctx.mem_writes);
    free(ctx.mem_reads);
    if (ctx.block_mem_events != NULL) {
        for (size_t b = 0; b < B; b++) {
            free(ctx.block_mem_events[b]);
        }
        free(ctx.block_mem_events);
    }
    free(ctx.block_mem_event_counts);
    free(ctx.block_mem_event_caps);
    if (owned_cfg != NULL) {
        cfg_destroy(owned_cfg);
    }

    if (rc != 0 || ctx.oom_error) {
        dfg_free_contents(out_dfg);
        return -1;
    }

    out_dfg->status = ctx.has_partial_or_error ? DFG_STATUS_PARTIAL : DFG_STATUS_COMPLETE;
    return 0;
}

/*
 * ============================================================================
 * Public Standalone DFG API & Queries
 * ============================================================================
 */

DFG* dfg_build_function(const IR* ir, EntityID function_id, const CFG* cfg) {
    DFG* dfg = (DFG*)calloc(1, sizeof(DFG));
    if (dfg == NULL) {
        return NULL;
    }

    if (dfg_populate_function(dfg, (DfgID)1, ir, function_id, cfg) != 0) {
        free(dfg);
        return NULL;
    }

    return dfg;
}

void dfg_destroy(DFG* dfg) {
    if (dfg == NULL) {
        return;
    }
    dfg_free_contents(dfg);
    free(dfg);
}

const DFGNode* dfg_get_node(const DFG* dfg, DFGNodeID node_id) {
    if (dfg == NULL || node_id == DFG_NODE_INVALID_ID || (size_t)node_id > dfg->node_count) {
        return NULL;
    }
    return &dfg->nodes[node_id - 1];
}

const DFGArc* dfg_get_arc(const DFG* dfg, DFGArcID arc_id) {
    if (dfg == NULL || arc_id == DFG_ARC_INVALID_ID || (size_t)arc_id > dfg->arc_count) {
        return NULL;
    }
    return &dfg->arcs[arc_id - 1];
}

const MemoryLocation* dfg_get_memory_location(const DFG* dfg, MemoryLocationID loc_id) {
    if (dfg == NULL || loc_id == MEM_LOC_INVALID_ID || (size_t)loc_id > dfg->location_count) {
        return NULL;
    }
    return &dfg->locations[loc_id - 1];
}

size_t dfg_node_count(const DFG* dfg) {
    return dfg != NULL ? dfg->node_count : 0;
}

size_t dfg_arc_count(const DFG* dfg) {
    return dfg != NULL ? dfg->arc_count : 0;
}

size_t dfg_memory_location_count(const DFG* dfg) {
    return dfg != NULL ? dfg->location_count : 0;
}

bool dfg_is_variable_memory_tracked(const DFG* dfg, EntityID variable_id) {
    if (dfg == NULL || variable_id == IR_INVALID_ID) {
        return false;
    }
    for (size_t i = 0; i < dfg->location_count; i++) {
        const MemoryLocation* loc = &dfg->locations[i];
        if ((loc->kind == MEM_LOC_STACK || loc->kind == MEM_LOC_GLOBAL) &&
            loc->base_entity_id == variable_id) {
            return true;
        }
    }
    return false;
}

/*
 * ============================================================================
 * Structural DFG Validation
 * ============================================================================
 */

static bool dfg_adj_contains(const DFGArcID* list, size_t count, DFGArcID target) {
    for (size_t i = 0; i < count; i++) {
        if (list[i] == target) {
            return true;
        }
    }
    return false;
}

static int fail_dfg_validation(
    DFGValidationResult* out,
    DFGValidationCode code,
    DFGNodeID node_id,
    DFGArcID arc_id
) {
    if (out != NULL) {
        out->is_valid = false;
        out->code = code;
        out->offending_node_id = node_id;
        out->offending_arc_id = arc_id;
    }
    return -1;
}

int dfg_validate(
    const DFG* dfg,
    const IR* ir,
    const CFG* cfg,
    DFGValidationResult* out_result
) {
    DFGValidationResult local;
    memset(&local, 0, sizeof(local));
    local.is_valid = true;
    local.code = DFG_VALID_OK;

    if (dfg == NULL) {
        if (out_result != NULL) *out_result = local;
        return fail_dfg_validation(out_result, DFG_VALID_ERR_NULL, DFG_NODE_INVALID_ID, DFG_ARC_INVALID_ID);
    }

    if (dfg->id == DFG_INVALID_ID ||
        dfg->function_id == IR_INVALID_ID ||
        dfg->status == DFG_STATUS_INVALID) {
        if (out_result != NULL) *out_result = local;
        return fail_dfg_validation(out_result, DFG_VALID_ERR_IDENTITY, DFG_NODE_INVALID_ID, DFG_ARC_INVALID_ID);
    }

    if (ir != NULL) {
        const IREntity* fn = ir_get_entity_const(ir, dfg->function_id);
        if (fn == NULL || fn->type != IR_TYPE_FUNCTION_DEF) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_IR_REFERENCE, DFG_NODE_INVALID_ID, DFG_ARC_INVALID_ID);
        }
    }

    for (size_t i = 0; i < dfg->location_count; i++) {
        const MemoryLocation* loc = &dfg->locations[i];
        if (loc->id != (MemoryLocationID)(i + 1) || loc->kind == MEM_LOC_KIND_INVALID) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_MEM_LOCATION, DFG_NODE_INVALID_ID, DFG_ARC_INVALID_ID);
        }
        if (loc->parent_loc_id != MEM_LOC_INVALID_ID && (size_t)loc->parent_loc_id > dfg->location_count) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_MEM_LOCATION, DFG_NODE_INVALID_ID, DFG_ARC_INVALID_ID);
        }
    }

    for (size_t i = 0; i < dfg->node_count; i++) {
        const DFGNode* n = &dfg->nodes[i];
        DFGNodeID expected = (DFGNodeID)(i + 1);
        if (n->id != expected || n->op == DFG_OP_INVALID) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_IDENTITY, expected, DFG_ARC_INVALID_ID);
        }
        if (n->mem_loc_id != MEM_LOC_INVALID_ID && (size_t)n->mem_loc_id > dfg->location_count) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_MEM_LOCATION, n->id, DFG_ARC_INVALID_ID);
        }
        if (ir != NULL && n->ir_entity_id != IR_INVALID_ID &&
            ir_get_entity_const(ir, n->ir_entity_id) == NULL) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_IR_REFERENCE, n->id, DFG_ARC_INVALID_ID);
        }
        if (cfg != NULL && n->block_id != BB_INVALID_ID && cfg_get_block(cfg, n->block_id) == NULL) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_ENDPOINT, n->id, DFG_ARC_INVALID_ID);
        }
    }

    for (size_t i = 0; i < dfg->arc_count; i++) {
        const DFGArc* a = &dfg->arcs[i];
        DFGArcID expected = (DFGArcID)(i + 1);
        if (a->id != expected || a->kind == DFG_EDGE_INVALID || a->certainty == DFG_CERTAINTY_INVALID) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_IDENTITY, DFG_NODE_INVALID_ID, expected);
        }
        if (a->certainty != DFG_CERTAINTY_CONFIRMED) {
            local.unconfirmed_arc_count++;
        }
        if (a->source == DFG_NODE_INVALID_ID || (size_t)a->source > dfg->node_count ||
            a->target == DFG_NODE_INVALID_ID || (size_t)a->target > dfg->node_count) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_ENDPOINT, a->source, a->id);
        }

        const DFGNode* src = &dfg->nodes[a->source - 1];
        const DFGNode* dst = &dfg->nodes[a->target - 1];
        if (!dfg_adj_contains(src->outgoing_arcs, src->outgoing_count, a->id) ||
            !dfg_adj_contains(dst->incoming_arcs, dst->incoming_count, a->id)) {
            if (out_result != NULL) *out_result = local;
            return fail_dfg_validation(out_result, DFG_VALID_ERR_ADJACENCY, dst->id, a->id);
        }

        if (dst->op == DFG_OP_PHI) {
            if (a->cfg_pred_block_id == BB_INVALID_ID || a->cfg_pred_edge_id == CFG_EDGE_INVALID_ID) {
                if (out_result != NULL) *out_result = local;
                return fail_dfg_validation(out_result, DFG_VALID_ERR_PHI_PREDECESSOR, dst->id, a->id);
            }
            if (cfg != NULL && cfg_get_block(cfg, a->cfg_pred_block_id) == NULL) {
                if (out_result != NULL) *out_result = local;
                return fail_dfg_validation(out_result, DFG_VALID_ERR_PHI_PREDECESSOR, dst->id, a->id);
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
 * Multi-Function DFGTable Implementation
 * ============================================================================
 */

static int ensure_dfg_table_capacity(DFGTable* table) {
    if (table->dfg_count < table->dfg_capacity) {
        return 0;
    }
    size_t new_cap = (table->dfg_capacity == 0)
        ? DFG_INITIAL_TABLE_CAPACITY
        : (table->dfg_capacity * 2);
    if (new_cap < table->dfg_capacity || new_cap > SIZE_MAX / sizeof(DFG)) {
        return -1;
    }
    DFG* grown = (DFG*)realloc(table->dfgs, new_cap * sizeof(DFG));
    if (grown == NULL) {
        return -1;
    }
    table->dfgs = grown;
    table->dfg_capacity = new_cap;
    return 0;
}

static int ensure_dfg_func_map_capacity(DFGTable* table, EntityID function_id) {
    if (function_id == IR_INVALID_ID || (uint64_t)function_id > (uint64_t)(SIZE_MAX / sizeof(DfgID))) {
        return -1;
    }
    size_t needed = (size_t)function_id;
    if (needed <= table->func_map_capacity) {
        return 0;
    }
    size_t new_cap = (table->func_map_capacity == 0)
        ? DFG_INITIAL_FUNC_MAP_CAPACITY
        : table->func_map_capacity;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    DfgID* grown = (DfgID*)realloc(table->func_to_dfg, new_cap * sizeof(DfgID));
    if (grown == NULL) {
        return -1;
    }
    memset(
        grown + table->func_map_capacity,
        0,
        (new_cap - table->func_map_capacity) * sizeof(DfgID)
    );
    table->func_to_dfg = grown;
    table->func_map_capacity = new_cap;
    return 0;
}

DFGTable* dfg_table_create(void) {
    return (DFGTable*)calloc(1, sizeof(DFGTable));
}

void dfg_table_destroy(DFGTable* table) {
    if (table == NULL) {
        return;
    }
    for (size_t i = 0; i < table->dfg_count; i++) {
        dfg_free_contents(&table->dfgs[i]);
    }
    free(table->dfgs);
    free(table->func_to_dfg);
    free(table);
}

DfgID dfg_table_build_function(
    DFGTable* table,
    const IR* ir,
    EntityID function_id,
    const CFG* cfg
) {
    if (table == NULL || ir == NULL || function_id == IR_INVALID_ID) {
        return DFG_INVALID_ID;
    }

    if ((size_t)function_id <= table->func_map_capacity) {
        DfgID existing = table->func_to_dfg[(size_t)function_id - 1];
        if (existing != DFG_INVALID_ID) {
            return existing;
        }
    }

    if (table->dfg_count >= (size_t)UINT32_MAX ||
        ensure_dfg_table_capacity(table) != 0 ||
        ensure_dfg_func_map_capacity(table, function_id) != 0) {
        return DFG_INVALID_ID;
    }

    DfgID new_id = (DfgID)(table->dfg_count + 1);
    DFG temp;
    if (dfg_populate_function(&temp, new_id, ir, function_id, cfg) != 0) {
        return DFG_INVALID_ID;
    }

    table->dfgs[table->dfg_count++] = temp;
    table->func_to_dfg[(size_t)function_id - 1] = new_id;
    return new_id;
}

int dfg_table_build_from_ir(
    DFGTable* table,
    const IR* ir,
    const CFGTable* cfg_table
) {
    if (table == NULL || ir == NULL) {
        return -1;
    }

    int built = 0;
    size_t total = ir_entity_count(ir);
    for (EntityID id = 1; id <= (EntityID)total; id++) {
        const IREntity* ent = ir_get_entity_const(ir, id);
        if (ent != NULL && ent->type == IR_TYPE_FUNCTION_DEF) {
            const CFG* fn_cfg = cfg_table != NULL
                ? cfg_table_get_for_function(cfg_table, id)
                : NULL;
            if (dfg_table_build_function(table, ir, id, fn_cfg) == DFG_INVALID_ID) {
                return -1;
            }
            built++;
        }
    }
    return built;
}

const DFG* dfg_table_get(const DFGTable* table, DfgID dfg_id) {
    if (table == NULL || dfg_id == DFG_INVALID_ID || (size_t)dfg_id > table->dfg_count) {
        return NULL;
    }
    return &table->dfgs[dfg_id - 1];
}

const DFG* dfg_table_get_for_function(const DFGTable* table, EntityID function_id) {
    if (table == NULL || function_id == IR_INVALID_ID ||
        (size_t)function_id > table->func_map_capacity) {
        return NULL;
    }
    DfgID id = table->func_to_dfg[(size_t)function_id - 1];
    return dfg_table_get(table, id);
}

size_t dfg_table_count(const DFGTable* table) {
    return table != NULL ? table->dfg_count : 0;
}
