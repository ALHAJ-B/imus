#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ir.h"
#include "cfg/cfg.h"

static SourceRange make_range(FileID fid, uint32_t line) {
    SourceRange r = {
        .file_id = fid,
        .start_byte = (uint64_t)line * 10,
        .end_byte = (uint64_t)line * 10 + 5,
        .start_line = line,
        .start_col = 1,
        .end_line = line,
        .end_col = 6
    };
    return r;
}

static EntityID add_role_entity(
    IR* ir,
    IRType type,
    const char* name,
    EntityID parent_id,
    IRChildRole role,
    FileID fid,
    uint32_t line
) {
    EntityID id = ir_add_entity(
        ir,
        type,
        name,
        parent_id,
        make_range(fid, line),
        IR_PROV_CLANG,
        IR_STATUS_VALID
    );
    assert(id != IR_INVALID_ID);
    assert(ir_set_entity_role(ir, id, role) == 0);
    return id;
}

static const CFGEdge* find_outgoing_edge(
    const CFG* cfg,
    BasicBlockID src_bb,
    EdgeType wanted_type
) {
    const BasicBlock* bb = cfg_get_block(cfg, src_bb);
    if (bb == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < bb->outgoing_count; i++) {
        const CFGEdge* e = cfg_get_edge(cfg, bb->outgoing_edges[i]);
        if (e != NULL && e->type == wanted_type) {
            return e;
        }
    }
    return NULL;
}

static void test_sentinels_and_empty_function(void) {
    printf("Testing CFG sentinels, invalid inputs, and empty function...\n");

    assert(BB_INVALID_ID == 0);
    assert(CFG_INVALID_ID == 0);
    assert(CFG_EDGE_INVALID_ID == 0);
    assert(EDGE_INVALID == 0);
    assert(CFG_CERTAINTY_INVALID == 0);
    assert(CFG_STATUS_INVALID == 0);
    assert(ABSTRACTION_INVALID == 0);
    assert(BB_KIND_INVALID == 0);

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "empty.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "empty.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);
    EntityID proto = add_role_entity(ir, IR_TYPE_FUNCTION_DECL, "proto", tu, IR_ROLE_NONE, fid, 2);
    EntityID noop_fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "noop", tu, IR_ROLE_NONE, fid, 3);
    add_role_entity(ir, IR_TYPE_PARAMETER, "unused_param", noop_fn, IR_ROLE_NONE, fid, 3);

    /* Reject NULL, invalid IDs, and prototypes without bodies */
    assert(cfg_build_function(NULL, noop_fn) == NULL);
    assert(cfg_build_function(ir, IR_INVALID_ID) == NULL);
    assert(cfg_build_function(ir, proto) == NULL);

    CFG* cfg = cfg_build_function(ir, noop_fn);
    assert(cfg != NULL);
    assert(cfg->function_id == noop_fn);
    assert(cfg->status == CFG_STATUS_COMPLETE);
    assert(cfg_block_count(cfg) == 2); /* ENTRY -> EXIT */
    assert(cfg_edge_count(cfg) == 1);
    assert(cfg_has_unreturned_exit_path(cfg) == true);

    CFGValidationResult vres;
    assert(cfg_validate(cfg, ir, &vres) == 0);
    assert(vres.is_valid == true);
    assert(vres.unreachable_block_count == 0);
    assert(vres.unresolved_edge_count == 0);

    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_sequential_return_and_dead_code(void) {
    printf("Testing sequential basic block, return termination, and unreachable dead code...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "seq.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "seq.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);
    EntityID fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "calculate", tu, IR_ROLE_NONE, fid, 2);
    EntityID param_x = add_role_entity(ir, IR_TYPE_PARAMETER, "x", fn, IR_ROLE_NONE, fid, 2);
    EntityID var_a = add_role_entity(ir, IR_TYPE_VARIABLE, "a", fn, IR_ROLE_NONE, fid, 3);
    EntityID var_b = add_role_entity(ir, IR_TYPE_VARIABLE, "b", fn, IR_ROLE_NONE, fid, 4);
    EntityID ret = add_role_entity(ir, IR_TYPE_RETURN_STMT, NULL, fn, IR_ROLE_NONE, fid, 5);
    EntityID ret_val = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "b", ret, IR_ROLE_RETURN_VALUE, fid, 5);

    CFG* cfg = cfg_build_function(ir, fn);
    assert(cfg != NULL);
    assert(cfg_validate(cfg, ir, NULL) == 0);
    assert(cfg->status == CFG_STATUS_COMPLETE);
    /* ENTRY + 1 normal sequential block + EXIT */
    assert(cfg_block_count(cfg) == 3);
    assert(cfg_has_unreturned_exit_path(cfg) == false);

    /* Parameters are excluded from executable blocks; nested return value resolves to BB */
    assert(cfg_find_block_for_entity(cfg, ir, param_x) == BB_INVALID_ID);
    BasicBlockID body_bb_id = cfg_find_block_for_entity(cfg, ir, var_a);
    assert(body_bb_id != BB_INVALID_ID);
    assert(cfg_find_block_for_entity(cfg, ir, var_b) == body_bb_id);
    assert(cfg_find_block_for_entity(cfg, ir, ret) == body_bb_id);
    assert(cfg_find_block_for_entity(cfg, ir, ret_val) == body_bb_id);

    const BasicBlock* body_bb = cfg_get_block(cfg, body_bb_id);
    assert(body_bb->statement_count == 3);
    assert(body_bb->statements[0] == var_a);
    assert(body_bb->statements[1] == var_b);
    assert(body_bb->statements[2] == ret);
    assert(body_bb->terminator_id == ret);

    const CFGEdge* ret_edge = find_outgoing_edge(cfg, body_bb_id, EDGE_RETURN);
    assert(ret_edge != NULL && ret_edge->target == cfg->exit_block && ret_edge->trigger_id == ret);
    cfg_destroy(cfg);

    /* Append dead statement after return: must become a distinct unreachable block */
    EntityID dead_stmt = add_role_entity(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", fn, IR_ROLE_NONE, fid, 6);
    CFG* dead_cfg = cfg_build_function(ir, fn);
    assert(dead_cfg != NULL);
    CFGValidationResult vres;
    assert(cfg_validate(dead_cfg, ir, &vres) == 0);
    assert(vres.unreachable_block_count == 1);

    BasicBlockID dead_bb_id = cfg_find_block_for_entity(dead_cfg, ir, dead_stmt);
    assert(dead_bb_id != BB_INVALID_ID && dead_bb_id != body_bb_id);
    assert(cfg_get_block(dead_cfg, dead_bb_id)->is_reachable == false);
    assert(cfg_has_unreturned_exit_path(dead_cfg) == false);

    cfg_destroy(dead_cfg);
    ir_destroy(ir);
}

static void test_conditionals_and_dfg_predecessors(void) {
    printf("Testing if/else, if-without-else, nested conditionals, and DFG predecessor queries...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "cond.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "cond.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);

    /* Function: if (n > 0) { n--; n--; } else { n++; } n = 0; */
    EntityID fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "test_blocks", tu, IR_ROLE_NONE, fid, 2);
    EntityID if_id = add_role_entity(ir, IR_TYPE_IF_STMT, NULL, fn, IR_ROLE_NONE, fid, 3);
    EntityID cond = add_role_entity(ir, IR_TYPE_BINARY_EXPR, ">", if_id, IR_ROLE_CONDITION, fid, 3);
    EntityID then_blk = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, if_id, IR_ROLE_THEN, fid, 3);
    EntityID dec1 = add_role_entity(ir, IR_TYPE_UNARY_EXPR, "--", then_blk, IR_ROLE_NONE, fid, 4);
    EntityID dec2 = add_role_entity(ir, IR_TYPE_UNARY_EXPR, "--", then_blk, IR_ROLE_NONE, fid, 5);
    EntityID else_blk = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, if_id, IR_ROLE_ELSE, fid, 6);
    EntityID inc1 = add_role_entity(ir, IR_TYPE_UNARY_EXPR, "++", else_blk, IR_ROLE_NONE, fid, 7);
    EntityID after_assign = add_role_entity(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", fn, IR_ROLE_NONE, fid, 9);

    CFG* cfg = cfg_build_function(ir, fn);
    assert(cfg != NULL);
    assert(cfg_validate(cfg, ir, NULL) == 0);

    /* Both `n--` belong to the exact same basic block; `n = 0` gets its own merge block */
    BasicBlockID bb_cond = cfg_find_block_for_entity(cfg, ir, cond);
    BasicBlockID bb_then = cfg_find_block_for_entity(cfg, ir, dec1);
    BasicBlockID bb_else = cfg_find_block_for_entity(cfg, ir, inc1);
    BasicBlockID bb_merge = cfg_find_block_for_entity(cfg, ir, after_assign);

    assert(cfg_find_block_for_entity(cfg, ir, dec2) == bb_then);
    assert(bb_cond != bb_then && bb_then != bb_else && bb_then != bb_merge && bb_else != bb_merge);
    assert(cfg_get_block(cfg, bb_then)->statement_count == 2);

    const CFGEdge* t_edge = find_outgoing_edge(cfg, bb_cond, EDGE_TRUE);
    const CFGEdge* f_edge = find_outgoing_edge(cfg, bb_cond, EDGE_FALSE);
    assert(t_edge != NULL && t_edge->target == bb_then && t_edge->trigger_id == cond);
    assert(f_edge != NULL && f_edge->target == bb_else && f_edge->trigger_id == cond);

    /* DFG phi-node predecessor contract at bb_merge */
    assert(cfg_block_predecessor_count(cfg, bb_merge) == 2);
    CFGEdgeID e0 = CFG_EDGE_INVALID_ID, e1 = CFG_EDGE_INVALID_ID;
    BasicBlockID p0 = cfg_block_get_predecessor(cfg, bb_merge, 0, &e0);
    BasicBlockID p1 = cfg_block_get_predecessor(cfg, bb_merge, 1, &e1);
    assert((p0 == bb_then && p1 == bb_else) || (p0 == bb_else && p1 == bb_then));
    assert(e0 != CFG_EDGE_INVALID_ID && e1 != CFG_EDGE_INVALID_ID && e0 != e1);

    cfg_destroy(cfg);

    /* Function 2: `if (c) { x = 10; } use(x);` (if without else preserves FALSE bypass edge) */
    EntityID fn2 = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "if_no_else", tu, IR_ROLE_NONE, fid, 12);
    EntityID if2 = add_role_entity(ir, IR_TYPE_IF_STMT, NULL, fn2, IR_ROLE_NONE, fid, 13);
    EntityID cond2 = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "c", if2, IR_ROLE_CONDITION, fid, 13);
    EntityID set_x = add_role_entity(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", if2, IR_ROLE_THEN, fid, 14);
    EntityID use_x = add_role_entity(ir, IR_TYPE_CALL_EXPR, "use", fn2, IR_ROLE_NONE, fid, 15);

    CFG* cfg2 = cfg_build_function(ir, fn2);
    assert(cfg2 != NULL && cfg_validate(cfg2, ir, NULL) == 0);
    BasicBlockID b2_cond = cfg_find_block_for_entity(cfg2, ir, cond2);
    BasicBlockID b2_then = cfg_find_block_for_entity(cfg2, ir, set_x);
    BasicBlockID b2_use = cfg_find_block_for_entity(cfg2, ir, use_x);
    assert(find_outgoing_edge(cfg2, b2_cond, EDGE_TRUE)->target == b2_then);
    assert(find_outgoing_edge(cfg2, b2_cond, EDGE_FALSE)->target == b2_use);
    assert(find_outgoing_edge(cfg2, b2_then, EDGE_UNCONDITIONAL)->target == b2_use);

    cfg_destroy(cfg2);
    ir_destroy(ir);
}

static void test_loops_break_and_continue_semantics(void) {
    printf("Testing while, do-while, for (full & omitted clauses), nested loops, break & continue...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "loops.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "loops.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);

    /*
     * 1. `for (int i = 0; i < n; i++) { if (skip) continue; work(); } return 0;`
     * Verify `init` runs once before `cond`, and `continue` targets `i++` (NOT `i < n`).
     */
    EntityID for_fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "for_test", tu, IR_ROLE_NONE, fid, 2);
    EntityID for_id = add_role_entity(ir, IR_TYPE_FOR_STMT, NULL, for_fn, IR_ROLE_NONE, fid, 3);
    EntityID init_i = add_role_entity(ir, IR_TYPE_VARIABLE, "i", for_id, IR_ROLE_INIT, fid, 3);
    EntityID cond_i = add_role_entity(ir, IR_TYPE_BINARY_EXPR, "<", for_id, IR_ROLE_CONDITION, fid, 3);
    EntityID upd_i = add_role_entity(ir, IR_TYPE_UNARY_EXPR, "++", for_id, IR_ROLE_UPDATE, fid, 3);
    EntityID fbody = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, for_id, IR_ROLE_BODY, fid, 3);
    EntityID fif = add_role_entity(ir, IR_TYPE_IF_STMT, NULL, fbody, IR_ROLE_NONE, fid, 4);
    add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "skip", fif, IR_ROLE_CONDITION, fid, 4);
    EntityID fcont = add_role_entity(ir, IR_TYPE_CONTINUE_STMT, NULL, fif, IR_ROLE_THEN, fid, 5);
    EntityID fwork = add_role_entity(ir, IR_TYPE_CALL_EXPR, "work", fbody, IR_ROLE_NONE, fid, 6);
    EntityID fret = add_role_entity(ir, IR_TYPE_RETURN_STMT, NULL, for_fn, IR_ROLE_NONE, fid, 7);

    CFG* fcfg = cfg_build_function(ir, for_fn);
    assert(fcfg != NULL && cfg_validate(fcfg, ir, NULL) == 0);

    BasicBlockID bb_init = cfg_find_block_for_entity(fcfg, ir, init_i);
    BasicBlockID bb_cond = cfg_find_block_for_entity(fcfg, ir, cond_i);
    BasicBlockID bb_upd = cfg_find_block_for_entity(fcfg, ir, upd_i);
    BasicBlockID bb_cont = cfg_find_block_for_entity(fcfg, ir, fcont);
    BasicBlockID bb_work = cfg_find_block_for_entity(fcfg, ir, fwork);
    BasicBlockID bb_ret = cfg_find_block_for_entity(fcfg, ir, fret);

    assert(bb_init != bb_cond && bb_cond != bb_upd);
    /* `continue` in a `for` loop MUST target `bb_upd`, never skipping `i++` */
    assert(find_outgoing_edge(fcfg, bb_cont, EDGE_UNCONDITIONAL)->target == bb_upd);
    assert(find_outgoing_edge(fcfg, bb_work, EDGE_UNCONDITIONAL)->target == bb_upd);
    const CFGEdge* back_e = find_outgoing_edge(fcfg, bb_upd, EDGE_BACK_EDGE);
    assert(back_e != NULL && back_e->target == bb_cond && back_e->is_back_edge == true);
    assert(find_outgoing_edge(fcfg, bb_cond, EDGE_FALSE)->target == bb_ret);
    cfg_destroy(fcfg);

    /*
     * 2. `do { if (skip) continue; work(); } while (cond); after();`
     * Verify body executes BEFORE condition, and `continue` targets `cond`.
     */
    EntityID do_fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "do_test", tu, IR_ROLE_NONE, fid, 10);
    EntityID do_id = add_role_entity(ir, IR_TYPE_DO_WHILE_STMT, NULL, do_fn, IR_ROLE_NONE, fid, 11);
    EntityID dbody = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, do_id, IR_ROLE_BODY, fid, 11);
    EntityID dif = add_role_entity(ir, IR_TYPE_IF_STMT, NULL, dbody, IR_ROLE_NONE, fid, 12);
    EntityID dskip = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "skip", dif, IR_ROLE_CONDITION, fid, 12);
    EntityID dcont = add_role_entity(ir, IR_TYPE_CONTINUE_STMT, NULL, dif, IR_ROLE_THEN, fid, 13);
    EntityID dwork = add_role_entity(ir, IR_TYPE_CALL_EXPR, "work", dbody, IR_ROLE_NONE, fid, 14);
    EntityID dcond = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "cond", do_id, IR_ROLE_CONDITION, fid, 15);
    EntityID dafter = add_role_entity(ir, IR_TYPE_CALL_EXPR, "after", do_fn, IR_ROLE_NONE, fid, 16);

    CFG* dcfg = cfg_build_function(ir, do_fn);
    assert(dcfg != NULL && cfg_validate(dcfg, ir, NULL) == 0);

    BasicBlockID d_entry_succ = cfg_block_get_successor(dcfg, dcfg->entry_block, 0, NULL);
    BasicBlockID bb_dbody_start = cfg_find_block_for_entity(dcfg, ir, dskip);
    BasicBlockID bb_dcont = cfg_find_block_for_entity(dcfg, ir, dcont);
    BasicBlockID bb_dwork = cfg_find_block_for_entity(dcfg, ir, dwork);
    BasicBlockID bb_dcond = cfg_find_block_for_entity(dcfg, ir, dcond);
    BasicBlockID bb_dafter = cfg_find_block_for_entity(dcfg, ir, dafter);

    /* Entry goes directly to body, NOT condition */
    assert(d_entry_succ == bb_dbody_start);
    assert(bb_dbody_start != bb_dcond);
    /* `continue` in do-while goes forward to condition evaluation */
    assert(find_outgoing_edge(dcfg, bb_dcont, EDGE_UNCONDITIONAL)->target == bb_dcond);
    assert(find_outgoing_edge(dcfg, bb_dwork, EDGE_UNCONDITIONAL)->target == bb_dcond);
    const CFGEdge* do_repeat = find_outgoing_edge(dcfg, bb_dcond, EDGE_TRUE);
    assert(do_repeat != NULL && do_repeat->target == bb_dbody_start && do_repeat->is_back_edge == true);
    assert(find_outgoing_edge(dcfg, bb_dcond, EDGE_FALSE)->target == bb_dafter);
    cfg_destroy(dcfg);

    /*
     * 3. Nested loops: inner `break` exits ONLY inner loop, reaching `outer_after_inner()`
     */
    EntityID nfn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "nested_loops", tu, IR_ROLE_NONE, fid, 20);
    EntityID outer_w = add_role_entity(ir, IR_TYPE_WHILE_STMT, NULL, nfn, IR_ROLE_NONE, fid, 21);
    EntityID outer_c = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "outer", outer_w, IR_ROLE_CONDITION, fid, 21);
    EntityID outer_b = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, outer_w, IR_ROLE_BODY, fid, 21);
    EntityID inner_w = add_role_entity(ir, IR_TYPE_WHILE_STMT, NULL, outer_b, IR_ROLE_NONE, fid, 22);
    add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "inner", inner_w, IR_ROLE_CONDITION, fid, 22);
    EntityID inner_brk = add_role_entity(ir, IR_TYPE_BREAK_STMT, NULL, inner_w, IR_ROLE_BODY, fid, 23);
    EntityID cont_outer = add_role_entity(ir, IR_TYPE_CALL_EXPR, "continue_work", outer_b, IR_ROLE_NONE, fid, 24);
    EntityID post_outer = add_role_entity(ir, IR_TYPE_CALL_EXPR, "done", nfn, IR_ROLE_NONE, fid, 25);

    CFG* ncfg = cfg_build_function(ir, nfn);
    assert(ncfg != NULL && cfg_validate(ncfg, ir, NULL) == 0);
    BasicBlockID bb_ibrk = cfg_find_block_for_entity(ncfg, ir, inner_brk);
    BasicBlockID bb_cont_outer = cfg_find_block_for_entity(ncfg, ir, cont_outer);
    BasicBlockID bb_outer_c = cfg_find_block_for_entity(ncfg, ir, outer_c);
    BasicBlockID bb_post_outer = cfg_find_block_for_entity(ncfg, ir, post_outer);

    assert(find_outgoing_edge(ncfg, bb_ibrk, EDGE_UNCONDITIONAL)->target == bb_cont_outer);
    assert(find_outgoing_edge(ncfg, bb_cont_outer, EDGE_BACK_EDGE)->target == bb_outer_c);
    assert(find_outgoing_edge(ncfg, bb_outer_c, EDGE_FALSE)->target == bb_post_outer);

    cfg_destroy(ncfg);
    ir_destroy(ir);
}

static void test_switch_fallthrough_and_enclosing_continue(void) {
    printf("Testing switch stacked cases, fallthrough, no-default bypass, and switch-in-loop continue...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "switch.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "switch.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);

    /*
     * for (int i = 0; i < n; i++) {
     *     switch (v) {
     *         case 1:
     *         case 2: work_ab(); break;
     *         case 3: work_c();        // falls through into case 4!
     *         case 4: continue;        // targets enclosing `for` update `i++`, NOT switch!
     *     } // no default: must also have EDGE_SWITCH_DEFAULT to `after_switch()`
     *     after_switch();
     * }
     */
    EntityID fn = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "switch_loop", tu, IR_ROLE_NONE, fid, 2);
    EntityID for_id = add_role_entity(ir, IR_TYPE_FOR_STMT, NULL, fn, IR_ROLE_NONE, fid, 3);
    add_role_entity(ir, IR_TYPE_VARIABLE, "i", for_id, IR_ROLE_INIT, fid, 3);
    add_role_entity(ir, IR_TYPE_BINARY_EXPR, "<", for_id, IR_ROLE_CONDITION, fid, 3);
    EntityID upd_i = add_role_entity(ir, IR_TYPE_UNARY_EXPR, "++", for_id, IR_ROLE_UPDATE, fid, 3);
    EntityID lbody = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, for_id, IR_ROLE_BODY, fid, 3);

    EntityID sw_id = add_role_entity(ir, IR_TYPE_SWITCH_STMT, NULL, lbody, IR_ROLE_NONE, fid, 4);
    EntityID sw_cond = add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "v", sw_id, IR_ROLE_CONDITION, fid, 4);
    EntityID sw_body = add_role_entity(ir, IR_TYPE_COMPOUND_STMT, NULL, sw_id, IR_ROLE_BODY, fid, 4);

    EntityID c1 = add_role_entity(ir, IR_TYPE_CASE_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 5);
    add_role_entity(ir, IR_TYPE_LITERAL, "1", c1, IR_ROLE_CASE_VALUE, fid, 5);
    EntityID c2 = add_role_entity(ir, IR_TYPE_CASE_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 6);
    add_role_entity(ir, IR_TYPE_LITERAL, "2", c2, IR_ROLE_CASE_VALUE, fid, 6);
    EntityID work_ab = add_role_entity(ir, IR_TYPE_CALL_EXPR, "work_ab", sw_body, IR_ROLE_NONE, fid, 7);
    EntityID brk_sw = add_role_entity(ir, IR_TYPE_BREAK_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 8);

    EntityID c3 = add_role_entity(ir, IR_TYPE_CASE_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 9);
    add_role_entity(ir, IR_TYPE_LITERAL, "3", c3, IR_ROLE_CASE_VALUE, fid, 9);
    EntityID work_c = add_role_entity(ir, IR_TYPE_CALL_EXPR, "work_c", sw_body, IR_ROLE_NONE, fid, 10);

    EntityID c4 = add_role_entity(ir, IR_TYPE_CASE_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 11);
    add_role_entity(ir, IR_TYPE_LITERAL, "4", c4, IR_ROLE_CASE_VALUE, fid, 11);
    EntityID cont_for = add_role_entity(ir, IR_TYPE_CONTINUE_STMT, NULL, sw_body, IR_ROLE_NONE, fid, 12);

    EntityID after_sw = add_role_entity(ir, IR_TYPE_CALL_EXPR, "after_switch", lbody, IR_ROLE_NONE, fid, 14);

    CFG* cfg = cfg_build_function(ir, fn);
    assert(cfg != NULL && cfg_validate(cfg, ir, NULL) == 0);

    BasicBlockID bb_sw = cfg_find_block_for_entity(cfg, ir, sw_cond);
    BasicBlockID bb_c1 = cfg_find_block_for_entity(cfg, ir, c1);
    BasicBlockID bb_c2 = cfg_find_block_for_entity(cfg, ir, c2);
    BasicBlockID bb_ab = cfg_find_block_for_entity(cfg, ir, work_ab);
    BasicBlockID bb_brk = cfg_find_block_for_entity(cfg, ir, brk_sw);
    BasicBlockID bb_c3 = cfg_find_block_for_entity(cfg, ir, work_c);
    BasicBlockID bb_c4 = cfg_find_block_for_entity(cfg, ir, cont_for);
    BasicBlockID bb_after = cfg_find_block_for_entity(cfg, ir, after_sw);
    BasicBlockID bb_upd = cfg_find_block_for_entity(cfg, ir, upd_i);

    /* Stacked `case 1: case 2: work_ab(); break;` share one block */
    assert(bb_c1 == bb_c2 && bb_c2 == bb_ab && bb_ab == bb_brk);
    assert(bb_c3 != bb_c1 && bb_c3 != bb_c4);

    /* `break` inside switch exits switch to `after_switch()`, NOT exiting the enclosing `for` */
    assert(find_outgoing_edge(cfg, bb_brk, EDGE_UNCONDITIONAL)->target == bb_after);

    /* `case 3` without break falls through unconditionally into `case 4` */
    assert(find_outgoing_edge(cfg, bb_c3, EDGE_UNCONDITIONAL)->target == bb_c4);

    /* `continue` inside switch bypasses switch and targets enclosing `for`'s update block */
    assert(find_outgoing_edge(cfg, bb_c4, EDGE_UNCONDITIONAL)->target == bb_upd);

    /* Missing `default:` produces an implicit EDGE_SWITCH_DEFAULT (`trigger_id == 0`) to `after_switch()` */
    const CFGEdge* implicit_def = find_outgoing_edge(cfg, bb_sw, EDGE_SWITCH_DEFAULT);
    assert(implicit_def != NULL);
    assert(implicit_def->trigger_id == IR_INVALID_ID);
    assert(implicit_def->target == bb_after);

    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_goto_uncertainty_and_cfg_table(void) {
    printf("Testing backward goto cycle, unresolved goto uncertainty, and multi-function CFGTable...\n");

    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "goto.c");
    EntityID tu = add_role_entity(ir, IR_TYPE_TRANSLATION_UNIT, "goto.c", IR_INVALID_ID, IR_ROLE_NONE, fid, 1);

    /* Function 1: resolved backward `goto retry;` forms a detected cycle back-edge */
    EntityID fn1 = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "retry_fn", tu, IR_ROLE_NONE, fid, 2);
    EntityID lbl = add_role_entity(ir, IR_TYPE_LABEL_STMT, "retry", fn1, IR_ROLE_NONE, fid, 3);
    EntityID step = add_role_entity(ir, IR_TYPE_CALL_EXPR, "attempt", lbl, IR_ROLE_BODY, fid, 3);
    EntityID if_id = add_role_entity(ir, IR_TYPE_IF_STMT, NULL, fn1, IR_ROLE_NONE, fid, 4);
    add_role_entity(ir, IR_TYPE_REFERENCE_EXPR, "failed", if_id, IR_ROLE_CONDITION, fid, 4);
    EntityID g_back = add_role_entity(ir, IR_TYPE_GOTO_STMT, "retry", if_id, IR_ROLE_THEN, fid, 5);
    add_role_entity(ir, IR_TYPE_RETURN_STMT, NULL, fn1, IR_ROLE_NONE, fid, 6);

    /* Function 2: unresolved `goto missing_lbl;` -> CFG_STATUS_PARTIAL + CFG_CERTAINTY_UNRESOLVED */
    EntityID fn2 = add_role_entity(ir, IR_TYPE_FUNCTION_DEF, "partial_fn", tu, IR_ROLE_NONE, fid, 10);
    EntityID g_bad = add_role_entity(ir, IR_TYPE_GOTO_STMT, "missing_lbl", fn2, IR_ROLE_NONE, fid, 11);

    CFGTable* table = cfg_table_create();
    assert(table != NULL);
    assert(cfg_table_build_from_ir(table, ir) == 2);
    assert(cfg_table_count(table) == 2);

    /* Idempotent lookup & registration */
    const CFG* cfg1 = cfg_table_get_for_function(table, fn1);
    const CFG* cfg2 = cfg_table_get_for_function(table, fn2);
    assert(cfg1 != NULL && cfg2 != NULL);
    assert(cfg_table_build_function(table, ir, fn1) == cfg1->id);

    assert(cfg1->status == CFG_STATUS_COMPLETE);
    assert(cfg_validate(cfg1, ir, NULL) == 0);
    BasicBlockID bb_lbl = cfg_find_block_for_entity(cfg1, ir, step);
    BasicBlockID bb_gback = cfg_find_block_for_entity(cfg1, ir, g_back);
    const CFGEdge* back_goto_e = find_outgoing_edge(cfg1, bb_gback, EDGE_UNCONDITIONAL);
    assert(back_goto_e != NULL && back_goto_e->target == bb_lbl && back_goto_e->is_back_edge == true);

    assert(cfg2->status == CFG_STATUS_PARTIAL);
    CFGValidationResult vres2;
    assert(cfg_validate(cfg2, ir, &vres2) == 0);
    assert(vres2.is_valid == true);
    assert(vres2.unresolved_edge_count == 1);
    BasicBlockID bb_gbad = cfg_find_block_for_entity(cfg2, ir, g_bad);
    const CFGEdge* unres_e = find_outgoing_edge(cfg2, bb_gbad, EDGE_UNKNOWN);
    assert(unres_e != NULL);
    assert(unres_e->target == BB_INVALID_ID);
    assert(unres_e->certainty == CFG_CERTAINTY_UNRESOLVED);

    cfg_table_destroy(table);
    ir_destroy(ir);
}

int main(void) {
    printf("=== Running Intraprocedural CFG Unit Tests ===\n");
    test_sentinels_and_empty_function();
    test_sequential_return_and_dead_code();
    test_conditionals_and_dfg_predecessors();
    test_loops_break_and_continue_semantics();
    test_switch_fallthrough_and_enclosing_continue();
    test_goto_uncertainty_and_cfg_table();
    printf("All CFG unit tests PASSED!\n");
    return 0;
}
