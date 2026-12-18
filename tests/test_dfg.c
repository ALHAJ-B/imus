#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ir.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"

static SourceRange make_byte_range(FileID fid, uint64_t byte_pos) {
    SourceRange r = {
        .file_id = fid,
        .start_byte = byte_pos,
        .end_byte = byte_pos + 4,
        .start_line = (uint32_t)(byte_pos / 10 + 1),
        .start_col = 1,
        .end_line = (uint32_t)(byte_pos / 10 + 1),
        .end_col = 5
    };
    return r;
}

static EntityID add_ir_node(
    IR* ir,
    IRType type,
    const char* name,
    EntityID parent_id,
    IRChildRole role,
    TypeID type_id,
    FileID fid,
    uint64_t byte_pos
) {
    EntityID id = ir_add_entity(
        ir,
        type,
        name,
        parent_id,
        make_byte_range(fid, byte_pos),
        IR_PROV_CLANG,
        IR_STATUS_VALID
    );
    assert(id != IR_INVALID_ID);
    assert(ir_set_entity_role(ir, id, role) == 0);
    if (type_id != TYPE_INVALID_ID) {
        assert(ir_set_entity_type_id(ir, id, type_id) == 0);
    }
    return id;
}

static DFGNodeID find_dfg_node_by_ir(const DFG* dfg, DFGOperation op, EntityID ir_id) {
    for (size_t i = 0; i < dfg->node_count; i++) {
        if (dfg->nodes[i].op == op && dfg->nodes[i].ir_entity_id == ir_id) {
            return dfg->nodes[i].id;
        }
    }
    return DFG_NODE_INVALID_ID;
}

static const DFGArc* find_incoming_operand_arc(
    const DFG* dfg,
    DFGNodeID target_id,
    uint32_t operand_index
) {
    const DFGNode* n = dfg_get_node(dfg, target_id);
    if (n == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < n->incoming_count; i++) {
        const DFGArc* a = dfg_get_arc(dfg, n->incoming_arcs[i]);
        if (a != NULL && a->kind == DFG_EDGE_DATA_FLOW &&
            a->has_operand_index && a->operand_index == operand_index) {
            return a;
        }
    }
    return NULL;
}

static size_t count_incoming_mem_arcs_from(
    const DFG* dfg,
    DFGNodeID reader_id,
    DFGNodeID writer_id,
    DFGCertainty* out_certainty,
    DFGAliasKind* out_alias
) {
    const DFGNode* n = dfg_get_node(dfg, reader_id);
    if (n == NULL) {
        return 0;
    }
    size_t matches = 0;
    for (size_t i = 0; i < n->incoming_count; i++) {
        const DFGArc* a = dfg_get_arc(dfg, n->incoming_arcs[i]);
        if (a != NULL && a->kind == DFG_EDGE_MEMORY_DEP && a->source == writer_id) {
            matches++;
            if (out_certainty != NULL) *out_certainty = a->certainty;
            if (out_alias != NULL) *out_alias = a->alias_kind;
        }
    }
    return matches;
}

static void test_sentinels_and_invalid_inputs(void) {
    printf("Testing DFG 0=INVALID sentinels and invalid input rejection...\n");

    assert(DFG_INVALID_ID == 0);
    assert(DFG_NODE_INVALID_ID == 0);
    assert(DFG_ARC_INVALID_ID == 0);
    assert(MEM_LOC_INVALID_ID == 0);
    assert(DFG_STATUS_INVALID == 0);
    assert(DFG_OP_INVALID == 0);
    assert(DFG_EDGE_INVALID == 0);
    assert(DFG_CERTAINTY_INVALID == 0);
    assert(MEM_LOC_KIND_INVALID == 0);
    assert(DFG_ALIAS_INVALID == 0);

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "inv.c");
    EntityID tu = add_ir_node(ir, IR_TYPE_TRANSLATION_UNIT, "inv.c", IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 0);
    EntityID decl = add_ir_node(ir, IR_TYPE_FUNCTION_DECL, "proto", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 10);
    EntityID fn1 = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "fn1", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 20);
    EntityID fn2 = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "fn2", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 30);

    CFG* cfg2 = cfg_build_function(ir, fn2);
    assert(cfg2 != NULL);

    assert(dfg_build_function(NULL, fn1, NULL) == NULL);
    assert(dfg_build_function(ir, IR_INVALID_ID, NULL) == NULL);
    assert(dfg_build_function(ir, decl, NULL) == NULL);
    assert(dfg_build_function(ir, fn1, cfg2) == NULL); /* Mismatched CFG function_id */

    cfg_destroy(cfg2);
    ir_destroy(ir);
}

static void test_definitions_decomposition_and_operand_positions(void) {
    printf("Testing initialization vs assignment, expression decomposition, 0-based operands, uninit & sizeof...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "expr.c");
    TypeID t_int = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID tu = add_ir_node(ir, IR_TYPE_TRANSLATION_UNIT, "expr.c", IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 0);
    EntityID fn = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "compute", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 10);

    /* 1. `int x = 10;` -> DFG_OP_INIT (def 1) */
    EntityID var_x = add_ir_node(ir, IR_TYPE_VARIABLE, "x", fn, IR_ROLE_NONE, t_int, fid, 20);
    EntityID lit_10 = add_ir_node(ir, IR_TYPE_LITERAL, "10", var_x, IR_ROLE_INIT, t_int, fid, 22);

    /* 2. `int y = (x + 5) * 2;` -> decomposed into `+` -> `*` -> INIT(y) */
    EntityID var_y = add_ir_node(ir, IR_TYPE_VARIABLE, "y", fn, IR_ROLE_NONE, t_int, fid, 30);
    EntityID mul_e = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "*", var_y, IR_ROLE_INIT, t_int, fid, 32);
    EntityID add_e = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "+", mul_e, IR_ROLE_LHS, t_int, fid, 33);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", add_e, IR_ROLE_LHS, t_int, fid, 34);
    EntityID lit_5 = add_ir_node(ir, IR_TYPE_LITERAL, "5", add_e, IR_ROLE_RHS, t_int, fid, 35);
    EntityID lit_2 = add_ir_node(ir, IR_TYPE_LITERAL, "2", mul_e, IR_ROLE_RHS, t_int, fid, 36);

    /* 3. `x = 30;` -> DFG_OP_ASSIGN (def 2, distinct from def 1) */
    EntityID assign_x = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", fn, IR_ROLE_NONE, t_int, fid, 40);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", assign_x, IR_ROLE_LHS, t_int, fid, 41);
    EntityID lit_30 = add_ir_node(ir, IR_TYPE_LITERAL, "30", assign_x, IR_ROLE_RHS, t_int, fid, 42);

    /* 4. `int z = x * x;` -> two separate arcs from def 2 at operand_index 0 and 1 */
    EntityID var_z = add_ir_node(ir, IR_TYPE_VARIABLE, "z", fn, IR_ROLE_NONE, t_int, fid, 50);
    EntityID sq_e = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "*", var_z, IR_ROLE_INIT, t_int, fid, 52);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", sq_e, IR_ROLE_LHS, t_int, fid, 53);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", sq_e, IR_ROLE_RHS, t_int, fid, 54);

    /* 5. `int uninit; int u = uninit + sizeof(x);` */
    EntityID var_uninit = add_ir_node(ir, IR_TYPE_VARIABLE, "uninit", fn, IR_ROLE_NONE, t_int, fid, 60);
    EntityID var_u = add_ir_node(ir, IR_TYPE_VARIABLE, "u", fn, IR_ROLE_NONE, t_int, fid, 70);
    EntityID u_add = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "+", var_u, IR_ROLE_INIT, t_int, fid, 72);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "uninit", u_add, IR_ROLE_LHS, t_int, fid, 73);
    EntityID sz_e = add_ir_node(ir, IR_TYPE_SIZEOF_EXPR, "sizeof", u_add, IR_ROLE_RHS, t_int, fid, 74);

    CFG* cfg = cfg_build_function(ir, fn);
    DFG* dfg = dfg_build_function(ir, fn, cfg);
    assert(dfg != NULL);
    assert(dfg_validate(dfg, ir, cfg, NULL) == 0);
    assert(dfg_is_variable_memory_tracked(dfg, var_x) == false);

    DFGNodeID n_init_x = find_dfg_node_by_ir(dfg, DFG_OP_INIT, var_x);
    DFGNodeID n_assign_x = find_dfg_node_by_ir(dfg, DFG_OP_ASSIGN, assign_x);
    assert(n_init_x != DFG_NODE_INVALID_ID && n_assign_x != DFG_NODE_INVALID_ID);
    assert(n_init_x != n_assign_x);
    assert(dfg_get_node(dfg, n_init_x)->variable_id == var_x);
    assert(dfg_get_node(dfg, n_assign_x)->variable_id == var_x);
    assert(find_incoming_operand_arc(dfg, n_init_x, 0)->source == find_dfg_node_by_ir(dfg, DFG_OP_LITERAL, lit_10));
    assert(find_incoming_operand_arc(dfg, n_assign_x, 0)->source == find_dfg_node_by_ir(dfg, DFG_OP_LITERAL, lit_30));

    /* Verify decomposed `(x + 5) * 2` uses def 1 of `x` */
    DFGNodeID n_add = find_dfg_node_by_ir(dfg, DFG_OP_BINARY, add_e);
    DFGNodeID n_mul = find_dfg_node_by_ir(dfg, DFG_OP_BINARY, mul_e);
    DFGNodeID n_init_y = find_dfg_node_by_ir(dfg, DFG_OP_INIT, var_y);
    assert(find_incoming_operand_arc(dfg, n_add, 0)->source == n_init_x);
    assert(find_incoming_operand_arc(dfg, n_add, 1)->source == find_dfg_node_by_ir(dfg, DFG_OP_LITERAL, lit_5));
    assert(find_incoming_operand_arc(dfg, n_mul, 0)->source == n_add);
    assert(find_incoming_operand_arc(dfg, n_mul, 1)->source == find_dfg_node_by_ir(dfg, DFG_OP_LITERAL, lit_2));
    assert(find_incoming_operand_arc(dfg, n_init_y, 0)->source == n_mul);

    /* Verify `x * x` preserves two distinct incoming arcs from def 2 at operand_index 0 and 1 */
    DFGNodeID n_sq = find_dfg_node_by_ir(dfg, DFG_OP_BINARY, sq_e);
    const DFGArc* sq_op0 = find_incoming_operand_arc(dfg, n_sq, 0);
    const DFGArc* sq_op1 = find_incoming_operand_arc(dfg, n_sq, 1);
    assert(sq_op0 != NULL && sq_op1 != NULL && sq_op0->id != sq_op1->id);
    assert(sq_op0->source == n_assign_x && sq_op1->source == n_assign_x);

    /* Verify uninitialized `int uninit;` has no DFG_OP_INIT node, and reading it binds to UNINIT_DEF */
    assert(find_dfg_node_by_ir(dfg, DFG_OP_INIT, var_uninit) == DFG_NODE_INVALID_ID);
    DFGNodeID n_u_add = find_dfg_node_by_ir(dfg, DFG_OP_BINARY, u_add);
    DFGNodeID n_uninit_def = find_incoming_operand_arc(dfg, n_u_add, 0)->source;
    assert(dfg_get_node(dfg, n_uninit_def)->op == DFG_OP_UNINIT_DEF);
    assert(dfg_get_node(dfg, n_uninit_def)->variable_id == var_uninit);

    DFGNodeID n_sz = find_dfg_node_by_ir(dfg, DFG_OP_SIZEOF, sz_e);
    assert(n_sz != DFG_NODE_INVALID_ID && dfg_get_node(dfg, n_sz)->incoming_count == 0);
    assert(find_incoming_operand_arc(dfg, n_u_add, 1)->source == n_sz);

    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_phi_nodes_and_cfg_predecessor_binding(void) {
    printf("Testing independent PHI nodes, CFG predecessor association, and zero trivial PHIs...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "phi.c");
    TypeID t_int = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID tu = add_ir_node(ir, IR_TYPE_TRANSLATION_UNIT, "phi.c", IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 0);
    EntityID fn = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "branch_merge", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 10);
    EntityID param_c = add_ir_node(ir, IR_TYPE_PARAMETER, "cond", fn, IR_ROLE_NONE, t_int, fid, 12);

    /* `int k = 7; int x;` */
    EntityID var_k = add_ir_node(ir, IR_TYPE_VARIABLE, "k", fn, IR_ROLE_NONE, t_int, fid, 20);
    add_ir_node(ir, IR_TYPE_LITERAL, "7", var_k, IR_ROLE_INIT, t_int, fid, 22);
    EntityID var_x = add_ir_node(ir, IR_TYPE_VARIABLE, "x", fn, IR_ROLE_NONE, t_int, fid, 30);

    /* `if (cond) { x = 10; } else { x = 20; }` */
    EntityID if_id = add_ir_node(ir, IR_TYPE_IF_STMT, NULL, fn, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 40);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "cond", if_id, IR_ROLE_CONDITION, t_int, fid, 42);
    EntityID a1 = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", if_id, IR_ROLE_THEN, t_int, fid, 50);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", a1, IR_ROLE_LHS, t_int, fid, 51);
    add_ir_node(ir, IR_TYPE_LITERAL, "10", a1, IR_ROLE_RHS, t_int, fid, 52);
    EntityID a2 = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", if_id, IR_ROLE_ELSE, t_int, fid, 60);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", a2, IR_ROLE_LHS, t_int, fid, 61);
    add_ir_node(ir, IR_TYPE_LITERAL, "20", a2, IR_ROLE_RHS, t_int, fid, 62);

    /* `return x + k;` */
    EntityID ret = add_ir_node(ir, IR_TYPE_RETURN_STMT, NULL, fn, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 70);
    EntityID sum = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "+", ret, IR_ROLE_RETURN_VALUE, t_int, fid, 72);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "x", sum, IR_ROLE_LHS, t_int, fid, 73);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "k", sum, IR_ROLE_RHS, t_int, fid, 74);

    CFG* cfg = cfg_build_function(ir, fn);
    DFG* dfg = dfg_build_function(ir, fn, cfg);
    assert(dfg != NULL && dfg_validate(dfg, ir, cfg, NULL) == 0);

    /* Count PHI nodes: ONLY `x` gets a PHI; `k` and `cond` must NOT get trivial PHIs */
    size_t phi_count = 0;
    DFGNodeID x_phi = DFG_NODE_INVALID_ID;
    for (size_t i = 0; i < dfg->node_count; i++) {
        if (dfg->nodes[i].op == DFG_OP_PHI) {
            phi_count++;
            x_phi = dfg->nodes[i].id;
            assert(dfg->nodes[i].variable_id == var_x);
            assert(dfg->nodes[i].variable_id != param_c);
        }
    }
    assert(phi_count == 1 && x_phi != DFG_NODE_INVALID_ID);

    DFGNodeID n_a1 = find_dfg_node_by_ir(dfg, DFG_OP_ASSIGN, a1);
    DFGNodeID n_a2 = find_dfg_node_by_ir(dfg, DFG_OP_ASSIGN, a2);
    BasicBlockID bb_then = cfg_find_block_for_entity(cfg, ir, a1);
    BasicBlockID bb_else = cfg_find_block_for_entity(cfg, ir, a2);

    const DFGNode* phi_node = dfg_get_node(dfg, x_phi);
    assert(phi_node->incoming_count == 2);
    const DFGArc* p_arc0 = dfg_get_arc(dfg, phi_node->incoming_arcs[0]);
    const DFGArc* p_arc1 = dfg_get_arc(dfg, phi_node->incoming_arcs[1]);
    assert(p_arc0->cfg_pred_block_id != BB_INVALID_ID && p_arc1->cfg_pred_block_id != BB_INVALID_ID);
    assert(p_arc0->cfg_pred_block_id != p_arc1->cfg_pred_block_id);
    if (p_arc0->cfg_pred_block_id == bb_then) {
        assert(p_arc0->source == n_a1 && p_arc1->source == n_a2 && p_arc1->cfg_pred_block_id == bb_else);
    } else {
        assert(p_arc0->source == n_a2 && p_arc1->source == n_a1 && p_arc0->cfg_pred_block_id == bb_else);
    }

    DFGNodeID n_sum = find_dfg_node_by_ir(dfg, DFG_OP_BINARY, sum);
    assert(find_incoming_operand_arc(dfg, n_sum, 0)->source == x_phi);
    assert(find_incoming_operand_arc(dfg, n_sum, 1)->source == find_dfg_node_by_ir(dfg, DFG_OP_INIT, var_k));

    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_memory_aliasing_and_call_boundaries(void) {
    printf("Testing address-taken promotion, must/may aliasing, func-as-value, and call memory effects...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "mem.c");
    TypeTable* tt = ir_get_type_table(ir);
    TypeID t_int = type_table_intern_builtin(tt, BUILTIN_INT);
    TypeID t_int_ptr = type_table_intern_pointer(tt, t_int);

    EntityID tu = add_ir_node(ir, IR_TYPE_TRANSLATION_UNIT, "mem.c", IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 0);
    EntityID upd_fn = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "update_two", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 10);

    /*
     * A. Conservative parameter may-alias (§9.3):
     * void update_two(int *p, int *q) { *p = 10; *q = 20; int x = *p; }
     */
    add_ir_node(ir, IR_TYPE_PARAMETER, "p", upd_fn, IR_ROLE_NONE, t_int_ptr, fid, 12);
    add_ir_node(ir, IR_TYPE_PARAMETER, "q", upd_fn, IR_ROLE_NONE, t_int_ptr, fid, 14);

    EntityID w_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", upd_fn, IR_ROLE_NONE, t_int, fid, 20);
    EntityID deref_p1 = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", w_p, IR_ROLE_LHS, t_int, fid, 21);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", deref_p1, IR_ROLE_OPERAND, t_int_ptr, fid, 22);
    add_ir_node(ir, IR_TYPE_LITERAL, "10", w_p, IR_ROLE_RHS, t_int, fid, 23);

    EntityID w_q = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", upd_fn, IR_ROLE_NONE, t_int, fid, 30);
    EntityID deref_q = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", w_q, IR_ROLE_LHS, t_int, fid, 31);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "q", deref_q, IR_ROLE_OPERAND, t_int_ptr, fid, 32);
    add_ir_node(ir, IR_TYPE_LITERAL, "20", w_q, IR_ROLE_RHS, t_int, fid, 33);

    EntityID var_x = add_ir_node(ir, IR_TYPE_VARIABLE, "x", upd_fn, IR_ROLE_NONE, t_int, fid, 40);
    EntityID deref_p2 = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", var_x, IR_ROLE_INIT, t_int, fid, 42);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", deref_p2, IR_ROLE_OPERAND, t_int_ptr, fid, 43);

    DFG* upd_dfg = dfg_build_function(ir, upd_fn, NULL);
    assert(upd_dfg != NULL && dfg_validate(upd_dfg, ir, NULL, NULL) == 0);

    DFGNodeID n_wp = find_dfg_node_by_ir(upd_dfg, DFG_OP_STORE, w_p);
    DFGNodeID n_wq = find_dfg_node_by_ir(upd_dfg, DFG_OP_STORE, w_q);
    DFGNodeID n_rp = find_dfg_node_by_ir(upd_dfg, DFG_OP_LOAD, deref_p2);
    assert(n_wp != DFG_NODE_INVALID_ID && n_wq != DFG_NODE_INVALID_ID && n_rp != DFG_NODE_INVALID_ID);

    /* Neither write kills the other; LOAD(*p) conservatively depends on BOTH writes */
    DFGCertainty cert_wp = DFG_CERTAINTY_INVALID, cert_wq = DFG_CERTAINTY_INVALID;
    DFGAliasKind al_wp = DFG_ALIAS_INVALID, al_wq = DFG_ALIAS_INVALID;
    assert(count_incoming_mem_arcs_from(upd_dfg, n_rp, n_wp, &cert_wp, &al_wp) == 1);
    assert(count_incoming_mem_arcs_from(upd_dfg, n_rp, n_wq, &cert_wq, &al_wq) == 1);
    assert(cert_wp == DFG_CERTAINTY_POSSIBLE && al_wp == DFG_ALIAS_MUST);
    assert(cert_wq == DFG_CERTAINTY_POSSIBLE && al_wq == DFG_ALIAS_MAY);
    dfg_destroy(upd_dfg);

    /*
     * B. Address-taken stack variable + must-alias kill + func-as-value + call memory effect:
     * void helper(int *t) {}
     * int caller(void) {
     *     int a = 10; int *p = &a; int *q = p;
     *     *p = 20;           // MUST-kills `a = 10`
     *     int y = *q;        // CONFIRMED read from `*p = 20` ONLY
     *     void (*fp)(int*) = &helper; // FUNC_REF, NOT CALL
     *     helper(&a);        // CALL boundary with possible memory effect on `a`
     *     int z = a;         // Depends on both `*p = 20` and `helper(&a)`
     * }
     */
    EntityID helper_fn = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "helper", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 50);
    ir_get_entity(ir, helper_fn)->definition_id = helper_fn;

    EntityID caller_fn = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "caller", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 60);
    EntityID var_a = add_ir_node(ir, IR_TYPE_VARIABLE, "a", caller_fn, IR_ROLE_NONE, t_int, fid, 62);
    add_ir_node(ir, IR_TYPE_LITERAL, "10", var_a, IR_ROLE_INIT, t_int, fid, 63);

    EntityID var_p = add_ir_node(ir, IR_TYPE_VARIABLE, "p", caller_fn, IR_ROLE_NONE, t_int_ptr, fid, 70);
    EntityID addr_a1 = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", var_p, IR_ROLE_INIT, t_int_ptr, fid, 72);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", addr_a1, IR_ROLE_OPERAND, t_int, fid, 73);

    EntityID var_q = add_ir_node(ir, IR_TYPE_VARIABLE, "q", caller_fn, IR_ROLE_NONE, t_int_ptr, fid, 80);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", var_q, IR_ROLE_INIT, t_int_ptr, fid, 82);

    EntityID st_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", caller_fn, IR_ROLE_NONE, t_int, fid, 90);
    EntityID dp = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", st_p, IR_ROLE_LHS, t_int, fid, 91);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", dp, IR_ROLE_OPERAND, t_int_ptr, fid, 92);
    add_ir_node(ir, IR_TYPE_LITERAL, "20", st_p, IR_ROLE_RHS, t_int, fid, 93);

    EntityID var_y = add_ir_node(ir, IR_TYPE_VARIABLE, "y", caller_fn, IR_ROLE_NONE, t_int, fid, 100);
    EntityID dq = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", var_y, IR_ROLE_INIT, t_int, fid, 102);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "q", dq, IR_ROLE_OPERAND, t_int_ptr, fid, 103);

    EntityID var_fp = add_ir_node(ir, IR_TYPE_VARIABLE, "fp", caller_fn, IR_ROLE_NONE, t_int_ptr, fid, 110);
    EntityID addr_fn = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", var_fp, IR_ROLE_INIT, t_int_ptr, fid, 112);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "helper", addr_fn, IR_ROLE_OPERAND, TYPE_INVALID_ID, fid, 113);

    EntityID call_h = add_ir_node(ir, IR_TYPE_CALL_EXPR, "helper", caller_fn, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 120);
    ir_get_entity(ir, call_h)->definition_id = helper_fn;
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "helper", call_h, IR_ROLE_CALLEE, TYPE_INVALID_ID, fid, 121);
    EntityID addr_a2 = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", call_h, IR_ROLE_ARG, t_int_ptr, fid, 122);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", addr_a2, IR_ROLE_OPERAND, t_int, fid, 123);

    EntityID var_z = add_ir_node(ir, IR_TYPE_VARIABLE, "z", caller_fn, IR_ROLE_NONE, t_int, fid, 130);
    EntityID ref_a_read = add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", var_z, IR_ROLE_INIT, t_int, fid, 132);

    DFG* cdfg = dfg_build_function(ir, caller_fn, NULL);
    assert(cdfg != NULL && dfg_validate(cdfg, ir, NULL, NULL) == 0);

    /* `a` is memory-tracked across the entire function; `p` and `q` stay direct-tracked */
    assert(dfg_is_variable_memory_tracked(cdfg, var_a) == true);
    assert(dfg_is_variable_memory_tracked(cdfg, var_p) == false);
    assert(dfg_is_variable_memory_tracked(cdfg, var_q) == false);

    DFGNodeID n_init_store_a = find_dfg_node_by_ir(cdfg, DFG_OP_STORE, var_a);
    DFGNodeID n_store_p = find_dfg_node_by_ir(cdfg, DFG_OP_STORE, st_p);
    DFGNodeID n_load_q = find_dfg_node_by_ir(cdfg, DFG_OP_LOAD, dq);
    assert(n_init_store_a != DFG_NODE_INVALID_ID && n_store_p != DFG_NODE_INVALID_ID);

    /* `*p = 20` strong-killed `a = 10`, so `*q` receives a CONFIRMED MUST-alias arc from `*p = 20` only */
    DFGCertainty cert_q = DFG_CERTAINTY_INVALID;
    DFGAliasKind al_q = DFG_ALIAS_INVALID;
    assert(count_incoming_mem_arcs_from(cdfg, n_load_q, n_init_store_a, NULL, NULL) == 0);
    assert(count_incoming_mem_arcs_from(cdfg, n_load_q, n_store_p, &cert_q, &al_q) == 1);
    assert(cert_q == DFG_CERTAINTY_CONFIRMED && al_q == DFG_ALIAS_MUST);

    /* `&helper` is DFG_OP_FUNC_REF, NOT a call boundary */
    DFGNodeID n_fref = find_dfg_node_by_ir(cdfg, DFG_OP_FUNC_REF, addr_fn);
    assert(n_fref != DFG_NODE_INVALID_ID && dfg_get_node(cdfg, n_fref)->variable_id == helper_fn);
    assert(find_dfg_node_by_ir(cdfg, DFG_OP_CALL, addr_fn) == DFG_NODE_INVALID_ID);

    /* `helper(&a)` is a single DFG_OP_CALL node with arg 0 = `&a` and possible memory effect on `a` */
    DFGNodeID n_call = find_dfg_node_by_ir(cdfg, DFG_OP_CALL, call_h);
    DFGNodeID n_load_z = find_dfg_node_by_ir(cdfg, DFG_OP_LOAD, ref_a_read);
    assert(n_call != DFG_NODE_INVALID_ID && n_load_z != DFG_NODE_INVALID_ID);
    assert(find_incoming_operand_arc(cdfg, n_call, 0)->source == find_dfg_node_by_ir(cdfg, DFG_OP_ADDRESS_OF, addr_a2));
    assert(count_incoming_mem_arcs_from(cdfg, n_load_z, n_call, &cert_q, NULL) == 1);
    assert(cert_q == DFG_CERTAINTY_POSSIBLE);

    dfg_destroy(cdfg);
    ir_destroy(ir);
}

static void test_cfg_pointer_points_to_fixpoint(void) {
    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "ptr_fixpoint.c");
    TypeTable* tt = ir_get_type_table(ir);
    TypeID t_int = type_table_intern_builtin(tt, BUILTIN_INT);
    TypeID t_int_ptr = type_table_intern_pointer(tt, t_int);

    EntityID tu = add_ir_node(ir, IR_TYPE_TRANSLATION_UNIT, "ptr_fixpoint.c", IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 0);

    /*
     * 1. Conditional pointer reassignment across branches:
     * int branch_ptr(int cond) {
     *     int a = 1;
     *     int b = 2;
     *     int *p = &a;
     *     if (cond) { p = &b; }
     *     *p = 99;        // MAY-alias {a, b}: must NOT strong-kill `a = 1` or `b = 2`!
     *     return a + b;
     * }
     */
    EntityID fn_branch = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "branch_ptr", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 10);
    add_ir_node(ir, IR_TYPE_PARAMETER, "cond", fn_branch, IR_ROLE_NONE, t_int, fid, 11);

    EntityID va = add_ir_node(ir, IR_TYPE_VARIABLE, "a", fn_branch, IR_ROLE_NONE, t_int, fid, 12);
    add_ir_node(ir, IR_TYPE_LITERAL, "1", va, IR_ROLE_INIT, t_int, fid, 13);

    EntityID vb = add_ir_node(ir, IR_TYPE_VARIABLE, "b", fn_branch, IR_ROLE_NONE, t_int, fid, 14);
    add_ir_node(ir, IR_TYPE_LITERAL, "2", vb, IR_ROLE_INIT, t_int, fid, 15);

    EntityID vp = add_ir_node(ir, IR_TYPE_VARIABLE, "p", fn_branch, IR_ROLE_NONE, t_int_ptr, fid, 16);
    EntityID addr_a = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", vp, IR_ROLE_INIT, t_int_ptr, fid, 17);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", addr_a, IR_ROLE_OPERAND, t_int, fid, 18);

    EntityID if_s = add_ir_node(ir, IR_TYPE_IF_STMT, NULL, fn_branch, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 20);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "cond", if_s, IR_ROLE_CONDITION, t_int, fid, 21);
    EntityID then_b = add_ir_node(ir, IR_TYPE_COMPOUND_STMT, NULL, if_s, IR_ROLE_THEN, TYPE_INVALID_ID, fid, 22);
    EntityID re_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", then_b, IR_ROLE_NONE, t_int_ptr, fid, 23);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", re_p, IR_ROLE_LHS, t_int_ptr, fid, 24);
    EntityID addr_b = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", re_p, IR_ROLE_RHS, t_int_ptr, fid, 25);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "b", addr_b, IR_ROLE_OPERAND, t_int, fid, 26);

    EntityID st_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", fn_branch, IR_ROLE_NONE, t_int, fid, 30);
    EntityID deref_p = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", st_p, IR_ROLE_LHS, t_int, fid, 31);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", deref_p, IR_ROLE_OPERAND, t_int_ptr, fid, 32);
    add_ir_node(ir, IR_TYPE_LITERAL, "99", st_p, IR_ROLE_RHS, t_int, fid, 33);

    EntityID ret_s = add_ir_node(ir, IR_TYPE_RETURN_STMT, NULL, fn_branch, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 40);
    EntityID add_ab = add_ir_node(ir, IR_TYPE_BINARY_EXPR, "+", ret_s, IR_ROLE_RETURN_VALUE, t_int, fid, 41);
    EntityID rd_a = add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", add_ab, IR_ROLE_LHS, t_int, fid, 42);
    EntityID rd_b = add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "b", add_ab, IR_ROLE_RHS, t_int, fid, 43);

    CFG* cfg_branch = cfg_build_function(ir, fn_branch);
    DFG* dfg_branch = dfg_build_function(ir, fn_branch, cfg_branch);
    assert(cfg_branch != NULL && dfg_branch != NULL);
    assert(dfg_validate(dfg_branch, ir, cfg_branch, NULL) == 0);

    DFGNodeID n_init_a = find_dfg_node_by_ir(dfg_branch, DFG_OP_STORE, va);
    DFGNodeID n_init_b = find_dfg_node_by_ir(dfg_branch, DFG_OP_STORE, vb);
    DFGNodeID n_st_p   = find_dfg_node_by_ir(dfg_branch, DFG_OP_STORE, st_p);
    DFGNodeID n_ld_a   = find_dfg_node_by_ir(dfg_branch, DFG_OP_LOAD, rd_a);
    DFGNodeID n_ld_b   = find_dfg_node_by_ir(dfg_branch, DFG_OP_LOAD, rd_b);
    assert(n_init_a && n_init_b && n_st_p && n_ld_a && n_ld_b);

    DFGCertainty cert = DFG_CERTAINTY_INVALID;
    assert(count_incoming_mem_arcs_from(dfg_branch, n_ld_a, n_init_a, &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);
    assert(count_incoming_mem_arcs_from(dfg_branch, n_ld_a, n_st_p,   &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);
    assert(count_incoming_mem_arcs_from(dfg_branch, n_ld_b, n_init_b, &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);
    assert(count_incoming_mem_arcs_from(dfg_branch, n_ld_b, n_st_p,   &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);

    dfg_destroy(dfg_branch);
    cfg_destroy(cfg_branch);

    /*
     * 2. Loop-carried pointer reassignment:
     * int loop_ptr(int cond) {
     *     int a = 1;
     *     int b = 2;
     *     int *p = &a;
     *     while (cond) {
     *         *p = 7;     // On iteration >= 2, `p` points to `b`!
     *         p = &b;
     *     }
     *     return b;
     * }
     */
    EntityID fn_loop = add_ir_node(ir, IR_TYPE_FUNCTION_DEF, "loop_ptr", tu, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 100);
    add_ir_node(ir, IR_TYPE_PARAMETER, "cond", fn_loop, IR_ROLE_NONE, t_int, fid, 101);
    EntityID la = add_ir_node(ir, IR_TYPE_VARIABLE, "a", fn_loop, IR_ROLE_NONE, t_int, fid, 102);
    add_ir_node(ir, IR_TYPE_LITERAL, "1", la, IR_ROLE_INIT, t_int, fid, 103);
    EntityID lb = add_ir_node(ir, IR_TYPE_VARIABLE, "b", fn_loop, IR_ROLE_NONE, t_int, fid, 104);
    add_ir_node(ir, IR_TYPE_LITERAL, "2", lb, IR_ROLE_INIT, t_int, fid, 105);
    EntityID lp = add_ir_node(ir, IR_TYPE_VARIABLE, "p", fn_loop, IR_ROLE_NONE, t_int_ptr, fid, 106);
    EntityID l_addr_a = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", lp, IR_ROLE_INIT, t_int_ptr, fid, 107);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "a", l_addr_a, IR_ROLE_OPERAND, t_int, fid, 108);

    EntityID w_s = add_ir_node(ir, IR_TYPE_WHILE_STMT, NULL, fn_loop, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 110);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "cond", w_s, IR_ROLE_CONDITION, t_int, fid, 111);
    EntityID w_body = add_ir_node(ir, IR_TYPE_COMPOUND_STMT, NULL, w_s, IR_ROLE_BODY, TYPE_INVALID_ID, fid, 112);

    EntityID l_st_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", w_body, IR_ROLE_NONE, t_int, fid, 113);
    EntityID l_dp = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "*", l_st_p, IR_ROLE_LHS, t_int, fid, 114);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", l_dp, IR_ROLE_OPERAND, t_int_ptr, fid, 115);
    add_ir_node(ir, IR_TYPE_LITERAL, "7", l_st_p, IR_ROLE_RHS, t_int, fid, 116);

    EntityID l_re_p = add_ir_node(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", w_body, IR_ROLE_NONE, t_int_ptr, fid, 117);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "p", l_re_p, IR_ROLE_LHS, t_int_ptr, fid, 118);
    EntityID l_addr_b = add_ir_node(ir, IR_TYPE_UNARY_EXPR, "&", l_re_p, IR_ROLE_RHS, t_int_ptr, fid, 119);
    add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "b", l_addr_b, IR_ROLE_OPERAND, t_int, fid, 120);

    EntityID l_ret = add_ir_node(ir, IR_TYPE_RETURN_STMT, NULL, fn_loop, IR_ROLE_NONE, TYPE_INVALID_ID, fid, 125);
    EntityID l_rd_b = add_ir_node(ir, IR_TYPE_REFERENCE_EXPR, "b", l_ret, IR_ROLE_RETURN_VALUE, t_int, fid, 126);

    CFG* cfg_loop = cfg_build_function(ir, fn_loop);
    DFG* dfg_loop = dfg_build_function(ir, fn_loop, cfg_loop);
    assert(cfg_loop != NULL && dfg_loop != NULL);
    assert(dfg_validate(dfg_loop, ir, cfg_loop, NULL) == 0);

    DFGNodeID n_loop_init_b = find_dfg_node_by_ir(dfg_loop, DFG_OP_STORE, lb);
    DFGNodeID n_loop_st_p   = find_dfg_node_by_ir(dfg_loop, DFG_OP_STORE, l_st_p);
    DFGNodeID n_loop_ld_b   = find_dfg_node_by_ir(dfg_loop, DFG_OP_LOAD, l_rd_b);
    assert(count_incoming_mem_arcs_from(dfg_loop, n_loop_ld_b, n_loop_init_b, &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);
    assert(count_incoming_mem_arcs_from(dfg_loop, n_loop_ld_b, n_loop_st_p,   &cert, NULL) == 1 && cert == DFG_CERTAINTY_POSSIBLE);

    dfg_destroy(dfg_loop);
    cfg_destroy(cfg_loop);
    ir_destroy(ir);
}

int main(void) {
    printf("=== Running Intraprocedural DFG Unit Tests ===\n");
    test_sentinels_and_invalid_inputs();
    test_definitions_decomposition_and_operand_positions();
    test_phi_nodes_and_cfg_predecessor_binding();
    test_memory_aliasing_and_call_boundaries();
    test_cfg_pointer_points_to_fixpoint();
    printf("All DFG unit tests PASSED!\n");
    return 0;
}
