#include <stdio.h>
#include <assert.h>
#include <string.h>

#include "ir.h"
#include "ir_ingestion.h"
#include "ir_reconcile.h"

static bool path_ends_with(const IR* ir, FileID file_id, const char* suffix) {
    const char* path = ir_get_file_path(ir, file_id);
    if (path == NULL || suffix == NULL) {
        return false;
    }
    size_t plen = strlen(path);
    size_t slen = strlen(suffix);
    return plen >= slen && strcmp(path + (plen - slen), suffix) == 0;
}

static EntityID find_entity_in_file(
    const IR* ir,
    const char* file_suffix,
    const char* name,
    IRType type
) {
    size_t count = ir_entity_count(ir);
    for (EntityID id = 1; id <= count; id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e == NULL || e->type != type || e->name == NULL) {
            continue;
        }
        if (strcmp(e->name, name) == 0 &&
            path_ends_with(ir, e->source_range.file_id, file_suffix)) {
            return id;
        }
    }
    return IR_INVALID_ID;
}

static size_t count_call_edges_to(const IREntity* caller, EntityID target_id) {
    if (caller == NULL) {
        return 0;
    }
    size_t matches = 0;
    for (size_t i = 0; i < caller->relations.count; i++) {
        if (caller->relations.data[i].kind == IR_EDGE_CALL &&
            caller->relations.data[i].target_id == target_id) {
            matches++;
        }
    }
    return matches;
}

static void test_incomplete_ingestion_is_not_reconciled(FrontendKind frontend) {
    IR* ir = ir_create();
    assert(ir != NULL);

    const char* excluded_directories[] = {"generated"};
    IRIngestionConfig config = ir_ingestion_default_config(frontend);
    config.excluded_directory_names = excluded_directories;
    config.excluded_directory_count = 1;

    IRIngestionReport report = {0};
    assert(ir_ingest_directory_report(
        ir,
        "tests/fixtures/ingestion_status",
        &config,
        &report
    ) == -1);
    assert(report.discovered_files == 3);
    assert(report.ingested_files == 2);
    assert(report.failed_files == 1);
    assert(!report.input_complete);
    assert(!report.postprocessing_complete);
    assert(!report.complete);
    assert(ir_file_count(ir) == 3);

    EntityID declaration = find_entity_in_file(
        ir,
        "api.h",
        "ingestion_status_linked",
        IR_TYPE_FUNCTION_DECL
    );
    EntityID definition = find_entity_in_file(
        ir,
        "linked.c",
        "ingestion_status_linked",
        IR_TYPE_FUNCTION_DEF
    );
    assert(declaration != IR_INVALID_ID && definition != IR_INVALID_ID);
    assert(ir_get_entity_const(ir, declaration)->definition_id == IR_INVALID_ID);
    assert(find_entity_in_file(
        ir,
        "ignored.c",
        "ingestion_status_ignored",
        IR_TYPE_FUNCTION_DEF
    ) == IR_INVALID_ID);

    ir_destroy(ir);
}

/*
 * 1. Preserve original multifile test scenarios:
 *    - Disabled auto_reconcile configuration + manual ir_reconcile_symbols(ir)
 *    - Default automatic reconciliation during ir_ingest_directory()
 */
static void test_legacy_and_auto_multifile(FrontendKind frontend) {
    /* A. Disabled auto_reconcile preserves pre-reconciliation inspection + manual pass */
    IR* manual_ir = ir_create();
    assert(manual_ir != NULL);

    IRIngestionConfig manual_cfg = ir_ingestion_default_config(frontend);
    manual_cfg.auto_reconcile = false;
    manual_cfg.auto_resolve_calls = false;

    int files_ingested = ir_ingest_directory_ex(manual_ir, "tests/fixtures/multifile", &manual_cfg);
    assert(files_ingested == 2);
    assert(ir_file_count(manual_ir) == 2);

    EntityID add_decl_id = find_entity_in_file(manual_ir, "math_utils.h", "add_numbers", IR_TYPE_FUNCTION_DECL);
    EntityID add_def_id  = find_entity_in_file(manual_ir, "math_utils.c", "add_numbers", IR_TYPE_FUNCTION_DEF);
    EntityID mul_decl_id = find_entity_in_file(manual_ir, "math_utils.h", "multiply_numbers", IR_TYPE_FUNCTION_DECL);
    EntityID mul_def_id  = find_entity_in_file(manual_ir, "math_utils.c", "multiply_numbers", IR_TYPE_FUNCTION_DEF);
    assert(add_decl_id != IR_INVALID_ID && add_def_id != IR_INVALID_ID);
    assert(mul_decl_id != IR_INVALID_ID && mul_def_id != IR_INVALID_ID);

    /* Before manual reconciliation, declarations have definition_id == IR_INVALID_ID */
    assert(ir_get_entity(manual_ir, add_decl_id)->definition_id == IR_INVALID_ID);
    assert(ir_get_entity(manual_ir, mul_decl_id)->definition_id == IR_INVALID_ID);

    int reconciled = ir_reconcile_symbols(manual_ir);
    assert(reconciled == 2);
    assert(ir_get_entity(manual_ir, add_def_id)->definition_id == add_def_id);
    assert(ir_get_entity(manual_ir, mul_def_id)->definition_id == mul_def_id);
    assert(ir_get_entity(manual_ir, add_decl_id)->definition_id == add_def_id);
    assert(ir_get_entity(manual_ir, mul_decl_id)->definition_id == mul_def_id);
    ir_destroy(manual_ir);

    /* B. Default ir_ingest_directory() reconciles symbols automatically */
    IR* auto_ir = ir_create();
    assert(auto_ir != NULL);
    assert(ir_ingest_directory(auto_ir, "tests/fixtures/multifile", frontend) == 2);

    add_decl_id = find_entity_in_file(auto_ir, "math_utils.h", "add_numbers", IR_TYPE_FUNCTION_DECL);
    add_def_id  = find_entity_in_file(auto_ir, "math_utils.c", "add_numbers", IR_TYPE_FUNCTION_DEF);
    mul_decl_id = find_entity_in_file(auto_ir, "math_utils.h", "multiply_numbers", IR_TYPE_FUNCTION_DECL);
    mul_def_id  = find_entity_in_file(auto_ir, "math_utils.c", "multiply_numbers", IR_TYPE_FUNCTION_DEF);
    assert(ir_get_entity(auto_ir, add_decl_id)->definition_id == add_def_id);
    assert(ir_get_entity(auto_ir, mul_decl_id)->definition_id == mul_def_id);
    ir_destroy(auto_ir);
}

/*
 * 2. Comprehensive multi-file TypeTable, static linkage isolation, cross-file call edges,
 *    and unresolved external/indirect call handling across both frontends.
 */
static void test_multifile_calls_and_linkage(FrontendKind frontend) {
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    IRIngestionConfig cfg = ir_ingestion_default_config(frontend);
    cfg.tu_table = tus;

    int ingested = ir_ingest_directory_ex(ir, "tests/fixtures/multifile_calls", &cfg);
    assert(ingested == 3);
    assert(ir_file_count(ir) == 3);
    assert(tu_table_count(tus) == 2); /* main.c and worker.c */

    /* Header-first ordering ensures api.h is FileID 1 */
    assert(path_ends_with(ir, 1, "api.h"));

    /* Syntactic #include dependencies: main.c -> api.h and worker.c -> api.h */
    const FileIncludeTable* inc_tbl = ir_get_include_table_const(ir);
    assert(file_include_table_scanned_file_count(inc_tbl) == 3);
    assert(file_include_table_count(inc_tbl) == 2);
    assert(file_include_table_get(inc_tbl, 1)->target_file_id == 1);
    assert(file_include_table_get(inc_tbl, 1)->resolution == IR_INCLUDE_RES_RESOLVED);
    assert(file_include_table_get(inc_tbl, 2)->target_file_id == 1);
    assert(file_include_table_get(inc_tbl, 2)->resolution == IR_INCLUDE_RES_RESOLVED);

    /* A. Cross-file TypeTable & canonical signature verification */
    EntityID workunit_td   = find_entity_in_file(ir, "api.h", "WorkUnit", IR_TYPE_TYPEDEF);
    EntityID payload_td    = find_entity_in_file(ir, "api.h", "Payload", IR_TYPE_TYPEDEF);
    EntityID compute_decl  = find_entity_in_file(ir, "api.h", "compute_work", IR_TYPE_FUNCTION_DECL);
    EntityID compute_def   = find_entity_in_file(ir, "worker.c", "compute_work", IR_TYPE_FUNCTION_DEF);
    EntityID local_payload = find_entity_in_file(ir, "worker.c", "p", IR_TYPE_VARIABLE);
    assert(workunit_td != IR_INVALID_ID && payload_td != IR_INVALID_ID);
    assert(compute_decl != IR_INVALID_ID && compute_def != IR_INVALID_ID);
    assert(local_payload != IR_INVALID_ID);

    const TypeTable* types = ir_get_type_table_const(ir);
    TypeID workunit_type = ir_get_entity_const(ir, workunit_td)->type_id;
    TypeID decl_fn_type  = ir_get_entity_const(ir, compute_decl)->type_id;
    TypeID def_fn_type   = ir_get_entity_const(ir, compute_def)->type_id;
    assert(workunit_type != TYPE_INVALID_ID);
    assert(decl_fn_type != TYPE_INVALID_ID && def_fn_type != TYPE_INVALID_ID);
    /* Declaration preserves WorkUnit TYPE_TYPEDEF while canonical function TypeID unwraps to int(int) */
    const TypeNode* decl_fn_node = type_table_get(types, decl_fn_type);
    assert(decl_fn_node != NULL && decl_fn_node->kind == TYPE_FUNCTION);
    assert(decl_fn_node->as.function_info.return_type == workunit_type);
    assert(type_table_get_canonical(types, decl_fn_type) != decl_fn_type);
    assert(type_table_get_canonical(types, decl_fn_type) == type_table_get_canonical(types, def_fn_type));

    /* Local variable `Payload p;` in worker.c preserves api.h's TYPE_TYPEDEF identity */
    assert(ir_get_entity_const(ir, local_payload)->type_id == ir_get_entity_const(ir, payload_td)->type_id);

    /* B. External vs. internal (`static`) symbol reconciliation */
    assert(ir_get_entity_const(ir, compute_decl)->definition_id == compute_def);

    EntityID extern_counter_decl = find_entity_in_file(ir, "api.h", "g_job_counter", IR_TYPE_GLOBAL_VARIABLE);
    EntityID counter_def         = find_entity_in_file(ir, "worker.c", "g_job_counter", IR_TYPE_GLOBAL_VARIABLE);
    assert(extern_counter_decl != IR_INVALID_ID && counter_def != IR_INVALID_ID);
    assert(ir_get_entity_const(ir, extern_counter_decl)->definition_id == counter_def);

    EntityID worker_helper_decl = find_entity_in_file(ir, "worker.c", "helper", IR_TYPE_FUNCTION_DECL);
    EntityID worker_helper_def  = find_entity_in_file(ir, "worker.c", "helper", IR_TYPE_FUNCTION_DEF);
    EntityID main_helper_def    = find_entity_in_file(ir, "main.c", "helper", IR_TYPE_FUNCTION_DEF);
    EntityID worker_priv_def    = find_entity_in_file(ir, "worker.c", "worker_private_only", IR_TYPE_FUNCTION_DEF);
    assert(worker_helper_decl != IR_INVALID_ID);
    assert(worker_helper_def != IR_INVALID_ID && main_helper_def != IR_INVALID_ID);
    assert(worker_helper_def != main_helper_def);
    assert(ir_get_entity_const(ir, worker_helper_def)->linkage == IR_LINKAGE_INTERNAL);
    assert(ir_get_entity_const(ir, main_helper_def)->linkage == IR_LINKAGE_INTERNAL);
    /* worker.c's static forward declaration binds strictly to worker.c's static definition */
    assert(ir_get_entity_const(ir, worker_helper_decl)->definition_id == worker_helper_def);

    /* Unresolved external prototype has no definition and no synthetic definition was invented */
    EntityID audit_decl = find_entity_in_file(ir, "api.h", "external_audit_log", IR_TYPE_FUNCTION_DECL);
    assert(audit_decl != IR_INVALID_ID);
    assert(ir_get_entity_const(ir, audit_decl)->definition_id == IR_INVALID_ID);
    for (EntityID id = 1; id <= ir_entity_count(ir); id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e != NULL && e->type == IR_TYPE_FUNCTION_DEF && e->name != NULL) {
            assert(strcmp(e->name, "external_audit_log") != 0);
        }
    }

    /* C. Call-site resolution & IR_EDGE_CALL verification */
    const IREntity* compute_ent = ir_get_entity_const(ir, compute_def);
    assert(compute_ent->relations.count == 2);
    assert(count_call_edges_to(compute_ent, worker_helper_def) == 1);
    assert(count_call_edges_to(compute_ent, worker_priv_def) == 1);
    assert(count_call_edges_to(compute_ent, main_helper_def) == 0);

    EntityID run_pipeline_id = find_entity_in_file(ir, "main.c", "run_pipeline", IR_TYPE_FUNCTION_DEF);
    assert(run_pipeline_id != IR_INVALID_ID);
    const IREntity* pipeline_ent = ir_get_entity_const(ir, run_pipeline_id);

    /* run_pipeline calls main.c::helper once and worker.c::compute_work twice;
     * custom_hook (function-pointer parameter) and external_audit_log (unresolved) emit 0 edges */
    assert(pipeline_ent->relations.count == 3);
    assert(count_call_edges_to(pipeline_ent, main_helper_def) == 1);
    assert(count_call_edges_to(pipeline_ent, worker_helper_def) == 0);
    assert(count_call_edges_to(pipeline_ent, compute_def) == 2);

    /* Verify the two compute_work call edges preserve distinct source ranges */
    uint64_t range_starts[2] = {0, 0};
    size_t seen_compute_edges = 0;
    for (size_t i = 0; i < pipeline_ent->relations.count; i++) {
        const IREdge* edge = &pipeline_ent->relations.data[i];
        assert(edge->kind == IR_EDGE_CALL);
        assert(edge->source_id == run_pipeline_id);
        if (edge->target_id == compute_def) {
            range_starts[seen_compute_edges++] = edge->source_range.start_byte;
        }
    }
    assert(seen_compute_edges == 2);
    assert(range_starts[0] > 0 && range_starts[1] > range_starts[0]);

    /* Verify unresolved external call occurrence is preserved in IR with definition_id == IR_INVALID_ID */
    EntityID audit_call_id = find_entity_in_file(ir, "main.c", "external_audit_log", IR_TYPE_CALL_EXPR);
    assert(audit_call_id != IR_INVALID_ID);
    const IREntity* audit_call = ir_get_entity_const(ir, audit_call_id);
    assert(audit_call->definition_id == IR_INVALID_ID);
    assert(audit_call->source_range.end_byte > audit_call->source_range.start_byte);

    tu_table_destroy(tus);
    ir_destroy(ir);

    /* D. Verify disabling auto_resolve_calls suppresses edge emission until requested */
    IR* no_calls_ir = ir_create();
    assert(no_calls_ir != NULL);
    IRIngestionConfig no_calls_cfg = ir_ingestion_default_config(frontend);
    no_calls_cfg.auto_resolve_calls = false;
    assert(ir_ingest_directory_ex(no_calls_ir, "tests/fixtures/multifile_calls", &no_calls_cfg) == 3);

    EntityID nc_pipeline = find_entity_in_file(no_calls_ir, "main.c", "run_pipeline", IR_TYPE_FUNCTION_DEF);
    assert(nc_pipeline != IR_INVALID_ID);
    assert(ir_get_entity_const(no_calls_ir, nc_pipeline)->relations.count == 0);
    assert(ir_resolve_calls(no_calls_ir, NULL) == 5);
    assert(ir_get_entity_const(no_calls_ir, nc_pipeline)->relations.count == 3);
    ir_destroy(no_calls_ir);
}

int main(void) {
    printf("Running multi-file ingestion, reconciliation & call-resolution tests...\n");

    printf("  -> Verifying FRONTEND_CLANG...\n");
    test_legacy_and_auto_multifile(FRONTEND_CLANG);
    test_multifile_calls_and_linkage(FRONTEND_CLANG);
    test_incomplete_ingestion_is_not_reconciled(FRONTEND_CLANG);

#ifdef IMUS_NO_TREESITTER
    printf("  -> Skipping FRONTEND_TREE_SITTER (Tree-sitter libraries not installed on host).\n");
#else
    printf("  -> Verifying FRONTEND_TREE_SITTER...\n");
    test_legacy_and_auto_multifile(FRONTEND_TREE_SITTER);
    test_multifile_calls_and_linkage(FRONTEND_TREE_SITTER);
    test_incomplete_ingestion_is_not_reconciled(FRONTEND_TREE_SITTER);
#endif

    printf("Multi-file ingestion, reconciliation & call-resolution tests passed for all frontends!\n");
    return 0;
}
