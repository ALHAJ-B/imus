#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>

#include "ir.h"
#include "frontend.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"

static const char* ir_type_to_str(IRType type) {
    switch (type) {
        case IR_TYPE_TRANSLATION_UNIT: return "TRANSLATION_UNIT";
        case IR_TYPE_FUNCTION_DEF:     return "FUNCTION_DEF";
        case IR_TYPE_FUNCTION_DECL:    return "FUNCTION_DECL";
        case IR_TYPE_GLOBAL_VARIABLE:  return "GLOBAL_VARIABLE";
        case IR_TYPE_VARIABLE:         return "VARIABLE";
        case IR_TYPE_PARAMETER:        return "PARAMETER";
        case IR_TYPE_STRUCT_DEF:       return "STRUCT_DEF";
        case IR_TYPE_FIELD:            return "FIELD";
        case IR_TYPE_TYPEDEF:          return "TYPEDEF";
        case IR_TYPE_ENUM_DEF:         return "ENUM_DEF";
        case IR_TYPE_ENUM_MEMBER:      return "ENUM_MEMBER";
        case IR_TYPE_COMPOUND_STMT:    return "COMPOUND_STMT";
        case IR_TYPE_FOR_STMT:         return "FOR_STMT";
        case IR_TYPE_WHILE_STMT:       return "WHILE_STMT";
        case IR_TYPE_DO_WHILE_STMT:    return "DO_WHILE_STMT";
        case IR_TYPE_IF_STMT:          return "IF_STMT";
        case IR_TYPE_SWITCH_STMT:      return "SWITCH_STMT";
        case IR_TYPE_CASE_STMT:        return "CASE_STMT";
        case IR_TYPE_DEFAULT_STMT:     return "DEFAULT_STMT";
        case IR_TYPE_RETURN_STMT:      return "RETURN_STMT";
        case IR_TYPE_BREAK_STMT:       return "BREAK_STMT";
        case IR_TYPE_CONTINUE_STMT:    return "CONTINUE_STMT";
        case IR_TYPE_GOTO_STMT:        return "GOTO_STMT";
        case IR_TYPE_LABEL_STMT:       return "LABEL_STMT";
        case IR_TYPE_ASSIGNMENT_EXPR:  return "ASSIGNMENT_EXPR";
        case IR_TYPE_BINARY_EXPR:      return "BINARY_EXPR";
        case IR_TYPE_UNARY_EXPR:       return "UNARY_EXPR";
        case IR_TYPE_REFERENCE_EXPR:   return "REFERENCE_EXPR";
        case IR_TYPE_LITERAL:          return "LITERAL";
        case IR_TYPE_CALL_EXPR:        return "CALL_EXPR";
        case IR_TYPE_MEMBER_EXPR:      return "MEMBER_EXPR";
        case IR_TYPE_INDEX_EXPR:       return "INDEX_EXPR";
        case IR_TYPE_CAST_EXPR:        return "CAST_EXPR";
        case IR_TYPE_CONDITIONAL_EXPR: return "CONDITIONAL_EXPR";
        case IR_TYPE_SIZEOF_EXPR:      return "SIZEOF_EXPR";
        case IR_TYPE_INIT_LIST_EXPR:   return "INIT_LIST_EXPR";
        default:                       return "UNKNOWN";
    }
}

static const char* ir_role_to_str(IRChildRole role) {
    switch (role) {
        case IR_ROLE_NONE:         return "NONE";
        case IR_ROLE_INIT:         return "INIT";
        case IR_ROLE_CONDITION:    return "CONDITION";
        case IR_ROLE_UPDATE:       return "UPDATE";
        case IR_ROLE_BODY:         return "BODY";
        case IR_ROLE_THEN:         return "THEN";
        case IR_ROLE_ELSE:         return "ELSE";
        case IR_ROLE_CASE_VALUE:   return "CASE_VALUE";
        case IR_ROLE_RETURN_VALUE: return "RETURN_VALUE";
        case IR_ROLE_LHS:          return "LHS";
        case IR_ROLE_RHS:          return "RHS";
        case IR_ROLE_OPERAND:      return "OPERAND";
        case IR_ROLE_POSTFIX_OPERAND: return "POSTFIX_OPERAND";
        case IR_ROLE_CALLEE:       return "CALLEE";
        case IR_ROLE_ARG:          return "ARG";
        case IR_ROLE_MEMBER_BASE:  return "MEMBER_BASE";
        case IR_ROLE_DEREF_BASE:   return "DEREF_BASE";
        case IR_ROLE_UNKNOWN:      return "UNKNOWN";
        default:                   return "INVALID";
    }
}

static EntityID find_child_with_role(const IR* ir, EntityID parent_id, IRChildRole role) {
    EntityID c = ir_get_first_child(ir, parent_id);
    while (c != IR_INVALID_ID) {
        const IREntity* e = ir_get_entity_const(ir, c);
        if (e != NULL && e->role == role) {
            return c;
        }
        c = ir_get_next_sibling(ir, c);
    }
    return IR_INVALID_ID;
}

static EntityID find_child_of_type(const IR* ir, EntityID parent_id, IRType type) {
    EntityID c = ir_get_first_child(ir, parent_id);
    while (c != IR_INVALID_ID) {
        const IREntity* e = ir_get_entity_const(ir, c);
        if (e != NULL && e->type == type) {
            return c;
        }
        c = ir_get_next_sibling(ir, c);
    }
    return IR_INVALID_ID;
}

static void print_entity_tree(const IR* ir, EntityID entity_id, int depth) {
    const IREntity* e = ir_get_entity_const(ir, entity_id);
    if (e == NULL) return;

    for (int i = 0; i < depth; i++) {
        printf("  ");
    }

    printf("├── [%s] name: '%s' role: %s (id: %llu, parent: %llu, bytes: [%llu, %llu))\n",
           ir_type_to_str(e->type),
           e->name ? e->name : "<anonymous>",
           ir_role_to_str(e->role),
           (unsigned long long)e->id,
           (unsigned long long)e->parent_id,
           (unsigned long long)e->source_range.start_byte,
           (unsigned long long)e->source_range.end_byte);

    /* Recursively print children via LCRS */
    EntityID child_id = ir_get_first_child(ir, entity_id);
    while (child_id != IR_INVALID_ID) {
        print_entity_tree(ir, child_id, depth + 1);
        child_id = ir_get_next_sibling(ir, child_id);
    }
}

static EntityID find_entity_of_type(const IR* ir, const char* name, IRType type) {
    for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity != NULL && entity->type == type && entity->name != NULL &&
            strcmp(entity->name, name) == 0) {
            return id;
        }
    }
    return IR_INVALID_ID;
}

static void assert_builtin_type(const IR* ir, TypeID type_id, BuiltinKind builtin) {
    const TypeNode* type = type_table_get(ir_get_type_table_const(ir), type_id);
    assert(type != NULL);
    assert(type->kind == TYPE_BUILTIN);
    assert(type->as.builtin == builtin);
}

int main(int argc, char** argv) {
    const char* fixture_path = (argc > 1) ? argv[1] : "tests/fixtures/basic.c";
    printf("Testing Tree-sitter extraction on fixture: %s\n", fixture_path);

    IR* ir = ir_create();
    assert(ir != NULL);

    FileID file_id = ir_register_file(ir, fixture_path);
    assert(file_id != IR_INVALID_FILE_ID);

    int res = parse_c_treesitter_file(ir, file_id, fixture_path);
    if (res != 0) {
        fprintf(stderr, "parse_c_treesitter_file failed with error code %d\n", res);
        ir_destroy(ir);
        return 1;
    }

    printf("\nExtracted Entity Tree (Tree-sitter):\n");
    print_entity_tree(ir, 1, 0);

    /* Assertions for basic.c */
    if (strstr(fixture_path, "basic.c") != NULL) {
        printf("\nRunning assertions for basic.c...\n");
        EntityID tu_id = 1;

        EntityID glob = ir_find_entity_by_name(ir, "global_count", tu_id);
        assert(glob != IR_INVALID_ID);
        assert(ir_get_entity(ir, glob)->type == IR_TYPE_GLOBAL_VARIABLE);
        assert(ir_get_entity(ir, glob)->linkage == IR_LINKAGE_EXTERNAL);
        assert(ir_get_entity(ir, glob)->storage_class == IR_STORAGE_NONE);
        assert(ir_get_entity(ir, glob)->storage_duration == IR_DURATION_STATIC);
        assert_builtin_type(ir, ir_get_entity(ir, glob)->type_id, BUILTIN_INT);

        EntityID add_fn = ir_find_entity_by_name(ir, "add", tu_id);
        assert(add_fn != IR_INVALID_ID);
        assert(ir_get_entity(ir, add_fn)->type == IR_TYPE_FUNCTION_DEF);
        assert(ir_get_entity(ir, add_fn)->linkage == IR_LINKAGE_EXTERNAL);
        assert(ir_get_entity(ir, add_fn)->storage_class == IR_STORAGE_NONE);
        assert(ir_get_entity(ir, add_fn)->storage_duration == IR_DURATION_NONE);

        EntityID param_a = ir_find_entity_by_name(ir, "a", add_fn);
        assert(param_a != IR_INVALID_ID);
        assert(ir_get_entity(ir, param_a)->type == IR_TYPE_PARAMETER);
        assert(ir_get_entity(ir, param_a)->linkage == IR_LINKAGE_NONE);
        assert(ir_get_entity(ir, param_a)->storage_duration == IR_DURATION_AUTOMATIC);
        assert_builtin_type(ir, ir_get_entity(ir, param_a)->type_id, BUILTIN_INT);

        EntityID param_b = ir_find_entity_by_name(ir, "b", add_fn);
        assert(param_b != IR_INVALID_ID);
        assert(ir_get_entity(ir, param_b)->type == IR_TYPE_PARAMETER);
        assert_builtin_type(ir, ir_get_entity(ir, param_b)->type_id, BUILTIN_INT);

        EntityID res_var = ir_find_entity_by_name(ir, "result", add_fn);
        assert(res_var != IR_INVALID_ID);
        assert(ir_get_entity(ir, res_var)->type == IR_TYPE_VARIABLE);
        assert(ir_get_entity(ir, res_var)->linkage == IR_LINKAGE_NONE);
        assert(ir_get_entity(ir, res_var)->storage_duration == IR_DURATION_AUTOMATIC);
        assert_builtin_type(ir, ir_get_entity(ir, res_var)->type_id, BUILTIN_INT);

        const TypeNode* add_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, add_fn)->type_id
        );
        assert(add_type != NULL && add_type->kind == TYPE_FUNCTION);
        assert(add_type->as.function_info.param_count == 2);
        assert_builtin_type(ir, add_type->as.function_info.return_type, BUILTIN_INT);
        assert_builtin_type(ir, add_type->as.function_info.params[0], BUILTIN_INT);
        assert_builtin_type(ir, add_type->as.function_info.params[1], BUILTIN_INT);

        EntityID reset_fn = ir_find_entity_by_name(ir, "reset", tu_id);
        assert(reset_fn != IR_INVALID_ID);
        assert(ir_get_entity(ir, reset_fn)->type == IR_TYPE_FUNCTION_DEF);
        const TypeNode* reset_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, reset_fn)->type_id
        );
        assert(reset_type != NULL && reset_type->kind == TYPE_FUNCTION);
        assert(reset_type->as.function_info.param_count == 0);
        assert_builtin_type(ir, reset_type->as.function_info.return_type, BUILTIN_VOID);

        /* reset(void) should have 0 parameters and 1 assignment statement (`global_count = 0;`) */
        assert(find_child_of_type(ir, reset_fn, IR_TYPE_PARAMETER) == IR_INVALID_ID);
        EntityID reset_assign = find_child_of_type(ir, reset_fn, IR_TYPE_ASSIGNMENT_EXPR);
        assert(reset_assign != IR_INVALID_ID);
        assert(strcmp(ir_get_entity_const(ir, reset_assign)->name, "=") == 0);
        assert(ir_get_entity_const(ir, reset_assign)->role == IR_ROLE_NONE);

        EntityID add_ret = find_child_of_type(ir, add_fn, IR_TYPE_RETURN_STMT);
        assert(add_ret != IR_INVALID_ID);
        EntityID add_ret_val = find_child_with_role(ir, add_ret, IR_ROLE_RETURN_VALUE);
        assert(add_ret_val != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, add_ret_val)->type == IR_TYPE_REFERENCE_EXPR);
        assert(strcmp(ir_get_entity_const(ir, add_ret_val)->name, "result") == 0);

        CFGTable* b_cfgs = cfg_table_create();
        DFGTable* b_dfgs = dfg_table_create();
        assert(cfg_table_build_from_ir(b_cfgs, ir) == 2);
        assert(dfg_table_build_from_ir(b_dfgs, ir, b_cfgs) == 2);
        const DFG* add_dfg = dfg_table_get_for_function(b_dfgs, add_fn);
        const DFG* rst_dfg = dfg_table_get_for_function(b_dfgs, reset_fn);
        assert(add_dfg != NULL && add_dfg->status == DFG_STATUS_COMPLETE);
        assert(dfg_validate(add_dfg, ir, cfg_table_get_for_function(b_cfgs, add_fn), NULL) == 0);
        assert(rst_dfg != NULL && rst_dfg->status == DFG_STATUS_COMPLETE);
        assert(dfg_validate(rst_dfg, ir, cfg_table_get_for_function(b_cfgs, reset_fn), NULL) == 0);
        assert(dfg_is_variable_memory_tracked(rst_dfg, glob) == true);
        dfg_table_destroy(b_dfgs);
        cfg_table_destroy(b_cfgs);

        printf("All basic.c assertions passed!\n");
    }

    /* Assertions for structures.c */
    if (strstr(fixture_path, "structures.c") != NULL) {
        printf("\nRunning assertions for structures.c...\n");
        EntityID tu_id = 1;

        EntityID u32 = ir_find_entity_by_name(ir, "uint32_t", tu_id);
        assert(u32 != IR_INVALID_ID);
        assert(ir_get_entity(ir, u32)->type == IR_TYPE_TYPEDEF);

        EntityID log_level = ir_find_entity_by_name(ir, "LogLevel", tu_id);
        assert(log_level != IR_INVALID_ID);
        assert(ir_get_entity(ir, log_level)->type == IR_TYPE_ENUM_DEF);

        EntityID pt = ir_find_entity_by_name(ir, "Point", tu_id);
        assert(pt != IR_INVALID_ID);
        assert(ir_get_entity(ir, pt)->type == IR_TYPE_STRUCT_DEF);

        EntityID node_fn = ir_find_entity_by_name(ir, "create_node", tu_id);
        assert(node_fn != IR_INVALID_ID);
        assert(ir_get_entity(ir, node_fn)->type == IR_TYPE_FUNCTION_DECL);

        EntityID alias_id = find_entity_of_type(ir, "uint32_t", IR_TYPE_TYPEDEF);
        EntityID node_alias_id = find_entity_of_type(ir, "Node", IR_TYPE_TYPEDEF);
        EntityID node_record_id = find_entity_of_type(ir, "Node", IR_TYPE_STRUCT_DEF);
        EntityID anonymous_alias_id = find_entity_of_type(
            ir,
            "AnonymousRecord",
            IR_TYPE_TYPEDEF
        );
        assert(alias_id != IR_INVALID_ID);
        assert(node_alias_id != IR_INVALID_ID);
        assert(node_record_id != IR_INVALID_ID);
        assert(anonymous_alias_id != IR_INVALID_ID);

        const TypeNode* alias_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, alias_id)->type_id
        );
        assert(alias_type != NULL && alias_type->kind == TYPE_TYPEDEF);
        assert_builtin_type(ir, alias_type->as.typedef_info.aliased_type, BUILTIN_UNSIGNED_INT);
        assert(type_table_get_canonical(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, alias_id)->type_id
        ) == alias_type->as.typedef_info.aliased_type);

        const TypeNode* node_alias_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, node_alias_id)->type_id
        );
        assert(node_alias_type != NULL && node_alias_type->kind == TYPE_TYPEDEF);
        const TypeNode* node_record_type = type_table_get(
            ir_get_type_table_const(ir),
            node_alias_type->as.typedef_info.aliased_type
        );
        assert(node_record_type != NULL && node_record_type->kind == TYPE_RECORD);
        assert(node_record_type->as.symbol_id == node_record_id);

        const TypeNode* anonymous_alias_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, anonymous_alias_id)->type_id
        );
        assert(anonymous_alias_type != NULL && anonymous_alias_type->kind == TYPE_TYPEDEF);
        const TypeNode* anonymous_record_type = type_table_get(
            ir_get_type_table_const(ir),
            anonymous_alias_type->as.typedef_info.aliased_type
        );
        assert(anonymous_record_type != NULL && anonymous_record_type->kind == TYPE_RECORD);
        const IREntity* anonymous_record = ir_get_entity_const(
            ir,
            (EntityID)anonymous_record_type->as.symbol_id
        );
        assert(anonymous_record != NULL && anonymous_record->type == IR_TYPE_STRUCT_DEF);

        EntityID id_field = find_entity_of_type(ir, "id", IR_TYPE_FIELD);
        assert(id_field != IR_INVALID_ID);
        assert(ir_get_entity(ir, id_field)->type_id == ir_get_entity(ir, alias_id)->type_id);

        const TypeNode* create_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, node_fn)->type_id
        );
        assert(create_type != NULL && create_type->kind == TYPE_FUNCTION);
        assert(create_type->as.function_info.param_count == 3);
        const TypeNode* return_type = type_table_get(
            ir_get_type_table_const(ir),
            create_type->as.function_info.return_type
        );
        assert(return_type != NULL && return_type->kind == TYPE_POINTER);
        assert(return_type->as.inner_type == ir_get_entity(ir, node_alias_id)->type_id);
        assert(create_type->as.function_info.params[0] == ir_get_entity(ir, alias_id)->type_id);
        assert_builtin_type(ir, create_type->as.function_info.params[1], BUILTIN_INT);
        assert_builtin_type(ir, create_type->as.function_info.params[2], BUILTIN_INT);

        EntityID pointer_array_id = find_entity_of_type(
            ir,
            "pointer_array",
            IR_TYPE_GLOBAL_VARIABLE
        );
        EntityID array_pointer_id = find_entity_of_type(
            ir,
            "array_pointer",
            IR_TYPE_GLOBAL_VARIABLE
        );
        assert(pointer_array_id != IR_INVALID_ID);
        assert(array_pointer_id != IR_INVALID_ID);
        const TypeNode* pointer_array_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, pointer_array_id)->type_id
        );
        assert(pointer_array_type != NULL && pointer_array_type->kind == TYPE_ARRAY);
        assert(pointer_array_type->as.array.size == 3);
        const TypeNode* array_element_type = type_table_get(
            ir_get_type_table_const(ir),
            pointer_array_type->as.array.elem
        );
        assert(array_element_type != NULL && array_element_type->kind == TYPE_POINTER);
        assert_builtin_type(ir, array_element_type->as.inner_type, BUILTIN_INT);

        const TypeNode* array_pointer_type = type_table_get(
            ir_get_type_table_const(ir),
            ir_get_entity(ir, array_pointer_id)->type_id
        );
        assert(array_pointer_type != NULL && array_pointer_type->kind == TYPE_POINTER);
        const TypeNode* pointed_array_type = type_table_get(
            ir_get_type_table_const(ir),
            array_pointer_type->as.inner_type
        );
        assert(pointed_array_type != NULL && pointed_array_type->kind == TYPE_ARRAY);
        assert(pointed_array_type->as.array.size == 3);
        assert_builtin_type(ir, pointed_array_type->as.array.elem, BUILTIN_INT);
        assert(ir_get_entity(ir, alias_id)->linkage == IR_LINKAGE_NONE);
        assert(ir_get_entity(ir, alias_id)->storage_class == IR_STORAGE_TYPEDEF);
        assert(ir_get_entity(ir, node_fn)->linkage == IR_LINKAGE_EXTERNAL);

        EntityID grid_cell_id = find_entity_of_type(ir, "GridCell", IR_TYPE_STRUCT_DEF);
        EntityID row_field = find_entity_of_type(ir, "row", IR_TYPE_FIELD);
        EntityID col_field = find_entity_of_type(ir, "col", IR_TYPE_FIELD);
        assert(grid_cell_id != IR_INVALID_ID);
        assert(row_field != IR_INVALID_ID && ir_get_entity(ir, row_field)->parent_id == grid_cell_id);
        assert(col_field != IR_INVALID_ID && ir_get_entity(ir, col_field)->parent_id == grid_cell_id);
        assert_builtin_type(ir, ir_get_entity(ir, row_field)->type_id, BUILTIN_INT);
        assert_builtin_type(ir, ir_get_entity(ir, col_field)->type_id, BUILTIN_INT);

        /* Verify inline union typedef extraction, static linkage, and call-site extraction */
        assert(file_include_table_is_scanned(ir_get_include_table_const(ir), file_id) == true);
        assert(file_include_table_count(ir_get_include_table_const(ir)) == 0);

        IR* call_ir = ir_create();
        assert(call_ir != NULL);
        FileID api_fid = ir_register_file(call_ir, "tests/fixtures/multifile_calls/include/api.h");
        FileID main_fid = ir_register_file(call_ir, "tests/fixtures/multifile_calls/src/main.c");
        assert(parse_c_treesitter_file(call_ir, api_fid, "tests/fixtures/multifile_calls/include/api.h") == 0);
        assert(parse_c_treesitter_file(call_ir, main_fid, "tests/fixtures/multifile_calls/src/main.c") == 0);

        const FileIncludeTable* call_inc = ir_get_include_table_const(call_ir);
        assert(file_include_table_is_scanned(call_inc, api_fid) == true);
        assert(file_include_table_is_scanned(call_inc, main_fid) == true);
        assert(file_include_table_count(call_inc) == 1);
        const FileIncludeEntry* inc_entry = file_include_table_get(call_inc, 1);
        assert(inc_entry != NULL);
        assert(inc_entry->source_file_id == main_fid);
        assert(inc_entry->target_file_id == api_fid);
        assert(inc_entry->kind == IR_INCLUDE_KIND_LOCAL);
        assert(inc_entry->resolution == IR_INCLUDE_RES_RESOLVED);

        EntityID payload_td = find_entity_of_type(call_ir, "Payload", IR_TYPE_TYPEDEF);
        assert(payload_td != IR_INVALID_ID);
        const TypeNode* payload_node = type_table_get(
            ir_get_type_table_const(call_ir),
            ir_get_entity(call_ir, payload_td)->type_id
        );
        assert(payload_node != NULL && payload_node->kind == TYPE_TYPEDEF);
        const TypeNode* payload_rec = type_table_get(
            ir_get_type_table_const(call_ir),
            payload_node->as.typedef_info.aliased_type
        );
        assert(payload_rec != NULL && payload_rec->kind == TYPE_RECORD);
        assert(ir_get_entity(call_ir, (EntityID)payload_rec->as.symbol_id)->type == IR_TYPE_UNION_DEF);

        EntityID helper_def = find_entity_of_type(call_ir, "helper", IR_TYPE_FUNCTION_DEF);
        assert(helper_def != IR_INVALID_ID);
        assert(ir_get_entity(call_ir, helper_def)->linkage == IR_LINKAGE_INTERNAL);
        assert(ir_get_entity(call_ir, helper_def)->storage_class == IR_STORAGE_STATIC);

        size_t compute_calls = 0;
        size_t helper_calls = 0;
        size_t audit_calls = 0;
        size_t hook_calls = 0;
        uint64_t first_compute_byte = 0;
        for (EntityID id = 1; id <= ir_entity_count(call_ir); id++) {
            const IREntity* e = ir_get_entity_const(call_ir, id);
            if (e == NULL || e->type != IR_TYPE_CALL_EXPR || e->name == NULL) continue;
            if (strcmp(e->name, "compute_work") == 0) {
                if (compute_calls == 0) first_compute_byte = e->source_range.start_byte;
                else assert(e->source_range.start_byte > first_compute_byte);
                compute_calls++;
            } else if (strcmp(e->name, "helper") == 0) {
                helper_calls++;
            } else if (strcmp(e->name, "external_audit_log") == 0) {
                audit_calls++;
            } else if (strcmp(e->name, "custom_hook") == 0) {
                hook_calls++;
            }
        }
        assert(compute_calls == 2);
        assert(helper_calls == 1);
        assert(audit_calls == 1);
        assert(hook_calls == 1);
        ir_destroy(call_ir);

        printf("All structures.c assertions passed!\n");
    }

    if (strstr(fixture_path, "control_flow.c") != NULL) {
        printf("\nRunning assertions for control_flow.c...\n");
        EntityID fn_id = find_entity_of_type(ir, "classify_and_accumulate", IR_TYPE_FUNCTION_DEF);
        assert(fn_id != IR_INVALID_ID);

        EntityID for_id = find_child_of_type(ir, fn_id, IR_TYPE_FOR_STMT);
        assert(for_id != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, for_id)->role == IR_ROLE_NONE);

        EntityID init_id = find_child_with_role(ir, for_id, IR_ROLE_INIT);
        EntityID cond_id = find_child_with_role(ir, for_id, IR_ROLE_CONDITION);
        EntityID upd_id  = find_child_with_role(ir, for_id, IR_ROLE_UPDATE);
        EntityID body_id = find_child_with_role(ir, for_id, IR_ROLE_BODY);
        assert(init_id != IR_INVALID_ID && cond_id != IR_INVALID_ID);
        assert(upd_id != IR_INVALID_ID && body_id != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, init_id)->type == IR_TYPE_VARIABLE);
        assert(strcmp(ir_get_entity_const(ir, init_id)->name, "i") == 0);
        assert(ir_get_entity_const(ir, cond_id)->type == IR_TYPE_BINARY_EXPR);
        assert(strcmp(ir_get_entity_const(ir, cond_id)->name, "<") == 0);
        assert(ir_get_entity_const(ir, upd_id)->type == IR_TYPE_UNARY_EXPR);
        assert(strcmp(ir_get_entity_const(ir, upd_id)->name, "++") == 0);
        assert(ir_get_entity_const(ir, body_id)->type == IR_TYPE_COMPOUND_STMT);

        EntityID current_var = ir_find_entity_by_name(ir, "current", body_id);
        assert(current_var != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, current_var)->role == IR_ROLE_NONE);

        EntityID outer_if = find_child_of_type(ir, body_id, IR_TYPE_IF_STMT);
        assert(outer_if != IR_INVALID_ID);
        EntityID outer_cond = find_child_with_role(ir, outer_if, IR_ROLE_CONDITION);
        EntityID outer_then = find_child_with_role(ir, outer_if, IR_ROLE_THEN);
        EntityID outer_else = find_child_with_role(ir, outer_if, IR_ROLE_ELSE);
        assert(outer_cond != IR_INVALID_ID && outer_then != IR_INVALID_ID && outer_else != IR_INVALID_ID);
        assert(strcmp(ir_get_entity_const(ir, outer_cond)->name, ">") == 0);
        assert(ir_get_entity_const(ir, outer_then)->type == IR_TYPE_COMPOUND_STMT);
        assert(find_child_of_type(ir, outer_then, IR_TYPE_ASSIGNMENT_EXPR) != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, outer_else)->type == IR_TYPE_IF_STMT);

        EntityID inner_then = find_child_with_role(ir, outer_else, IR_ROLE_THEN);
        EntityID inner_else = find_child_with_role(ir, outer_else, IR_ROLE_ELSE);
        assert(inner_then != IR_INVALID_ID && inner_else != IR_INVALID_ID);
        assert(find_child_of_type(ir, inner_then, IR_TYPE_CONTINUE_STMT) != IR_INVALID_ID);
        assert(find_child_of_type(ir, inner_else, IR_TYPE_ASSIGNMENT_EXPR) != IR_INVALID_ID);

        EntityID ret_id = find_child_of_type(ir, fn_id, IR_TYPE_RETURN_STMT);
        assert(ret_id != IR_INVALID_ID);
        EntityID ret_val = find_child_with_role(ir, ret_id, IR_ROLE_RETURN_VALUE);
        assert(ret_val != IR_INVALID_ID);
        assert(strcmp(ir_get_entity_const(ir, ret_val)->name, "total") == 0);

        /* Verify end-to-end CFG construction & continue -> for-update wiring on control_flow.c */
        CFG* fn_cfg = cfg_build_function(ir, fn_id);
        assert(fn_cfg != NULL);
        assert(fn_cfg->status == CFG_STATUS_COMPLETE);
        assert(cfg_validate(fn_cfg, ir, NULL) == 0);
        assert(cfg_has_unreturned_exit_path(fn_cfg) == false);
        EntityID cont_id = find_child_of_type(ir, inner_then, IR_TYPE_CONTINUE_STMT);
        BasicBlockID bb_cont = cfg_find_block_for_entity(fn_cfg, ir, cont_id);
        BasicBlockID bb_upd = cfg_find_block_for_entity(fn_cfg, ir, upd_id);
        assert(bb_cont != BB_INVALID_ID && bb_upd != BB_INVALID_ID);
        assert(cfg_block_get_successor(fn_cfg, bb_cont, 0, NULL) == bb_upd);

        DFG* fn_dfg = dfg_build_function(ir, fn_id, fn_cfg);
        assert(fn_dfg != NULL && fn_dfg->status == DFG_STATUS_COMPLETE);
        assert(dfg_validate(fn_dfg, ir, fn_cfg, NULL) == 0);
        size_t phi_nodes = 0;
        for (size_t k = 0; k < dfg_node_count(fn_dfg); k++) {
            if (dfg_get_node(fn_dfg, (DFGNodeID)(k + 1))->op == DFG_OP_PHI) {
                phi_nodes++;
            }
        }
        assert(phi_nodes >= 2);
        dfg_destroy(fn_dfg);
        cfg_destroy(fn_cfg);

        printf("All control_flow.c assertions passed!\n");
    }

    if (strstr(fixture_path, "jumps_and_loops.c") != NULL) {
        printf("\nRunning assertions for jumps_and_loops.c...\n");
        EntityID test_fn = find_entity_of_type(ir, "test_blocks", IR_TYPE_FUNCTION_DEF);
        assert(test_fn != IR_INVALID_ID);

        EntityID if_id = find_child_of_type(ir, test_fn, IR_TYPE_IF_STMT);
        assert(if_id != IR_INVALID_ID);
        EntityID then_blk = find_child_with_role(ir, if_id, IR_ROLE_THEN);
        EntityID else_blk = find_child_with_role(ir, if_id, IR_ROLE_ELSE);
        assert(then_blk != IR_INVALID_ID && else_blk != IR_INVALID_ID);

        EntityID first_dec = ir_get_first_child(ir, then_blk);
        assert(first_dec != IR_INVALID_ID && ir_get_entity_const(ir, first_dec)->type == IR_TYPE_UNARY_EXPR);
        assert(strcmp(ir_get_entity_const(ir, first_dec)->name, "--") == 0);
        EntityID second_dec = ir_get_next_sibling(ir, first_dec);
        assert(second_dec != IR_INVALID_ID && ir_get_entity_const(ir, second_dec)->type == IR_TYPE_UNARY_EXPR);
        assert(strcmp(ir_get_entity_const(ir, second_dec)->name, "--") == 0);
        assert(ir_get_next_sibling(ir, second_dec) == IR_INVALID_ID);

        EntityID after_if = ir_get_next_sibling(ir, if_id);
        assert(after_if != IR_INVALID_ID);
        assert(ir_get_entity_const(ir, after_if)->type == IR_TYPE_ASSIGNMENT_EXPR);
        assert(strcmp(ir_get_entity_const(ir, after_if)->name, "=") == 0);

        EntityID disp_fn = find_entity_of_type(ir, "dispatch_and_loop", IR_TYPE_FUNCTION_DEF);
        assert(disp_fn != IR_INVALID_ID);

        EntityID while_id = find_child_of_type(ir, disp_fn, IR_TYPE_WHILE_STMT);
        assert(while_id != IR_INVALID_ID);
        assert(find_child_with_role(ir, while_id, IR_ROLE_CONDITION) != IR_INVALID_ID);
        EntityID while_body = find_child_with_role(ir, while_id, IR_ROLE_BODY);
        assert(while_body != IR_INVALID_ID);
        EntityID while_if = find_child_of_type(ir, while_body, IR_TYPE_IF_STMT);
        assert(while_if != IR_INVALID_ID);
        assert(find_child_of_type(ir, find_child_with_role(ir, while_if, IR_ROLE_THEN), IR_TYPE_BREAK_STMT) != IR_INVALID_ID);

        EntityID do_id = find_child_of_type(ir, disp_fn, IR_TYPE_DO_WHILE_STMT);
        assert(do_id != IR_INVALID_ID);
        EntityID do_first = ir_get_first_child(ir, do_id);
        assert(do_first != IR_INVALID_ID && ir_get_entity_const(ir, do_first)->role == IR_ROLE_BODY);
        EntityID do_second = ir_get_next_sibling(ir, do_first);
        assert(do_second != IR_INVALID_ID && ir_get_entity_const(ir, do_second)->role == IR_ROLE_CONDITION);

        EntityID sparse_for = find_child_of_type(ir, disp_fn, IR_TYPE_FOR_STMT);
        assert(sparse_for != IR_INVALID_ID);
        assert(find_child_with_role(ir, sparse_for, IR_ROLE_INIT) == IR_INVALID_ID);
        assert(find_child_with_role(ir, sparse_for, IR_ROLE_UPDATE) == IR_INVALID_ID);
        assert(find_child_with_role(ir, sparse_for, IR_ROLE_CONDITION) != IR_INVALID_ID);
        assert(find_child_with_role(ir, sparse_for, IR_ROLE_BODY) != IR_INVALID_ID);

        EntityID sw_id = find_child_of_type(ir, disp_fn, IR_TYPE_SWITCH_STMT);
        assert(sw_id != IR_INVALID_ID);
        EntityID sw_cond = find_child_with_role(ir, sw_id, IR_ROLE_CONDITION);
        EntityID sw_body = find_child_with_role(ir, sw_id, IR_ROLE_BODY);
        assert(sw_cond != IR_INVALID_ID && strcmp(ir_get_entity_const(ir, sw_cond)->name, "mode") == 0);
        assert(sw_body != IR_INVALID_ID && ir_get_entity_const(ir, sw_body)->type == IR_TYPE_COMPOUND_STMT);

        size_t case_count = 0, default_count = 0, break_count = 0, goto_count = 0;
        for (EntityID c = ir_get_first_child(ir, sw_body); c != IR_INVALID_ID; c = ir_get_next_sibling(ir, c)) {
            const IREntity* ce = ir_get_entity_const(ir, c);
            if (ce->type == IR_TYPE_CASE_STMT) {
                case_count++;
                EntityID cv = find_child_with_role(ir, c, IR_ROLE_CASE_VALUE);
                assert(cv != IR_INVALID_ID && ir_get_entity_const(ir, cv)->type == IR_TYPE_LITERAL);
            } else if (ce->type == IR_TYPE_DEFAULT_STMT) {
                default_count++;
            } else if (ce->type == IR_TYPE_BREAK_STMT) {
                break_count++;
            } else if (ce->type == IR_TYPE_GOTO_STMT) {
                goto_count++;
                assert(ce->name != NULL && strcmp(ce->name, "fail_cleanup") == 0);
            }
        }
        assert(case_count == 2 && default_count == 1 && break_count == 1 && goto_count == 1);

        EntityID lbl_id = find_child_of_type(ir, disp_fn, IR_TYPE_LABEL_STMT);
        assert(lbl_id != IR_INVALID_ID);
        assert(strcmp(ir_get_entity_const(ir, lbl_id)->name, "fail_cleanup") == 0);
        EntityID lbl_body = find_child_with_role(ir, lbl_id, IR_ROLE_BODY);
        assert(lbl_body != IR_INVALID_ID && ir_get_entity_const(ir, lbl_body)->type == IR_TYPE_ASSIGNMENT_EXPR);

        /* Verify end-to-end CFG construction on test_blocks & dispatch_and_loop */
        CFGTable* cfgs = cfg_table_create();
        assert(cfgs != NULL);
        assert(cfg_table_build_from_ir(cfgs, ir) == 2);

        const CFG* tb_cfg = cfg_table_get_for_function(cfgs, test_fn);
        assert(tb_cfg != NULL && cfg_validate(tb_cfg, ir, NULL) == 0);
        assert(cfg_find_block_for_entity(tb_cfg, ir, first_dec) ==
               cfg_find_block_for_entity(tb_cfg, ir, second_dec));
        assert(cfg_find_block_for_entity(tb_cfg, ir, after_if) !=
               cfg_find_block_for_entity(tb_cfg, ir, first_dec));
        assert(cfg_has_unreturned_exit_path(tb_cfg) == true);

        const CFG* dl_cfg = cfg_table_get_for_function(cfgs, disp_fn);
        assert(dl_cfg != NULL && dl_cfg->status == CFG_STATUS_COMPLETE);
        CFGValidationResult dl_vres;
        assert(cfg_validate(dl_cfg, ir, &dl_vres) == 0);
        assert(dl_vres.unresolved_edge_count == 0);
        assert(dl_vres.unreachable_block_count == 0);
        assert(cfg_has_unreturned_exit_path(dl_cfg) == false);
        cfg_table_destroy(cfgs);

        printf("All jumps_and_loops.c assertions passed!\n");
    }

    ir_destroy(ir);
    return 0;
}
