#include "../../include/ir.h"
#include "../../include/ir_reconcile.h"

#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * O(1) Name-Indexed Symbol Bucket Table (Issue #3 Part 2)
 * ============================================================================ */

enum {
    SYM_IDX_FUNC_DEF    = 1u << 0,
    SYM_IDX_FUNC_DECL   = 1u << 1,
    SYM_IDX_GLOBAL_VAR  = 1u << 2,
    SYM_IDX_GLOBAL_DEF  = 1u << 3, /* Non-extern GLOBAL_VARIABLE only */
    SYM_IDX_ENUM_MEMBER = 1u << 4
};

typedef struct {
    const char* name;
    uint64_t hash;
    EntityID* ids;
    size_t count;
    size_t cap;
} NameBucket;

typedef struct {
    NameBucket* buckets;
    size_t cap;
    size_t used;
} NameSymbolIndex;

static uint64_t fnv1a_cstr(const char* s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char* p = (const unsigned char*)s; *p != '\0'; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

static void name_index_destroy(NameSymbolIndex* idx) {
    if (idx == NULL) {
        return;
    }
    if (idx->buckets != NULL) {
        for (size_t i = 0; i < idx->cap; i++) {
            free(idx->buckets[i].ids);
        }
        free(idx->buckets);
    }
    idx->buckets = NULL;
    idx->cap = 0;
    idx->used = 0;
}

static int name_index_grow(NameSymbolIndex* idx, size_t new_cap) {
    NameBucket* nb = (NameBucket*)calloc(new_cap, sizeof(NameBucket));
    if (nb == NULL) {
        return -1;
    }
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < idx->cap; i++) {
        if (idx->buckets[i].name == NULL) {
            continue;
        }
        size_t pos = (size_t)(idx->buckets[i].hash & mask);
        while (nb[pos].name != NULL) {
            pos = (pos + 1) & mask;
        }
        nb[pos] = idx->buckets[i];
    }
    free(idx->buckets);
    idx->buckets = nb;
    idx->cap = new_cap;
    return 0;
}

static int name_index_insert(NameSymbolIndex* idx, const char* name, EntityID id) {
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    if (idx->cap == 0) {
        if (name_index_grow(idx, 256) != 0) {
            return -1;
        }
    } else if ((idx->used + 1) * 10 >= idx->cap * 7) {
        if (name_index_grow(idx, idx->cap * 2) != 0) {
            return -1;
        }
    }

    uint64_t h = fnv1a_cstr(name);
    size_t mask = idx->cap - 1;
    size_t pos = (size_t)(h & mask);
    while (idx->buckets[pos].name != NULL) {
        if (idx->buckets[pos].hash == h && strcmp(idx->buckets[pos].name, name) == 0) {
            break;
        }
        pos = (pos + 1) & mask;
    }

    NameBucket* b = &idx->buckets[pos];
    if (b->name == NULL) {
        b->name = name;
        b->hash = h;
        idx->used++;
    }
    if (b->count == b->cap) {
        size_t ncap = (b->cap == 0) ? 4 : (b->cap * 2);
        EntityID* grown = (EntityID*)realloc(b->ids, ncap * sizeof(EntityID));
        if (grown == NULL) {
            return -1;
        }
        b->ids = grown;
        b->cap = ncap;
    }
    b->ids[b->count++] = id;
    return 0;
}

static const NameBucket* name_index_find(const NameSymbolIndex* idx, const char* name) {
    if (idx == NULL || idx->cap == 0 || name == NULL || name[0] == '\0') {
        return NULL;
    }
    uint64_t h = fnv1a_cstr(name);
    size_t mask = idx->cap - 1;
    size_t pos = (size_t)(h & mask);
    while (idx->buckets[pos].name != NULL) {
        if (idx->buckets[pos].hash == h && strcmp(idx->buckets[pos].name, name) == 0) {
            return &idx->buckets[pos];
        }
        pos = (pos + 1) & mask;
    }
    return NULL;
}

static bool entity_matches_index_mask(const IREntity* e, unsigned mask) {
    if (e == NULL || e->name == NULL || e->name[0] == '\0') {
        return false;
    }
    switch (e->type) {
        case IR_TYPE_FUNCTION_DEF:
            return (mask & SYM_IDX_FUNC_DEF) != 0;
        case IR_TYPE_FUNCTION_DECL:
            return (mask & SYM_IDX_FUNC_DECL) != 0;
        case IR_TYPE_GLOBAL_VARIABLE:
            if ((mask & SYM_IDX_GLOBAL_VAR) != 0) return true;
            if ((mask & SYM_IDX_GLOBAL_DEF) != 0 && e->storage_class != IR_STORAGE_EXTERN) return true;
            return false;
        case IR_TYPE_ENUM_MEMBER:
            return (mask & SYM_IDX_ENUM_MEMBER) != 0;
        default:
            return false;
    }
}

static int name_index_build(NameSymbolIndex* idx, const IR* ir, unsigned mask) {
    idx->buckets = NULL;
    idx->cap = 0;
    idx->used = 0;

    size_t count = ir_entity_count(ir);
    for (EntityID id = 1; id <= (EntityID)count; id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (entity_matches_index_mask(e, mask)) {
            if (name_index_insert(idx, e->name, id) != 0) {
                name_index_destroy(idx);
                return -1;
            }
        }
    }
    return 0;
}

/*
 * Cross-repository visibility map derived from resolved syntactic #include edges.
 * A repository `src_repo` may resolve external symbols in `dst_repo` (Tier 4)
 * only when at least one resolved #include from `src_repo` targets `dst_repo`.
 */
typedef struct {
    RepoID src_repo;
    RepoID dst_repo;
} RepoDepPair;

typedef struct {
    RepoDepPair* pairs;
    size_t count;
    size_t cap;
} RepoVisibilityMap;

static void repo_visibility_destroy(RepoVisibilityMap* map) {
    if (map == NULL) {
        return;
    }
    free(map->pairs);
    map->pairs = NULL;
    map->count = 0;
    map->cap = 0;
}

static bool repo_visibility_contains(
    const RepoVisibilityMap* map,
    RepoID src_repo,
    RepoID dst_repo
) {
    if (map == NULL || src_repo == IR_INVALID_REPO_ID || dst_repo == IR_INVALID_REPO_ID) {
        return false;
    }
    for (size_t i = 0; i < map->count; i++) {
        if (map->pairs[i].src_repo == src_repo && map->pairs[i].dst_repo == dst_repo) {
            return true;
        }
    }
    return false;
}

static int repo_visibility_add(RepoVisibilityMap* map, RepoID src_repo, RepoID dst_repo) {
    if (map == NULL || src_repo == IR_INVALID_REPO_ID || dst_repo == IR_INVALID_REPO_ID ||
        src_repo == dst_repo) {
        return 0;
    }
    if (repo_visibility_contains(map, src_repo, dst_repo)) {
        return 0;
    }
    if (map->count == map->cap) {
        size_t ncap = (map->cap == 0) ? 8 : (map->cap * 2);
        RepoDepPair* grown = (RepoDepPair*)realloc(map->pairs, ncap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        map->pairs = grown;
        map->cap = ncap;
    }
    map->pairs[map->count++] = (RepoDepPair){
        .src_repo = src_repo,
        .dst_repo = dst_repo
    };
    return 0;
}

static int repo_visibility_build(RepoVisibilityMap* map, const IR* ir) {
    map->pairs = NULL;
    map->count = 0;
    map->cap = 0;
    if (ir == NULL) {
        return 0;
    }
    const FileIncludeTable* inc_table = ir_get_include_table_const(ir);
    if (inc_table == NULL) {
        return 0;
    }
    size_t inc_count = file_include_table_count(inc_table);
    for (size_t i = 1; i <= inc_count; i++) {
        const FileIncludeEntry* entry = file_include_table_get(inc_table, (IncludeID)i);
        if (entry == NULL || entry->resolution != IR_INCLUDE_RES_RESOLVED ||
            entry->source_file_id == IR_INVALID_FILE_ID ||
            entry->target_file_id == IR_INVALID_FILE_ID) {
            continue;
        }
        RepoID sr = ir_get_file_repo_id(ir, entry->source_file_id);
        RepoID dr = ir_get_file_repo_id(ir, entry->target_file_id);
        if (sr != IR_INVALID_REPO_ID && dr != IR_INVALID_REPO_ID && sr != dr) {
            if (repo_visibility_add(map, sr, dr) != 0) {
                repo_visibility_destroy(map);
                return -1;
            }
        }
    }
    return 0;
}

/*
 * Classify repository relationship between `src` and `dst`:
 *   1 = same repository (or unregistered legacy FileIDs)  [Tier 3]
 *   2 = explicitly visible cross-repository dependency    [Tier 4]
 *   0 = unrelated repositories (not visible)
 */
static int classify_repo_visibility(
    const IR* ir,
    const RepoVisibilityMap* vis,
    const IREntity* src,
    const IREntity* dst
) {
    if (ir == NULL || src == NULL || dst == NULL) {
        return 0;
    }
    RepoID sr = ir_get_file_repo_id(ir, src->source_range.file_id);
    RepoID dr = ir_get_file_repo_id(ir, dst->source_range.file_id);
    if (sr == IR_INVALID_REPO_ID || dr == IR_INVALID_REPO_ID) {
        return 1; /* Legacy manually constructed IR entities without registered files */
    }
    if (sr == dr) {
        return 1;
    }
    return repo_visibility_contains(vis, sr, dr) ? 2 : 0;
}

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
     * Pass 1: Mark self-definitions, clear stale declaration links, and build O(1) definition index.
     */
    NameSymbolIndex def_index = {0};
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
            if ((e->type == IR_TYPE_FUNCTION_DEF || e->type == IR_TYPE_GLOBAL_VARIABLE) &&
                e->name != NULL && e->name[0] != '\0') {
                if (name_index_insert(&def_index, e->name, e->id) != 0) {
                    name_index_destroy(&def_index);
                    return -1;
                }
            }
        } else if (is_reconcilable_declaration(e)) {
            e->definition_id = IR_INVALID_ID;
            e->resolution_state = RES_UNCHECKED;
        }
    }

    /*
     * Pass 2: Reconcile declarations to definitions respecting linkage, TU boundaries,
     * repository boundaries (Tier 3 same-repo before Tier 4 include-visible cross-repo),
     * and canonical C types.
     */
    RepoVisibilityMap repo_vis = {0};
    if (repo_visibility_build(&repo_vis, ir) != 0) {
        name_index_destroy(&def_index);
        return -1;
    }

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

        EntityID same_repo_def = IR_INVALID_ID;
        size_t same_repo_matches = 0;
        EntityID cross_repo_def = IR_INVALID_ID;
        size_t cross_repo_matches = 0;

        const NameBucket* bucket = name_index_find(&def_index, decl->name);
        if (bucket != NULL) {
            for (size_t bi = 0; bi < bucket->count; bi++) {
                const IREntity* candidate = ir_get_entity_const(ir, bucket->ids[bi]);
                if (!is_matching_definition_kind(decl, candidate)) {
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

                int repo_tier = same_tu ? 1 : classify_repo_visibility(ir, &repo_vis, decl, candidate);
                if (repo_tier == 1) {
                    if (same_repo_def != candidate->id) {
                        same_repo_def = candidate->id;
                        same_repo_matches++;
                    }
                } else if (repo_tier == 2) {
                    if (cross_repo_def != candidate->id) {
                        cross_repo_def = candidate->id;
                        cross_repo_matches++;
                    }
                }
            }
        }

        /* Tier 3 (same-repo) takes precedence over Tier 4 (include-visible cross-repo) */
        if (same_repo_matches == 1 && same_repo_def != IR_INVALID_ID) {
            decl->definition_id = same_repo_def;
            decl->resolution_state = RES_INTERNAL;
            reconciled_count++;
        } else if (same_repo_matches > 1) {
            decl->definition_id = IR_INVALID_ID;
            decl->resolution_state = RES_AMBIGUOUS;
        } else if (cross_repo_matches == 1 && cross_repo_def != IR_INVALID_ID) {
            decl->definition_id = cross_repo_def;
            decl->resolution_state = RES_INTERNAL;
            reconciled_count++;
        } else if (cross_repo_matches > 1) {
            decl->definition_id = IR_INVALID_ID;
            decl->resolution_state = RES_AMBIGUOUS;
        } else {
            decl->definition_id = IR_INVALID_ID;
            decl->resolution_state = RES_EXTERNAL;
        }
    }

    repo_visibility_destroy(&repo_vis);
    name_index_destroy(&def_index);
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
    const RepoVisibilityMap* repo_vis,
    const NameSymbolIndex* fn_index,
    const IREntity* caller_fn,
    const IREntity* call_ent,
    ResolutionState* out_state
) {
    if (out_state != NULL) {
        *out_state = RES_EXTERNAL;
    }
    const NameBucket* bucket = name_index_find(fn_index, call_ent->name);
    if (bucket == NULL) {
        return IR_INVALID_ID;
    }

    /*
     * Tier 1: Same-TU / same-file definition (binds `static` internal functions
     * and same-TU definitions directly to the caller's translation unit).
     */
    EntityID same_tu_def = IR_INVALID_ID;
    size_t same_tu_def_matches = 0;
    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* cand = ir_get_entity_const(ir, bucket->ids[bi]);
        if (cand == NULL || cand->type != IR_TYPE_FUNCTION_DEF) {
            continue;
        }
        if (entities_share_tu(tu_table, caller_fn, cand)) {
            same_tu_def = cand->id;
            same_tu_def_matches++;
        }
    }
    if (same_tu_def_matches == 1) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return same_tu_def;
    }
    if (same_tu_def_matches > 1) {
        if (out_state != NULL) *out_state = RES_AMBIGUOUS;
        return IR_INVALID_ID;
    }

    /*
     * Tier 2: Same-TU / same-file function prototype.
     * If the caller's TU explicitly declares this symbol (including `static` forward
     * declarations or prototypes rejected during reconciliation due to incompatible
     * signatures), that declaration governs visibility in this TU and must not fall
     * through to Tier 3/4 matching.
     */
    bool saw_same_tu_decl = false;
    bool saw_ambiguous_decl = false;
    EntityID same_tu_resolved = IR_INVALID_ID;
    size_t same_tu_resolved_matches = 0;
    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* cand = ir_get_entity_const(ir, bucket->ids[bi]);
        if (cand == NULL || cand->type != IR_TYPE_FUNCTION_DECL) {
            continue;
        }
        if (entities_share_tu(tu_table, caller_fn, cand)) {
            saw_same_tu_decl = true;
            if (cand->resolution_state == RES_AMBIGUOUS) {
                saw_ambiguous_decl = true;
            }
            EntityID resolved = resolve_definition(ir, cand);
            if (resolved != IR_INVALID_ID && same_tu_resolved != resolved) {
                same_tu_resolved = resolved;
                same_tu_resolved_matches++;
            }
        }
    }
    if (saw_same_tu_decl) {
        if (same_tu_resolved_matches == 1) {
            if (out_state != NULL) *out_state = RES_INTERNAL;
            return same_tu_resolved;
        }
        if (out_state != NULL) {
            *out_state = (same_tu_resolved_matches > 1 || saw_ambiguous_decl)
                ? RES_AMBIGUOUS
                : RES_EXTERNAL;
        }
        return IR_INVALID_ID;
    }

    /*
     * Tier 3 (same-repo) & Tier 4 (include-visible cross-repo):
     * Unique external function definition; never binds to another TU's `static`
     * function, never guesses frontend-extracted `IR_LINKAGE_UNKNOWN` across TUs,
     * and never crosses unrelated repository boundaries.
     */
    EntityID same_repo_def = IR_INVALID_ID;
    size_t same_repo_matches = 0;
    EntityID cross_repo_def = IR_INVALID_ID;
    size_t cross_repo_matches = 0;
    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* cand = ir_get_entity_const(ir, bucket->ids[bi]);
        if (cand == NULL || cand->type != IR_TYPE_FUNCTION_DEF) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_INTERNAL ||
            cand->linkage == IR_LINKAGE_NONE ||
            cand->linkage == IR_LINKAGE_INVALID) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_UNKNOWN && cand->provenance != IR_PROV_UNKNOWN) {
            continue;
        }

        int repo_tier = classify_repo_visibility(ir, repo_vis, caller_fn, cand);
        if (repo_tier == 1) {
            if (same_repo_def != cand->id) {
                same_repo_def = cand->id;
                same_repo_matches++;
            }
        } else if (repo_tier == 2) {
            if (cross_repo_def != cand->id) {
                cross_repo_def = cand->id;
                cross_repo_matches++;
            }
        }
    }

    if (same_repo_matches == 1) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return same_repo_def;
    }
    if (same_repo_matches > 1) {
        if (out_state != NULL) *out_state = RES_AMBIGUOUS;
        return IR_INVALID_ID;
    }
    if (cross_repo_matches == 1) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return cross_repo_def;
    }
    if (cross_repo_matches > 1) {
        if (out_state != NULL) *out_state = RES_AMBIGUOUS;
        return IR_INVALID_ID;
    }
    return IR_INVALID_ID;
}

int ir_resolve_calls(IR* ir, const TUTable* tu_table) {
    if (ir == NULL) {
        return -1;
    }

    NameSymbolIndex fn_index = {0};
    if (name_index_build(&fn_index, ir, SYM_IDX_FUNC_DEF | SYM_IDX_FUNC_DECL) != 0) {
        return -1;
    }

    RepoVisibilityMap repo_vis = {0};
    if (repo_visibility_build(&repo_vis, ir) != 0) {
        name_index_destroy(&fn_index);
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

        ResolutionState call_state = RES_EXTERNAL;
        EntityID callee_def_id = resolve_callee_definition(
            ir, tu_table, &repo_vis, &fn_index, caller_fn, call_ent, &call_state
        );
        call_ent->resolution_state = call_state;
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
                repo_visibility_destroy(&repo_vis);
                name_index_destroy(&fn_index);
                return -1;
            }
            edges_added++;
        }
    }

    repo_visibility_destroy(&repo_vis);
    name_index_destroy(&fn_index);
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
    const RepoVisibilityMap* repo_vis,
    const NameSymbolIndex* sym_index,
    const IREntity* ref_ent,
    ResolutionState* out_state
) {
    if (out_state != NULL) {
        *out_state = RES_EXTERNAL;
    }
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
                if (out_state != NULL) *out_state = RES_INTERNAL;
                return resolved != IR_INVALID_ID ? resolved : best_local;
            }

            EntityID enum_mem = find_enum_member_in_scope(ir, cur_id, ref_ent->name);
            if (enum_mem != IR_INVALID_ID) {
                if (out_state != NULL) *out_state = RES_INTERNAL;
                return enum_mem;
            }
        }

        cur_id = scope->parent_id;
        guard++;
    }

    const NameBucket* bucket = name_index_find(sym_index, ref_ent->name);
    if (bucket == NULL) {
        return IR_INVALID_ID;
    }

    const IREntity* anchor = tu_owner != NULL ? tu_owner : ref_ent;

    /* Tier 1 & 2: File-scope / same-TU definitions & declarations */
    EntityID same_tu_decl = IR_INVALID_ID;
    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* cand = ir_get_entity_const(ir, bucket->ids[bi]);
        if (cand == NULL) {
            continue;
        }

        if (cand->type == IR_TYPE_ENUM_MEMBER &&
            entities_share_tu(tu_table, anchor, cand)) {
            if (out_state != NULL) *out_state = RES_INTERNAL;
            return cand->id;
        }

        if ((cand->type == IR_TYPE_GLOBAL_VARIABLE ||
             cand->type == IR_TYPE_FUNCTION_DEF ||
             cand->type == IR_TYPE_FUNCTION_DECL) &&
            entities_share_tu(tu_table, anchor, cand)) {
            EntityID resolved = resolve_definition(ir, cand);
            if (resolved != IR_INVALID_ID) {
                if (out_state != NULL) *out_state = RES_INTERNAL;
                return resolved;
            }
            if (cand->type == IR_TYPE_GLOBAL_VARIABLE || cand->type == IR_TYPE_FUNCTION_DEF) {
                if (out_state != NULL) *out_state = RES_INTERNAL;
                return cand->id;
            }
            same_tu_decl = cand->id;
        }
    }
    if (same_tu_decl != IR_INVALID_ID) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return same_tu_decl;
    }

    /*
     * Tier 3 (same-repo) & Tier 4 (include-visible cross-repo):
     * Unique external global/function definition; respects static linkage, rejects
     * frontend-extracted IR_LINKAGE_UNKNOWN across TUs, and enforces RepoID boundaries.
     */
    EntityID same_repo_def = IR_INVALID_ID;
    size_t same_repo_matches = 0;
    EntityID cross_repo_def = IR_INVALID_ID;
    size_t cross_repo_matches = 0;
    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* cand = ir_get_entity_const(ir, bucket->ids[bi]);
        if (cand == NULL ||
            (cand->type != IR_TYPE_GLOBAL_VARIABLE && cand->type != IR_TYPE_FUNCTION_DEF)) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_INTERNAL ||
            cand->linkage == IR_LINKAGE_NONE ||
            cand->linkage == IR_LINKAGE_INVALID) {
            continue;
        }
        if (cand->linkage == IR_LINKAGE_UNKNOWN && cand->provenance != IR_PROV_UNKNOWN) {
            continue;
        }
        EntityID target = resolve_definition(ir, cand);
        if (target == IR_INVALID_ID) {
            target = cand->id;
        }

        int repo_tier = classify_repo_visibility(ir, repo_vis, anchor, cand);
        if (repo_tier == 1) {
            if (same_repo_def != target) {
                same_repo_def = target;
                same_repo_matches++;
            }
        } else if (repo_tier == 2) {
            if (cross_repo_def != target) {
                cross_repo_def = target;
                cross_repo_matches++;
            }
        }
    }
    if (same_repo_matches == 1) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return same_repo_def;
    }
    if (same_repo_matches > 1) {
        if (out_state != NULL) *out_state = RES_AMBIGUOUS;
        return IR_INVALID_ID;
    }
    if (cross_repo_matches == 1) {
        if (out_state != NULL) *out_state = RES_INTERNAL;
        return cross_repo_def;
    }
    if (cross_repo_matches > 1) {
        if (out_state != NULL) *out_state = RES_AMBIGUOUS;
        return IR_INVALID_ID;
    }

    return IR_INVALID_ID;
}

int ir_resolve_references(IR* ir, const TUTable* tu_table) {
    if (ir == NULL) {
        return -1;
    }

    NameSymbolIndex sym_index = {0};
    if (name_index_build(
            &sym_index,
            ir,
            SYM_IDX_FUNC_DEF | SYM_IDX_FUNC_DECL | SYM_IDX_GLOBAL_VAR | SYM_IDX_ENUM_MEMBER
        ) != 0) {
        return -1;
    }

    RepoVisibilityMap repo_vis = {0};
    if (repo_visibility_build(&repo_vis, ir) != 0) {
        name_index_destroy(&sym_index);
        return -1;
    }

    size_t count = ir_entity_count(ir);
    int resolved_count = 0;

    for (EntityID id = 1; id <= (EntityID)count; id++) {
        IREntity* ent = ir_get_entity(ir, id);
        if (ent == NULL || ent->type != IR_TYPE_REFERENCE_EXPR) {
            continue;
        }
        ResolutionState ref_state = RES_EXTERNAL;
        EntityID target_id = resolve_reference_in_ir(ir, tu_table, &repo_vis, &sym_index, ent, &ref_state);
        if (target_id != IR_INVALID_ID) {
            ent->definition_id = target_id;
            ent->resolution_state = RES_INTERNAL;
            resolved_count++;
        } else {
            ent->definition_id = IR_INVALID_ID;
            ent->resolution_state = ref_state;
        }
    }

    repo_visibility_destroy(&repo_vis);
    name_index_destroy(&sym_index);
    return resolved_count;
}
