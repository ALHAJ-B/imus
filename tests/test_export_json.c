#include "ir.h"
#include "ir_reconcile.h"
#include "translation/translation_unit.h"
#include "cfg/cfg.h"
#include "dfg/dfg.h"
#include "export/analysis_json.h"
#include "pdg.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static SourceRange mk_range(FileID fid, uint32_t line, uint64_t byte_pos) {
    SourceRange r = {
        .file_id = fid,
        .start_byte = byte_pos,
        .end_byte = byte_pos + 8,
        .start_line = line,
        .start_col = 1,
        .end_line = line,
        .end_col = 9
    };
    return r;
}

static void read_stream_to_buf(FILE* fp, char* buf, size_t cap) {
    rewind(fp);
    size_t n = fread(buf, 1, cap - 1, fp);
    buf[n] = '\0';
}

static void test_file_include_table_and_resolution(void) {
    IR* ir = ir_create();
    assert(ir != NULL);
    FileIncludeTable* inc = ir_get_include_table(ir);
    assert(inc != NULL);

    /* Before any frontend scan: 0 scanned files -> UNKNOWN (not scanned) */
    assert(file_include_table_scanned_file_count(inc) == 0);
    assert(file_include_table_count(inc) == 0);
    assert(file_include_table_get(inc, INCLUDE_INVALID_ID) == NULL);

    FileID f_hdr  = ir_register_file(ir, "proj/include/api.h");
    FileID f_util = ir_register_file(ir, "proj/src/core/util.h");
    FileID f_src  = ir_register_file(ir, "proj/src/core/worker.c");
    FileID f_leaf = ir_register_file(ir, "proj/src/leaf.c");

    /* Scanned file with 0 includes -> NONE (is_scanned == true, 0 entries) */
    assert(file_include_table_mark_scanned(inc, f_leaf) == 0);
    assert(file_include_table_is_scanned(inc, f_leaf) == true);
    assert(file_include_table_is_scanned(inc, f_hdr) == false);

    /* Relative local include: proj/src/core/worker.c -> "util.h" */
    IncludeID i1 = file_include_table_add(
        inc, f_src, IR_INCLUDE_KIND_LOCAL, "util.h", NULL,
        IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_src, 1, 0)
    );
    /* Parent-traversal include: proj/src/core/worker.c -> "../../include/api.h" */
    IncludeID i2 = file_include_table_add(
        inc, f_src, IR_INCLUDE_KIND_LOCAL, "../../include/api.h", NULL,
        IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_src, 2, 20)
    );
    /* System include: <stdio.h> -> EXTERNAL_SYSTEM */
    IncludeID i3 = file_include_table_add(
        inc, f_src, IR_INCLUDE_KIND_SYSTEM, "stdio.h", NULL,
        IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_src, 3, 50)
    );
    /* Missing local include: "missing_header.h" -> UNRESOLVED */
    IncludeID i4 = file_include_table_add(
        inc, f_src, IR_INCLUDE_KIND_LOCAL, "missing_header.h", NULL,
        IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_src, 4, 75)
    );
    /* -I flag include: "api.h" via -Iproj/include */
    IncludeID i5 = file_include_table_add(
        inc, f_util, IR_INCLUDE_KIND_LOCAL, "api.h", NULL,
        IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_util, 1, 0)
    );
    assert(i1 == 1 && i2 == 2 && i3 == 3 && i4 == 4 && i5 == 5);

    const char* clang_args[] = { "-Iproj/include", "-std=c11" };
    int resolved = file_include_table_resolve(inc, ir, "proj", clang_args, 2);
    assert(resolved == 3);

    assert(file_include_table_get(inc, i1)->target_file_id == f_util);
    assert(file_include_table_get(inc, i1)->resolution == IR_INCLUDE_RES_RESOLVED);
    assert(file_include_table_get(inc, i2)->target_file_id == f_hdr);
    assert(file_include_table_get(inc, i2)->resolution == IR_INCLUDE_RES_RESOLVED);
    assert(file_include_table_get(inc, i3)->target_file_id == IR_INVALID_FILE_ID);
    assert(file_include_table_get(inc, i3)->resolution == IR_INCLUDE_RES_EXTERNAL_SYSTEM);
    assert(file_include_table_get(inc, i4)->target_file_id == IR_INVALID_FILE_ID);
    assert(file_include_table_get(inc, i4)->resolution == IR_INCLUDE_RES_UNRESOLVED);
    assert(file_include_table_get(inc, i5)->target_file_id == f_hdr);
    assert(file_include_table_get(inc, i5)->resolution == IR_INCLUDE_RES_RESOLVED);

    ir_destroy(ir);
}

static void test_ir_format_type(void) {
    IR* ir = ir_create();
    FileID fid = ir_register_file(ir, "types.h");
    TypeTable* tt = ir_get_type_table(ir);

    EntityID st_node = ir_add_entity(ir, IR_TYPE_STRUCT_DEF, "Node", IR_INVALID_ID, mk_range(fid, 1, 0), IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID td_u32  = ir_add_entity(ir, IR_TYPE_TYPEDEF, "u32", IR_INVALID_ID, mk_range(fid, 2, 10), IR_PROV_CLANG, IR_STATUS_VALID);

    TypeID t_uint = type_table_intern_builtin(tt, BUILTIN_UNSIGNED_INT);
    TypeID t_int  = type_table_intern_builtin(tt, BUILTIN_INT);
    TypeID t_u32  = type_table_intern_typedef(tt, td_u32, t_uint);
    TypeID t_rec  = type_table_intern_record(tt, st_node);
    TypeID t_rec_ptr = type_table_intern_pointer(tt, t_rec);
    TypeID t_arr_of_ptr = type_table_intern_array(tt, type_table_intern_pointer(tt, t_int), 3);
    TypeID t_ptr_to_arr = type_table_intern_pointer(tt, type_table_intern_array(tt, t_int, 3));
    TypeID fn_params[2] = { t_u32, t_int };
    TypeID t_fn = type_table_intern_function(tt, t_rec_ptr, fn_params, 2);
    TypeID t_fn_ptr = type_table_intern_pointer(tt, t_fn);

    char buf[256];
    assert(ir_format_type(ir, TYPE_INVALID_ID, buf, sizeof(buf)) == 0 && buf[0] == '\0');
    assert(ir_format_type(ir, t_u32, buf, sizeof(buf)) > 0 && strcmp(buf, "u32") == 0);
    assert(ir_format_type(ir, t_arr_of_ptr, buf, sizeof(buf)) > 0 && strcmp(buf, "int*[3]") == 0);
    assert(ir_format_type(ir, t_ptr_to_arr, buf, sizeof(buf)) > 0 && strcmp(buf, "int (*)[3]") == 0);
    assert(ir_format_type(ir, t_fn, buf, sizeof(buf)) > 0 && strcmp(buf, "struct Node*(u32, int)") == 0);
    assert(ir_format_type(ir, type_table_get_canonical(tt, t_fn), buf, sizeof(buf)) > 0 &&
           strcmp(buf, "struct Node*(unsigned int, int)") == 0);
    assert(ir_format_type(ir, t_fn_ptr, buf, sizeof(buf)) > 0 &&
           strcmp(buf, "struct Node* (*)(u32, int)") == 0);

    ir_destroy(ir);
}

static void test_two_tier_project_and_partial_function_exports(void) {
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    TypeTable* tt = ir_get_type_table(ir);
    TypeID t_int = type_table_intern_builtin(tt, BUILTIN_INT);

    FileID f_api = ir_register_file(ir, "repo/include/api.h");
    FileID f_src = ir_register_file(ir, "repo/src/engine.c");
    TranslationUnitID tu = tu_table_register(tus, f_src, IR_PROV_CLANG, NULL, 0);

    EntityID tu_api = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "repo/include/api.h", IR_INVALID_ID, mk_range(f_api, 1, 0), IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID tu_src = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "repo/src/engine.c", IR_INVALID_ID, mk_range(f_src, 1, 0), IR_PROV_CLANG, IR_STATUS_VALID);

    /* Record #include "api.h" from engine.c -> api.h */
    FileIncludeTable* inc = ir_get_include_table(ir);
    file_include_table_mark_scanned(inc, f_api);
    file_include_table_add(inc, f_src, IR_INCLUDE_KIND_LOCAL, "../include/api.h", NULL, IR_INVALID_FILE_ID, IR_INCLUDE_RES_UNRESOLVED, mk_range(f_src, 1, 0));
    assert(file_include_table_resolve(inc, ir, "repo", NULL, 0) == 1);

    /* api.h: struct Config { int limit; }; extern int g_total; int step(int x); void ext_hook(int x); */
    EntityID st_cfg = ir_add_entity(ir, IR_TYPE_STRUCT_DEF, "Config", tu_api, mk_range(f_api, 3, 10), IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID fld_lim = ir_add_entity(ir, IR_TYPE_FIELD, "limit", st_cfg, mk_range(f_api, 4, 20), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_type_id(ir, fld_lim, t_int);
    TypeID t_cfg = type_table_intern_record(tt, st_cfg);
    TypeID t_fn = type_table_intern_function(tt, t_int, &t_cfg, 1);

    EntityID g_decl = ir_add_entity(ir, IR_TYPE_GLOBAL_VARIABLE, "g_total", tu_api, mk_range(f_api, 6, 40), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_linkage(ir, g_decl, IR_LINKAGE_EXTERNAL);
    ir_set_entity_storage_class(ir, g_decl, IR_STORAGE_EXTERN);
    ir_set_entity_type_id(ir, g_decl, t_int);

    EntityID fn_decl = ir_add_entity(ir, IR_TYPE_FUNCTION_DECL, "step", tu_api, mk_range(f_api, 7, 60), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_linkage(ir, fn_decl, IR_LINKAGE_EXTERNAL);
    ir_set_entity_type_id(ir, fn_decl, t_fn);

    EntityID unres_decl = ir_add_entity(ir, IR_TYPE_FUNCTION_DECL, "ext_hook", tu_api, mk_range(f_api, 8, 80), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_linkage(ir, unres_decl, IR_LINKAGE_EXTERNAL);

    /* engine.c: int g_total = 0; int step(struct Config c) { g_total = 1; ext_hook(1); goto missing_lbl; return g_total; } */
    EntityID g_def = ir_add_entity(ir, IR_TYPE_GLOBAL_VARIABLE, "g_total", tu_src, mk_range(f_src, 3, 20), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_linkage(ir, g_def, IR_LINKAGE_EXTERNAL);
    ir_set_entity_storage_class(ir, g_def, IR_STORAGE_NONE);
    ir_set_entity_type_id(ir, g_def, t_int);
    tu_table_add_entity(tus, tu, g_def);

    EntityID fn_def = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "step", tu_src, mk_range(f_src, 5, 40), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_linkage(ir, fn_def, IR_LINKAGE_EXTERNAL);
    ir_set_entity_type_id(ir, fn_def, t_fn);
    tu_table_add_entity(tus, tu, fn_def);

    EntityID param_c = ir_add_entity(ir, IR_TYPE_PARAMETER, "c", fn_def, mk_range(f_src, 5, 50), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_type_id(ir, param_c, t_cfg);
    tu_table_add_entity(tus, tu, param_c);

    EntityID assign_g = ir_add_entity(ir, IR_TYPE_ASSIGNMENT_EXPR, "=", fn_def, mk_range(f_src, 6, 70), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_role(ir, assign_g, IR_ROLE_NONE);
    EntityID ref_g1 = ir_add_entity(ir, IR_TYPE_REFERENCE_EXPR, "g_total", assign_g, mk_range(f_src, 6, 70), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_role(ir, ref_g1, IR_ROLE_LHS);
    EntityID lit_1 = ir_add_entity(ir, IR_TYPE_LITERAL, "1", assign_g, mk_range(f_src, 6, 80), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_role(ir, lit_1, IR_ROLE_RHS);

    EntityID call_ext = ir_add_entity(ir, IR_TYPE_CALL_EXPR, "ext_hook", fn_def, mk_range(f_src, 7, 90), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_role(ir, call_ext, IR_ROLE_NONE);

    EntityID bad_goto = ir_add_entity(ir, IR_TYPE_GOTO_STMT, "missing_lbl", fn_def, mk_range(f_src, 8, 110), IR_PROV_CLANG, IR_STATUS_VALID);
    ir_set_entity_role(ir, bad_goto, IR_ROLE_NONE);

    tu_table_add_entity(tus, tu, assign_g);
    tu_table_add_entity(tus, tu, ref_g1);
    tu_table_add_entity(tus, tu, call_ext);
    tu_table_add_entity(tus, tu, bad_goto);

    IRReconcileConfig rcfg = ir_reconcile_default_config();
    assert(ir_reconcile_symbols_ex(ir, tus, &rcfg) == 2);
    assert(ir_resolve_calls(ir, tus) == 0);
    assert(ir_resolve_references(ir, tus) >= 1);

    CFGTable* cfgs = cfg_table_create();
    DFGTable* dfgs = dfg_table_create();
    assert(cfg_table_build_from_ir(cfgs, ir) == 1);
    assert(dfg_table_build_from_ir(dfgs, ir, cfgs) == 1);
    const CFG* step_cfg = cfg_table_get_for_function(cfgs, fn_def);
    const DFG* step_dfg = dfg_table_get_for_function(dfgs, fn_def);
    PDG* step_pdg = pdg_build_function(ir, step_cfg, step_dfg);
    assert(step_cfg != NULL && step_dfg != NULL && step_pdg != NULL);

    /* 1. Verify L1 CFG-only function bundle succeeds WITHOUT DFG or PDG, and emits CFG_UNRESOLVED sink */
    char json_buf[32768];
    FILE* tmp = tmpfile();
    assert(tmp != NULL);
    assert(analysis_write_function_bundle_json(tmp, ir, fn_def, step_cfg, NULL, NULL) == 0);
    read_stream_to_buf(tmp, json_buf, sizeof(json_buf));
    fclose(tmp);
    assert(strstr(json_buf, "\"CFG\":") != NULL);
    assert(strstr(json_buf, "\"DFG\":") == NULL);
    assert(strstr(json_buf, "\"PDG\":") == NULL);
    assert(strstr(json_buf, "\"CFG_UNRESOLVED\"") != NULL);
    assert(strstr(json_buf, "\"dfg_status\":\"UNANALYZED\"") != NULL);

    /* 2. Verify Project Index JSON includes modules, includes, TYPE_REF, DECLARES, GLOBAL_REF, UNRESOLVED_CALL */
    AnalysisExportOptions opts = analysis_export_default_options();
    opts.project_root = "repo";
    opts.analysis_level = "L3";
    const PDG* pdg_list[1] = { step_pdg };

    tmp = tmpfile();
    assert(tmp != NULL);
    assert(analysis_write_project_index_json(tmp, ir, tus, cfgs, dfgs, pdg_list, 1, &opts) == 0);
    read_stream_to_buf(tmp, json_buf, sizeof(json_buf));
    fclose(tmp);

    assert(strstr(json_buf, "\"graph_kind\":\"PROJECT_INDEX\"") != NULL);
    assert(strstr(json_buf, "\"includes_extracted\":true") != NULL);
    assert(strstr(json_buf, "\"rel_path\":\"include/api.h\"") != NULL);
    assert(strstr(json_buf, "\"rel_path\":\"src/engine.c\"") != NULL);
    assert(strstr(json_buf, "\"path\":\"include\"") != NULL);
    assert(strstr(json_buf, "\"path\":\"src\"") != NULL);
    assert(strstr(json_buf, "\"kind\":\"DECLARES\"") != NULL);
    assert(strstr(json_buf, "\"kind\":\"TYPE_REF\"") != NULL);
    assert(strstr(json_buf, "\"kind\":\"GLOBAL_REF\"") != NULL);
    assert(strstr(json_buf, "\"kind\":\"UNRESOLVED_CALL\"") != NULL);
    assert(strstr(json_buf, "\"kind\":\"INCLUDE\"") != NULL);
    assert(strstr(json_buf, "\"available_graphs\":[\"CFG\",\"DFG\",\"PDG\"]") != NULL);

    pdg_destroy(step_pdg);
    dfg_table_destroy(dfgs);
    cfg_table_destroy(cfgs);
    tu_table_destroy(tus);
    ir_destroy(ir);
}

int main(void) {
    printf("=== Running File-Include, Type Formatting & Two-Tier JSON Export Tests ===\n");
    test_file_include_table_and_resolution();
    test_ir_format_type();
    test_two_tier_project_and_partial_function_exports();
    printf("All Export & Include unit tests PASSED!\n");
    return 0;
}
