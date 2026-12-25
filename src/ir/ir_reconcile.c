#include "../../include/ir.h"
#include "../../include/ir_reconcile.h"

#include <string.h>

IRReconcileConfig ir_reconcile_default_config(void) {
    IRReconcileConfig cfg = {
        .strict_linkage = true,
        .enforce_type_match = true
    };
    return cfg;
}

/*
 * Determine whether two entities participate in at least one common Translation Unit.
 * Falls back to physical FileID comparison when TUTable is unavailable or neither entity
 * is tracked in TUTable.
 */
static bool entities_share_tu(
    const TUTable* tu_table,
    const IREntity* a,
    const IREntity* b
) {
    if (a == NULL || b == NULL) {
        return false;
    }

    if (tu_table != NULL) {
        size_t count_a = 0;
        size_t count_b = 0;
        const TranslationUnitID* tus_a = tu_table_get_entity_units(tu_table, a->id, &count_a);
        const TranslationUnitID* tus_b = tu_table_get_entity_units(tu_table, b->id, &count_b);

        if (count_a > 0 && count_b > 0 && tus_a != NULL && tus_b != NULL) {
            for (size_t i = 0; i < count_a; i++) {
                if (tus_a[i] == TU_INVALID_ID) {
                    continue;
                }
                for (size_t j = 0; j < count_b; j++) {
                    if (tus_a[i] == tus_b[j]) {
                        return true;
                    }
                }
            }
            return false;
        }

        /* If only one entity is registered in a TU, they cannot share a known TU unless in the same file */
        if (count_a > 0 || count_b > 0) {
            return a->source_range.file_id != IR_INVALID_FILE_ID &&
                   a->source_range.file_id == b->source_range.file_id;
        }
    }

    return a->source_range.file_id != IR_INVALID_FILE_ID &&
           a->source_range.file_id == b->source_range.file_id;
}

/*
 * Canonical & structural C type compatibility check across files/translation units.
 * Handles typedef unwrapping, incomplete-vs-complete external array bounds (`int[]` vs `int[N]`),
 * and cross-file record tags (`struct Foo` declared in separate files).
 */
static bool types_canonically_compatible(const IR* ir, TypeID type_a, TypeID type_b) {
    if (type_a == TYPE_INVALID_ID || type_b == TYPE_INVALID_ID) {
        return true; /* Incomplete type extraction does not force a false mismatch */
    }

    const TypeTable* types = ir_get_type_table_const(ir);
    if (types == NULL) {
        return true;
    }

    TypeID canon_a = type_table_get_canonical(types, type_a);
    TypeID canon_b = type_table_get_canonical(types, type_b);
    if (canon_a == canon_b) {
        return true;
    }

    const TypeNode* node_a = type_table_get(types, canon_a);
    const TypeNode* node_b = type_table_get(types, canon_b);
    if (node_a == NULL || node_b == NULL || node_a->kind != node_b->kind) {
        return false;
    }

    switch (node_a->kind) {
        case TYPE_BUILTIN:
            return node_a->as.builtin == node_b->as.builtin;

        case TYPE_POINTER:
        case TYPE_CONST:
            return types_canonically_compatible(ir, node_a->as.inner_type, node_b->as.inner_type);

        case TYPE_ARRAY:
            if (node_a->as.array.size != -1 &&
                node_b->as.array.size != -1 &&
                node_a->as.array.size != node_b->as.array.size) {
                return false;
            }
            return types_canonically_compatible(ir, node_a->as.array.elem, node_b->as.array.elem);

        case TYPE_RECORD: {
            if (node_a->as.symbol_id == node_b->as.symbol_id) {
                return true;
            }
            const IREntity* rec_a = ir_get_entity_const(ir, (EntityID)node_a->as.symbol_id);
            const IREntity* rec_b = ir_get_entity_const(ir, (EntityID)node_b->as.symbol_id);
            if (rec_a == NULL || rec_b == NULL || rec_a->type != rec_b->type) {
                return false;
            }
            return rec_a->name != NULL &&
                   rec_b->name != NULL &&
                   strcmp(rec_a->name, rec_b->name) == 0;
        }

        case TYPE_TYPEDEF:
            return types_canonically_compatible(
                ir,
                node_a->as.typedef_info.aliased_type,
                node_b->as.typedef_info.aliased_type
            );

        case TYPE_FUNCTION:
            if (node_a->as.function_info.param_count != node_b->as.function_info.param_count) {
                return false;
            }
            if (!types_canonically_compatible(
                    ir,
                    node_a->as.function_info.return_type,
                    node_b->as.function_info.return_type
                )) {
                return false;
            }
            for (uint32_t i = 0; i < node_a->as.function_info.param_count; i++) {
                if (!types_canonically_compatible(
                        ir,
                        node_a->as.function_info.params[i],
                        node_b->as.function_info.params[i]
                    )) {
                    return false;
                }
            }
            return true;
    }

    return false;
}

static bool is_reconcilable_declaration(const IREntity* e) {
    if (e == NULL || e->name == NULL || e->name[0] == '\0') {
        return false;
    }
    if (e->type == IR_TYPE_FUNCTION_DECL) {
        return true;
    }
    if (e->type == IR_TYPE_GLOBAL_VARIABLE && e->storage_class == IR_STORAGE_EXTERN) {
        return true;
    }
    return false;
}

static bool is_matching_definition_kind(const IREntity* decl, const IREntity* candidate) {
    if (decl == NULL || candidate == NULL) {
        return false;
    }
    if (decl->type == IR_TYPE_FUNCTION_DECL) {
        return candidate->type == IR_TYPE_FUNCTION_DEF;
    }
    if (decl->type == IR_TYPE_GLOBAL_VARIABLE && decl->storage_class == IR_STORAGE_EXTERN) {
        return candidate->type == IR_TYPE_GLOBAL_VARIABLE &&
               candidate->storage_class != IR_STORAGE_EXTERN;
    }
    return false;
}

int ir_reconcile_symbols_ex(
    IR* ir,
    const TUTable* tu_table,
    const IRReconcileConfig* config
) {
    if (ir == NULL) {
        return -1;
    }

    IRReconcileConfig effective_cfg = {
        .strict_linkage = false,
        .enforce_type_match = true
    };
    if (config != NULL) {
        effective_cfg = *config;
    }

    size_t count = ir_entity_count(ir);
    int reconciled_count = 0;

    /*
     * Pass 1: Mark self-definitions and clear stale declaration links.
     */
    for (size_t i = 1; i <= count; i++) {
        IREntity* e = ir_get_entity(ir, (EntityID)i);
        if (e == NULL) {
            continue;
        }

        if (e->type == IR_TYPE_FUNCTION_DEF ||
            e->type == IR_TYPE_STRUCT_DEF ||
            e->type == IR_TYPE_UNION_DEF ||
            e->type == IR_TYPE_ENUM_DEF ||
            (e->type == IR_TYPE_GLOBAL_VARIABLE && e->storage_class != IR_STORAGE_EXTERN)) {
            e->definition_id = e->id;
            e->resolution_state = RES_INTERNAL;
        } else if (is_reconcilable_declaration(e)) {
            e->definition_id = IR_INVALID_ID;
            e->resolution_state = RES_UNCHECKED;
        }
    }

    /*
     * Pass 2: Reconcile declarations to definitions respecting linkage, TU boundaries, and types.
     */
    for (size_t i = 1; i <= count; i++) {
        IREntity* decl = ir_get_entity(ir, (EntityID)i);
        if (!is_reconcilable_declaration(decl)) {
            continue;
        }

        if (decl->linkage == IR_LINKAGE_NONE || decl->linkage == IR_LINKAGE_INVALID) {
            continue;
        }
        if (decl->linkage == IR_LINKAGE_UNKNOWN && effective_cfg.strict_linkage) {
            continue;
        }

        EntityID matched_def_id = IR_INVALID_ID;
        size_t match_count = 0;

        for (size_t j = 1; j <= count; j++) {
            const IREntity* candidate = ir_get_entity_const(ir, (EntityID)j);
            if (!is_matching_definition_kind(decl, candidate) ||
                candidate->name == NULL ||
                strcmp(candidate->name, decl->name) != 0) {
                continue;
            }

            if (candidate->linkage == IR_LINKAGE_NONE || candidate->linkage == IR_LINKAGE_INVALID) {
                continue;
            }
            if (candidate->linkage == IR_LINKAGE_UNKNOWN && effective_cfg.strict_linkage) {
                continue;
            }

            bool same_tu = entities_share_tu(tu_table, decl, candidate);

            if (decl->linkage == IR_LINKAGE_INTERNAL) {
                /* Internal (`static`) declarations bind strictly to internal definitions in the same TU */
                if (candidate->linkage != IR_LINKAGE_INTERNAL || !same_tu) {
                    continue;
                }
            } else if (decl->linkage == IR_LINKAGE_EXTERNAL) {
                /* External declarations never bind to internal (`static`) definitions */
                if (candidate->linkage == IR_LINKAGE_INTERNAL) {
                    continue;
                }
            } else {
                /* Legacy unenriched IR_LINKAGE_UNKNOWN mode: never cross-bind to another file's static def */
                if (candidate->linkage == IR_LINKAGE_INTERNAL && !same_tu) {
                    continue;
                }
            }

            if (effective_cfg.enforce_type_match &&
                !types_canonically_compatible(ir, decl->type_id, candidate->type_id)) {
                continue;
            }

            if (matched_def_id != candidate->id) {
                matched_def_id = candidate->id;
                match_count++;
            }
        }

        /* Only bind when there is a single unambiguous definition */
        if (match_count == 1 && matched_def_id != IR_INVALID_ID) {
            decl->definition_id = matched_def_id;
            decl->resolution_state = RES_INTERNAL;
            reconciled_count++;
        } else {
            decl->resolution_state = RES_EXTERNAL;
        }
    }

    return reconciled_count;
}

int ir_reconcile_symbols(IR* ir) {
    return ir_reconcile_symbols_ex(ir, NULL, NULL);
}

/*
 * ============================================================================
 * Post-Reconciliation Call-Site Resolution
 * ============================================================================
 */

static EntityID find_enclosing_function_def(const IR* ir, const IREntity* call_ent) {
    if (ir == NULL || call_ent == NULL) {
        return IR_INVALID_ID;
    }

    size_t max_steps = ir_entity_count(ir);
    EntityID curr_id = call_ent->parent_id;
    size_t steps = 0;

    while (curr_id != IR_INVALID_ID && steps <= max_steps) {
        const IREntity* curr = ir_get_entity_const(ir, curr_id);
        if (curr == NULL) {
            return IR_INVALID_ID;
        }
        if (curr->type == IR_TYPE_FUNCTION_DEF) {
            return curr->id;
        }
        curr_id = curr->parent_id;
        steps++;
    }

    return IR_INVALID_ID;
}

/*
 * Check whether `callee_name` is shadowed by a parameter or local variable
 * along the lexical scope chain between `call_ent` and `caller_fn_id` (e.g. a
 * function-pointer parameter `cb(x)`).
 */
static bool is_callee_shadowed_by_local(
    const IR* ir,
    const IREntity* call_ent,
    EntityID caller_fn_id
) {
    size_t max_steps = ir_entity_count(ir);
    EntityID scope_id = call_ent->parent_id;
    size_t steps = 0;

    while (scope_id != IR_INVALID_ID && steps <= max_steps) {
        const IREntity* scope = ir_get_entity_const(ir, scope_id);
        if (scope == NULL) {
            break;
        }

        EntityID child_id = ir_get_first_child(ir, scope_id);
        while (child_id != IR_INVALID_ID) {
            const IREntity* child = ir_get_entity_const(ir, child_id);
            if (child == NULL) {
                break;
            }
            if ((child->type == IR_TYPE_PARAMETER ||
                 (child->type == IR_TYPE_VARIABLE && child->storage_class != IR_STORAGE_EXTERN)) &&
                child->name != NULL &&
                strcmp(child->name, call_ent->name) == 0 &&
                child->source_range.start_byte <= call_ent->source_range.start_byte) {
                return true;
            }
            child_id = child->next_sibling;
        }

        if (scope_id == caller_fn_id) {
            break;
        }
        scope_id = scope->parent_id;
        steps++;
    }

    return false;
}

static bool has_matching_call_edge(
    const IREntity* caller,
    EntityID target_id,
    SourceRange range
) {
    if (caller == NULL) {
        return false;
    }

    for (size_t i = 0; i < caller->relations.count; i++) {
        const IREdge* e = &caller->relations.data[i];
        if (e->kind == IR_EDGE_CALL &&
            e->target_id == target_id &&
            e->source_range.file_id == range.file_id &&
            e->source_range.start_byte == range.start_byte &&
            e->source_range.end_byte == range.end_byte) {
            return true;
        }
    }
    return false;
}

static EdgeID next_available_edge_id(const IR* ir) {
    EdgeID max_id = 0;
    size_t count = ir_entity_count(ir);
    for (EntityID id = 1; id <= count; id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e == NULL) {
            continue;
        }
        for (size_t j = 0; j < e->relations.count; j++) {
            if (e->relations.data[j].id > max_id) {
                max_id = e->relations.data[j].id;
            }
        }
    }
    return max_id + 1;
}

static EntityID resolve_callee_definition(
    const IR* ir,
    const TUTable* tu_table,
    const IREntity* caller_fn,
    const IREntity* call_ent
) {
    size_t count = ir_entity_count(ir);

    /*
     * Priority 1: Same-TU / same-file definition (binds `static` internal functions
     * and same-TU definitions directly to the caller's translation unit).
     */
    EntityID same_tu_def = IR_INVALID_ID;
    size_t same_tu_def_matches = 0;
    for (EntityID id = 1; id <= count; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL ||
            cand->type != IR_TYPE_FUNCTION_DEF ||
            cand->name == NULL ||
            strcmp(cand->name, call_ent->name) != 0) {
            continue;
        }
        if (entities_share_tu(tu_table, caller_fn, cand)) {
            same_tu_def = cand->id;
            same_tu_def_matches++;
        }
    }
    if (same_tu_def_matches == 1) {
        return same_tu_def;
    }
    if (same_tu_def_matches > 1) {
        return IR_INVALID_ID;
    }

    /*
     * Priority 2: Same-TU / same-file function prototype.
     * If the caller's TU explicitly declares this symbol (including `static` forward
     * declarations or prototypes rejected during reconciliation due to incompatible
     * signatures), that declaration governs visibility in this TU and must not fall
     * through to global Priority-3 matching.
     */
    bool saw_same_tu_decl = false;
    EntityID same_tu_resolved = IR_INVALID_ID;
    size_t same_tu_resolved_matches = 0;
    for (EntityID id = 1; id <= count; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL ||
            cand->type != IR_TYPE_FUNCTION_DECL ||
            cand->name == NULL ||
            strcmp(cand->name, call_ent->name) != 0) {
            continue;
        }
        if (entities_share_tu(tu_table, caller_fn, cand)) {
            saw_same_tu_decl = true;
            EntityID resolved = resolve_definition(ir, cand);
            if (resolved != IR_INVALID_ID && same_tu_resolved != resolved) {
                same_tu_resolved = resolved;
                same_tu_resolved_matches++;
            }
        }
    }
    if (saw_same_tu_decl) {
        return same_tu_resolved_matches == 1 ? same_tu_resolved : IR_INVALID_ID;
    }

    /*
     * Priority 3: Unique cross-file external function definition (via reconciled
     * header declarations or unique external definition; never binds to another
     * translation unit's `static` / IR_LINKAGE_INTERNAL function).
     */
    EntityID ext_def = IR_INVALID_ID;
    size_t ext_def_matches = 0;
    for (EntityID id = 1; id <= count; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL ||
            cand->type != IR_TYPE_FUNCTION_DEF ||
            cand->name == NULL ||
            strcmp(cand->name, call_ent->name) != 0) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_INTERNAL ||
            cand->linkage == IR_LINKAGE_NONE ||
            cand->linkage == IR_LINKAGE_INVALID) {
            continue;
        }

        if (ext_def != cand->id) {
            ext_def = cand->id;
            ext_def_matches++;
        }
    }

    return ext_def_matches == 1 ? ext_def : IR_INVALID_ID;
}

int ir_resolve_calls(IR* ir, const TUTable* tu_table) {
    if (ir == NULL) {
        return -1;
    }

    EdgeID next_edge_id = next_available_edge_id(ir);
    size_t count = ir_entity_count(ir);
    int edges_added = 0;

    for (EntityID id = 1; id <= count; id++) {
        IREntity* call_ent = ir_get_entity(ir, id);
        if (call_ent == NULL || call_ent->type != IR_TYPE_CALL_EXPR) {
            continue;
        }

        call_ent->definition_id = IR_INVALID_ID;
        call_ent->resolution_state = RES_EXTERNAL;

        /* Indirect calls (NULL callee name) remain unresolved without inventing definitions */
        if (call_ent->name == NULL || call_ent->name[0] == '\0') {
            continue;
        }

        EntityID caller_fn_id = find_enclosing_function_def(ir, call_ent);
        const IREntity* caller_fn = ir_get_entity_const(ir, caller_fn_id);
        if (caller_fn == NULL) {
            continue;
        }

        if (is_callee_shadowed_by_local(ir, call_ent, caller_fn_id)) {
            continue;
        }

        EntityID callee_def_id = resolve_callee_definition(ir, tu_table, caller_fn, call_ent);
        if (callee_def_id == IR_INVALID_ID) {
            continue;
        }

        call_ent->definition_id = callee_def_id;
        call_ent->resolution_state = RES_INTERNAL;

        if (!has_matching_call_edge(caller_fn, callee_def_id, call_ent->source_range)) {
            IREdge edge = {
                .id = next_edge_id++,
                .source_id = caller_fn_id,
                .target_id = callee_def_id,
                .kind = IR_EDGE_CALL,
                .source_range = call_ent->source_range
            };
            if (ir_add_edge(ir, &edge) != 0) {
                return -1;
            }
            edges_added++;
        }
    }

    return edges_added;
}

static bool is_lexical_scope_container(IRType type) {
    switch (type) {
        case IR_TYPE_COMPOUND_STMT:
        case IR_TYPE_FOR_STMT:
        case IR_TYPE_FUNCTION_DEF:
        case IR_TYPE_TRANSLATION_UNIT:
            return true;
        default:
            return false;
    }
}

static EntityID find_enum_member_in_scope(const IR* ir, EntityID scope_id, const char* name) {
    EntityID child = ir_get_first_child(ir, scope_id);
    while (child != IR_INVALID_ID) {
        const IREntity* ent = ir_get_entity_const(ir, child);
        if (ent != NULL && ent->type == IR_TYPE_ENUM_DEF) {
            EntityID mem = ir_get_first_child(ir, child);
            while (mem != IR_INVALID_ID) {
                const IREntity* m_ent = ir_get_entity_const(ir, mem);
                if (m_ent != NULL &&
                    m_ent->type == IR_TYPE_ENUM_MEMBER &&
                    m_ent->name != NULL &&
                    strcmp(m_ent->name, name) == 0) {
                    return mem;
                }
                mem = ir_get_next_sibling(ir, mem);
            }
        }
        child = ir_get_next_sibling(ir, child);
    }
    return IR_INVALID_ID;
}

static EntityID resolve_reference_in_ir(
    const IR* ir,
    const TUTable* tu_table,
    const IREntity* ref_ent
) {
    if (ir == NULL || ref_ent == NULL || ref_ent->name == NULL || ref_ent->name[0] == '\0') {
        return IR_INVALID_ID;
    }

    uint64_t ref_byte = ref_ent->source_range.start_byte;
    EntityID cur_id = ref_ent->parent_id;
    const IREntity* tu_owner = NULL;
    size_t guard = 0;
    size_t total = ir_entity_count(ir);

    /* 1. Climb enclosing lexical scopes (innermost block -> function -> translation unit) */
    while (cur_id != IR_INVALID_ID && guard <= total) {
        const IREntity* scope = ir_get_entity_const(ir, cur_id);
        if (scope == NULL) {
            break;
        }

        if (scope->type == IR_TYPE_TRANSLATION_UNIT) {
            tu_owner = scope;
            break;
        }

        if (is_lexical_scope_container(scope->type)) {
            EntityID best_local = IR_INVALID_ID;
            uint64_t best_byte = 0;

            EntityID child = ir_get_first_child(ir, cur_id);
            while (child != IR_INVALID_ID) {
                const IREntity* cand = ir_get_entity_const(ir, child);
                if (cand != NULL &&
                    cand->name != NULL &&
                    strcmp(cand->name, ref_ent->name) == 0 &&
                    (cand->type == IR_TYPE_VARIABLE ||
                     cand->type == IR_TYPE_PARAMETER ||
                     cand->type == IR_TYPE_FUNCTION_DECL) &&
                    cand->source_range.start_byte <= ref_byte) {
                    if (best_local == IR_INVALID_ID || cand->source_range.start_byte >= best_byte) {
                        best_local = cand->id;
                        best_byte = cand->source_range.start_byte;
                    }
                }
                child = ir_get_next_sibling(ir, child);
            }

            if (best_local != IR_INVALID_ID) {
                const IREntity* local_ent = ir_get_entity_const(ir, best_local);
                EntityID resolved = resolve_definition(ir, local_ent);
                return resolved != IR_INVALID_ID ? resolved : best_local;
            }

            EntityID enum_mem = find_enum_member_in_scope(ir, cur_id, ref_ent->name);
            if (enum_mem != IR_INVALID_ID) {
                return enum_mem;
            }
        }

        cur_id = scope->parent_id;
        guard++;
    }

    const IREntity* anchor = tu_owner != NULL ? tu_owner : ref_ent;

    /* 2. File-scope / same-TU definitions & declarations */
    EntityID same_tu_decl = IR_INVALID_ID;
    for (EntityID id = 1; id <= (EntityID)total; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL) {
            continue;
        }

        if (cand->type == IR_TYPE_ENUM_MEMBER &&
            cand->name != NULL &&
            strcmp(cand->name, ref_ent->name) == 0 &&
            entities_share_tu(tu_table, anchor, cand)) {
            return cand->id;
        }

        if ((cand->type == IR_TYPE_GLOBAL_VARIABLE ||
             cand->type == IR_TYPE_FUNCTION_DEF ||
             cand->type == IR_TYPE_FUNCTION_DECL) &&
            cand->name != NULL &&
            strcmp(cand->name, ref_ent->name) == 0 &&
            entities_share_tu(tu_table, anchor, cand)) {
            EntityID resolved = resolve_definition(ir, cand);
            if (resolved != IR_INVALID_ID) {
                return resolved;
            }
            if (cand->type == IR_TYPE_GLOBAL_VARIABLE || cand->type == IR_TYPE_FUNCTION_DEF) {
                return cand->id;
            }
            same_tu_decl = cand->id;
        }
    }
    if (same_tu_decl != IR_INVALID_ID) {
        return same_tu_decl;
    }

    /* 3. Cross-file unique external global/function definition (respecting static linkage) */
    EntityID ext_def = IR_INVALID_ID;
    size_t ext_matches = 0;
    for (EntityID id = 1; id <= (EntityID)total; id++) {
        const IREntity* cand = ir_get_entity_const(ir, id);
        if (cand == NULL ||
            (cand->type != IR_TYPE_GLOBAL_VARIABLE && cand->type != IR_TYPE_FUNCTION_DEF) ||
            cand->name == NULL ||
            strcmp(cand->name, ref_ent->name) != 0) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_INTERNAL ||
            cand->linkage == IR_LINKAGE_NONE ||
            cand->linkage == IR_LINKAGE_INVALID) {
            continue;
        }
        EntityID target = resolve_definition(ir, cand);
        if (target == IR_INVALID_ID) {
            target = cand->id;
        }
        if (ext_def != target) {
            ext_def = target;
            ext_matches++;
        }
    }
    if (ext_matches == 1) {
        return ext_def;
    }

    return same_tu_decl;
}

int ir_resolve_references(IR* ir, const TUTable* tu_table) {
    if (ir == NULL) {
        return -1;
    }

    size_t count = ir_entity_count(ir);
    int resolved_count = 0;

    for (EntityID id = 1; id <= (EntityID)count; id++) {
        IREntity* ent = ir_get_entity(ir, id);
        if (ent == NULL || ent->type != IR_TYPE_REFERENCE_EXPR) {
            continue;
        }
        EntityID target_id = resolve_reference_in_ir(ir, tu_table, ent);
        if (target_id != IR_INVALID_ID) {
            ent->definition_id = target_id;
            ent->resolution_state = RES_INTERNAL;
            resolved_count++;
        } else {
            ent->definition_id = IR_INVALID_ID;
            ent->resolution_state = RES_EXTERNAL;
        }
    }

    return resolved_count;
}
