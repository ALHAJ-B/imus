#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ir.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "pdg.h"
#include "pdg_json.h"

static SourceRange make_range(FileID file_id, uint64_t position) {
    SourceRange range = {
        .file_id = file_id,
        .start_byte = position,
        .end_byte = position + 1,
        .start_line = (uint32_t)(position + 1),
        .start_col = 1,
        .end_line = (uint32_t)(position + 1),
        .end_col = 2
    };
    return range;
}

static EntityID add_entity(
    IR* ir,
    FileID file_id,
    IRType type,
    const char* name,
    EntityID parent_id,
    IRChildRole role,
    TypeID type_id,
    uint64_t position
) {
    EntityID id = ir_add_entity(
        ir,
        type,
        name,
        parent_id,
        make_range(file_id, position),
        IR_PROV_CLANG,
        IR_STATUS_VALID
    );
    assert(id != IR_INVALID_ID);
    if (role != IR_ROLE_NONE) {
        assert(ir_set_entity_role(ir, id, role) == 0);
    }
    if (type_id != TYPE_INVALID_ID) {
        assert(ir_set_entity_type_id(ir, id, type_id) == 0);
    }
    return id;
}

static DFGNodeID find_dfg_node(const DFG* dfg, DFGOperation operation, EntityID entity_id) {
    for (size_t i = 0; i < dfg->node_count; i++) {
        if (dfg->nodes[i].op == operation &&
            dfg->nodes[i].ir_entity_id == entity_id) {
            return dfg->nodes[i].id;
        }
    }
    return DFG_NODE_INVALID_ID;
}

static PDGNodeID assert_condition_value_flow(
    const PDG* pdg,
    const DFG* dfg,
    EntityID condition_id,
    EntityID variable_id,
    DFGOperation definition_operation,
    EntityID definition_entity_id
) {
    DFGNodeID condition_dfg = find_dfg_node(dfg, DFG_OP_CONDITION, condition_id);
    assert(condition_dfg != DFG_NODE_INVALID_ID);
    const DFGNode* condition_node = dfg_get_node(dfg, condition_dfg);
    assert(condition_node != NULL && condition_node->variable_id == variable_id);

    bool has_expected_value_flow = false;
    for (size_t i = 0; i < condition_node->incoming_count; i++) {
        const DFGArc* arc = dfg_get_arc(dfg, condition_node->incoming_arcs[i]);
        const DFGNode* definition = arc != NULL ? dfg_get_node(dfg, arc->source) : NULL;
        if (arc != NULL && arc->kind == DFG_EDGE_DATA_FLOW &&
            arc->variable_id == variable_id && definition != NULL &&
            definition->op == definition_operation &&
            definition->ir_entity_id == definition_entity_id) {
            has_expected_value_flow = true;
            break;
        }
    }
    assert(has_expected_value_flow);

    PDGNodeID condition_pdg = pdg_get_node_for_dfg(pdg, condition_dfg);
    assert(condition_pdg != PDG_NODE_INVALID_ID);
    return condition_pdg;
}

static const PDGEdge* find_control_edge(
    const PDG* pdg,
    PDGNodeID source,
    PDGNodeID target,
    EdgeType control_type
) {
    for (size_t i = 0; i < pdg->edge_count; i++) {
        const PDGEdge* edge = &pdg->edges[i];
        if (edge->kind == PDG_EDGE_CONTROL_DEP &&
            edge->source == source &&
            edge->target == target &&
            edge->control_edge_type == control_type) {
            return edge;
        }
    }
    return NULL;
}

static bool backward_reaches(const PDG* pdg, PDGNodeID start, PDGNodeID goal) {
    bool* visited = (bool*)calloc(pdg->node_count + 1, sizeof(bool));
    PDGNodeID* stack = (PDGNodeID*)malloc((pdg->node_count + 1) * sizeof(PDGNodeID));
    assert(visited != NULL && stack != NULL);

    size_t count = 0;
    stack[count++] = start;
    visited[start] = true;
    bool found = false;
    while (count > 0) {
        PDGNodeID current = stack[--count];
        if (current == goal) {
            found = true;
            break;
        }
        const PDGNode* node = pdg_get_node(pdg, current);
        for (size_t i = 0; i < node->incoming_count; i++) {
            const PDGEdge* edge = pdg_get_edge(pdg, node->incoming_edges[i]);
            if (edge != NULL && !visited[edge->source]) {
                visited[edge->source] = true;
                stack[count++] = edge->source;
            }
        }
    }

    free(stack);
    free(visited);
    return found;
}

static void test_diamond_phi_and_backward_control_path(void) {
    IR* ir = ir_create();
    assert(ir != NULL);
    FileID file_id = ir_register_file(ir, "pdg_diamond.c");
    TypeID int_type = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID unit = add_entity(ir, file_id, IR_TYPE_TRANSLATION_UNIT, "pdg_diamond.c",
        IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, 0);
    EntityID function = add_entity(ir, file_id, IR_TYPE_FUNCTION_DEF, "diamond",
        unit, IR_ROLE_NONE, TYPE_INVALID_ID, 1);
    EntityID condition_parameter = add_entity(ir, file_id, IR_TYPE_PARAMETER, "condition", function,
        IR_ROLE_NONE, int_type, 2);
    EntityID variable = add_entity(ir, file_id, IR_TYPE_VARIABLE, "value", function,
        IR_ROLE_NONE, int_type, 3);

    EntityID if_stmt = add_entity(ir, file_id, IR_TYPE_IF_STMT, NULL, function,
        IR_ROLE_NONE, TYPE_INVALID_ID, 4);
    EntityID condition = add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "condition",
        if_stmt, IR_ROLE_CONDITION, int_type, 5);
    EntityID then_assignment = add_entity(ir, file_id, IR_TYPE_ASSIGNMENT_EXPR, "=",
        if_stmt, IR_ROLE_THEN, int_type, 6);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", then_assignment,
        IR_ROLE_LHS, int_type, 7);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "1", then_assignment,
        IR_ROLE_RHS, int_type, 8);
    EntityID else_assignment = add_entity(ir, file_id, IR_TYPE_ASSIGNMENT_EXPR, "=",
        if_stmt, IR_ROLE_ELSE, int_type, 9);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", else_assignment,
        IR_ROLE_LHS, int_type, 10);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "0", else_assignment,
        IR_ROLE_RHS, int_type, 11);
    EntityID return_stmt = add_entity(ir, file_id, IR_TYPE_RETURN_STMT, NULL,
        function, IR_ROLE_NONE, TYPE_INVALID_ID, 12);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", return_stmt,
        IR_ROLE_RETURN_VALUE, int_type, 13);

    CFG* cfg = cfg_build_function(ir, function);
    assert(cfg != NULL);
    DFG* dfg = dfg_build_function(ir, function, cfg);
    assert(dfg != NULL);
    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    assert(pdg != NULL);
    assert(pdg_validate(pdg, ir, cfg, dfg, NULL) == 0);

    DFGNodeID phi_dfg = DFG_NODE_INVALID_ID;
    for (size_t i = 0; i < dfg->node_count; i++) {
        if (dfg->nodes[i].op == DFG_OP_PHI &&
            dfg->nodes[i].variable_id == variable) {
            phi_dfg = dfg->nodes[i].id;
            break;
        }
    }
    assert(phi_dfg != DFG_NODE_INVALID_ID);
    DFGNodeID then_dfg = find_dfg_node(dfg, DFG_OP_ASSIGN, then_assignment);
    DFGNodeID else_dfg = find_dfg_node(dfg, DFG_OP_ASSIGN, else_assignment);
    DFGNodeID return_dfg = find_dfg_node(dfg, DFG_OP_RETURN, return_stmt);
    assert(then_dfg != DFG_NODE_INVALID_ID);
    assert(else_dfg != DFG_NODE_INVALID_ID);
    assert(return_dfg != DFG_NODE_INVALID_ID);

    PDGNodeID condition_pdg = assert_condition_value_flow(
        pdg,
        dfg,
        condition,
        condition_parameter,
        DFG_OP_PARAM_DEF,
        condition_parameter
    );
    assert(pdg_get_node_for_dfg(pdg, phi_dfg) == phi_dfg);
    assert(find_control_edge(pdg, condition_pdg, then_dfg, EDGE_TRUE) != NULL);
    assert(find_control_edge(pdg, condition_pdg, else_dfg, EDGE_FALSE) != NULL);
    assert(backward_reaches(pdg, return_dfg, condition_pdg));

    pdg_destroy(pdg);
    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_single_branch_does_not_control_preceding_init(void) {
    IR* ir = ir_create();
    assert(ir != NULL);
    FileID file_id = ir_register_file(ir, "pdg_single_branch.c");
    TypeID int_type = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID unit = add_entity(ir, file_id, IR_TYPE_TRANSLATION_UNIT, "pdg_single_branch.c",
        IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, 0);
    EntityID function = add_entity(ir, file_id, IR_TYPE_FUNCTION_DEF, "single_branch",
        unit, IR_ROLE_NONE, TYPE_INVALID_ID, 1);
    EntityID condition_variable = add_entity(ir, file_id, IR_TYPE_VARIABLE, "condition", function,
        IR_ROLE_NONE, int_type, 2);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "1", condition_variable,
        IR_ROLE_INIT, int_type, 3);
    EntityID variable = add_entity(ir, file_id, IR_TYPE_VARIABLE, "value", function,
        IR_ROLE_NONE, int_type, 4);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "0", variable,
        IR_ROLE_INIT, int_type, 5);

    EntityID if_stmt = add_entity(ir, file_id, IR_TYPE_IF_STMT, NULL, function,
        IR_ROLE_NONE, TYPE_INVALID_ID, 6);
    EntityID condition = add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "condition",
        if_stmt, IR_ROLE_CONDITION, int_type, 7);
    EntityID assignment = add_entity(ir, file_id, IR_TYPE_ASSIGNMENT_EXPR, "=",
        if_stmt, IR_ROLE_THEN, int_type, 8);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", assignment,
        IR_ROLE_LHS, int_type, 9);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "1", assignment,
        IR_ROLE_RHS, int_type, 10);
    EntityID return_stmt = add_entity(ir, file_id, IR_TYPE_RETURN_STMT, NULL,
        function, IR_ROLE_NONE, TYPE_INVALID_ID, 11);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", return_stmt,
        IR_ROLE_RETURN_VALUE, int_type, 12);

    CFG* cfg = cfg_build_function(ir, function);
    assert(cfg != NULL);
    DFG* dfg = dfg_build_function(ir, function, cfg);
    assert(dfg != NULL);
    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    assert(pdg != NULL);
    assert(pdg_validate(pdg, ir, cfg, dfg, NULL) == 0);

    DFGNodeID init_dfg = find_dfg_node(dfg, DFG_OP_INIT, variable);
    DFGNodeID assignment_dfg = find_dfg_node(dfg, DFG_OP_ASSIGN, assignment);
    assert(init_dfg != DFG_NODE_INVALID_ID && assignment_dfg != DFG_NODE_INVALID_ID);
    PDGNodeID condition_pdg = assert_condition_value_flow(
        pdg,
        dfg,
        condition,
        condition_variable,
        DFG_OP_INIT,
        condition_variable
    );
    assert(find_control_edge(pdg, condition_pdg, assignment_dfg, EDGE_TRUE) != NULL);
    assert(find_control_edge(pdg, condition_pdg, init_dfg, EDGE_TRUE) == NULL);

    pdg_destroy(pdg);
    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_loop_body_control_dependence(void) {
    IR* ir = ir_create();
    assert(ir != NULL);
    FileID file_id = ir_register_file(ir, "pdg_loop.c");
    TypeID int_type = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID unit = add_entity(ir, file_id, IR_TYPE_TRANSLATION_UNIT, "pdg_loop.c",
        IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, 0);
    EntityID function = add_entity(ir, file_id, IR_TYPE_FUNCTION_DEF, "loop",
        unit, IR_ROLE_NONE, TYPE_INVALID_ID, 1);
    EntityID condition_parameter = add_entity(ir, file_id, IR_TYPE_PARAMETER, "condition", function,
        IR_ROLE_NONE, int_type, 2);
    EntityID variable = add_entity(ir, file_id, IR_TYPE_VARIABLE, "value", function,
        IR_ROLE_NONE, int_type, 3);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "0", variable,
        IR_ROLE_INIT, int_type, 4);

    EntityID while_stmt = add_entity(ir, file_id, IR_TYPE_WHILE_STMT, NULL, function,
        IR_ROLE_NONE, TYPE_INVALID_ID, 5);
    EntityID condition = add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "condition",
        while_stmt, IR_ROLE_CONDITION, int_type, 6);
    EntityID assignment = add_entity(ir, file_id, IR_TYPE_ASSIGNMENT_EXPR, "=",
        while_stmt, IR_ROLE_BODY, int_type, 7);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", assignment,
        IR_ROLE_LHS, int_type, 8);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "1", assignment,
        IR_ROLE_RHS, int_type, 9);
    EntityID return_stmt = add_entity(ir, file_id, IR_TYPE_RETURN_STMT, NULL,
        function, IR_ROLE_NONE, TYPE_INVALID_ID, 10);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", return_stmt,
        IR_ROLE_RETURN_VALUE, int_type, 11);

    CFG* cfg = cfg_build_function(ir, function);
    assert(cfg != NULL);
    DFG* dfg = dfg_build_function(ir, function, cfg);
    assert(dfg != NULL);
    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    assert(pdg != NULL);
    assert(pdg_validate(pdg, ir, cfg, dfg, NULL) == 0);

    DFGNodeID assignment_dfg = find_dfg_node(dfg, DFG_OP_ASSIGN, assignment);
    assert(assignment_dfg != DFG_NODE_INVALID_ID);
    PDGNodeID condition_pdg = assert_condition_value_flow(
        pdg,
        dfg,
        condition,
        condition_parameter,
        DFG_OP_PARAM_DEF,
        condition_parameter
    );
    assert(find_control_edge(pdg, condition_pdg, assignment_dfg, EDGE_TRUE) != NULL);

    pdg_destroy(pdg);
    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

static void test_non_terminating_loop_and_json_certainty(void) {
    IR* ir = ir_create();
    assert(ir != NULL);
    FileID file_id = ir_register_file(ir, "pdg_forever.c");
    TypeID int_type = type_table_intern_builtin(ir_get_type_table(ir), BUILTIN_INT);
    EntityID unit = add_entity(ir, file_id, IR_TYPE_TRANSLATION_UNIT, "pdg_forever.c",
        IR_INVALID_ID, IR_ROLE_NONE, TYPE_INVALID_ID, 0);
    EntityID function = add_entity(ir, file_id, IR_TYPE_FUNCTION_DEF, "forever_loop",
        unit, IR_ROLE_NONE, TYPE_INVALID_ID, 1);
    add_entity(ir, file_id, IR_TYPE_PARAMETER, "flag", function,
        IR_ROLE_NONE, int_type, 2);
    EntityID value_var = add_entity(ir, file_id, IR_TYPE_VARIABLE, "value", function,
        IR_ROLE_NONE, int_type, 3);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "0", value_var,
        IR_ROLE_INIT, int_type, 4);

    /* `for (;;) { if (flag) value = 1; }` -> CFG synthetic EXIT block is unreachable */
    EntityID for_stmt = add_entity(ir, file_id, IR_TYPE_FOR_STMT, NULL, function,
        IR_ROLE_NONE, TYPE_INVALID_ID, 5);
    EntityID body = add_entity(ir, file_id, IR_TYPE_COMPOUND_STMT, NULL, for_stmt,
        IR_ROLE_BODY, TYPE_INVALID_ID, 6);
    EntityID if_stmt = add_entity(ir, file_id, IR_TYPE_IF_STMT, NULL, body,
        IR_ROLE_NONE, TYPE_INVALID_ID, 7);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "flag", if_stmt,
        IR_ROLE_CONDITION, int_type, 8);
    EntityID assign = add_entity(ir, file_id, IR_TYPE_ASSIGNMENT_EXPR, "=", if_stmt,
        IR_ROLE_THEN, int_type, 9);
    add_entity(ir, file_id, IR_TYPE_REFERENCE_EXPR, "value", assign,
        IR_ROLE_LHS, int_type, 10);
    add_entity(ir, file_id, IR_TYPE_LITERAL, "1", assign,
        IR_ROLE_RHS, int_type, 11);

    CFG* cfg = cfg_build_function(ir, function);
    assert(cfg != NULL);
    DFG* dfg = dfg_build_function(ir, function, cfg);
    assert(dfg != NULL);
    PDG* pdg = pdg_build_function(ir, cfg, dfg);
    assert(pdg != NULL);
    assert(pdg->status == PDG_STATUS_PARTIAL);
    assert(pdg_validate(pdg, ir, cfg, dfg, NULL) == 0);

    /* Verify JSON exporter emits string certainty enums ("CONFIRMED") rather than raw integers */
    FILE* tmp = tmpfile();
    assert(tmp != NULL);
    assert(analysis_graphs_write_json(tmp, ir, cfg, dfg, pdg) == 0);
    rewind(tmp);
    char json_buf[8192];
    size_t n = fread(json_buf, 1, sizeof(json_buf) - 1, tmp);
    json_buf[n] = '\0';
    fclose(tmp);

    assert(strstr(json_buf, "\"certainty\":\"CONFIRMED\"") != NULL);
    assert(strstr(json_buf, "\"certainty\":1") == NULL);

    pdg_destroy(pdg);
    dfg_destroy(dfg);
    cfg_destroy(cfg);
    ir_destroy(ir);
}

int main(void) {
    puts("=== Running operation-level PDG prototype tests ===");
    test_diamond_phi_and_backward_control_path();
    test_single_branch_does_not_control_preceding_init();
    test_loop_body_control_dependence();
    test_non_terminating_loop_and_json_certainty();
    puts("All PDG prototype tests passed.");
    return 0;
}
