#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../include/ir.h"
#include "../include/ir_ingestion.h"
#include "../include/ir_reconcile.h"
#include "../include/export/analysis_json.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static void ensure_dir(const char* path) {
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        perror(path);
        exit(1);
    }
}

static void write_text_file(const char* path, const char* content) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        perror(path);
        exit(1);
    }
    fputs(content, f);
    fclose(f);
}

static void make_temp_workspace(int test_id, char* out, size_t out_sz) {
    snprintf(out, out_sz, "/tmp/imus_multi_repo_t%d_%ld", test_id, (long)getpid());
    ensure_dir(out);
}

static void make_repo_dir(const char* root, const char* name, char* out_dir, size_t out_sz) {
    snprintf(out_dir, out_sz, "%s/%s", root, name);
    ensure_dir(out_dir);
    char git_dir[PATH_MAX];
    snprintf(git_dir, sizeof(git_dir), "%s/.git", out_dir);
    ensure_dir(git_dir);
}

static const IREntity* find_entity_in_path_substr(
    const IR* ir,
    IRType type,
    const char* name,
    const char* path_substr
) {
    size_t n = ir_entity_count(ir);
    for (EntityID id = 1; id <= (EntityID)n; id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e == NULL || e->type != type) continue;
        if (name != NULL && (e->name == NULL || strcmp(e->name, name) != 0)) continue;
        const char* fp = ir_get_file_path(ir, e->source_range.file_id);
        if (fp != NULL && strstr(fp, path_substr) != NULL) {
            return e;
        }
    }
    return NULL;
}

static bool has_call_edge_to_path(const IR* ir, const IREntity* caller, const char* target_substr) {
    if (caller == NULL) return false;
    for (size_t i = 0; i < caller->relations.count; i++) {
        const IREdge* edge = &caller->relations.data[i];
        if (edge->kind != IR_EDGE_CALL) continue;
        const IREntity* target = ir_get_entity_const(ir, edge->target_id);
        if (target == NULL) continue;
        const char* fp = ir_get_file_path(ir, target->source_range.file_id);
        if (fp != NULL && strstr(fp, target_substr) != NULL) {
            return true;
        }
    }
    return false;
}

static void rm_rf_temp(const char* root) {
    /* Only remove paths we created under /tmp/imus_multi_repo_ */
    if (strncmp(root, "/tmp/imus_multi_repo_", 21) != 0) {
        return;
    }
    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
    int rc = system(cmd);
    (void)rc;
}

/*
 * Test 1: Three independent repositories with colliding symbol names.
 * - repo_a defines shared_fn() and shared_var
 * - repo_b declares/calls shared_fn() and references shared_var (no include of repo_a/repo_c)
 * - repo_c defines another shared_fn() and shared_var
 * Verify repo_b NEVER binds to repo_a or repo_c.
 */
static void test_three_repo_collision(void) {
    printf("  [1/6] Testing 3-repository symbol collision isolation...\n");
    char root[PATH_MAX];
    make_temp_workspace(1, root, sizeof(root));

    char ra[PATH_MAX], rb[PATH_MAX], rc[PATH_MAX], fp[PATH_MAX];
    make_repo_dir(root, "repo_a", ra, sizeof(ra));
    make_repo_dir(root, "repo_b", rb, sizeof(rb));
    make_repo_dir(root, "repo_c", rc, sizeof(rc));

    snprintf(fp, sizeof(fp), "%s/a.c", ra);
    write_text_file(fp, "int shared_var = 10;\nint shared_fn(int x) { return x + shared_var; }\n");

    snprintf(fp, sizeof(fp), "%s/b.c", rb);
    write_text_file(fp,
        "extern int shared_var;\n"
        "extern int shared_fn(int x);\n"
        "int b_entry(void) { return shared_fn(shared_var); }\n"
    );

    snprintf(fp, sizeof(fp), "%s/c.c", rc);
    write_text_file(fp, "int shared_var = 20;\nint shared_fn(int x) { return x * shared_var; }\n");

    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    IRIngestionConfig cfg = ir_ingestion_default_config(FRONTEND_CLANG);
    cfg.tu_table = tus;
    IRIngestionReport rep = {0};
    int ingested = ir_ingest_directory_report(ir, root, &cfg, &rep);
    assert(ingested == 3);
    assert(rep.complete);

    const IREntity* a_def = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "shared_fn", "repo_a/a.c");
    const IREntity* b_decl = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DECL, "shared_fn", "repo_b/b.c");
    const IREntity* b_entry = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "b_entry", "repo_b/b.c");
    const IREntity* b_call = find_entity_in_path_substr(ir, IR_TYPE_CALL_EXPR, "shared_fn", "repo_b/b.c");
    const IREntity* b_var_decl = find_entity_in_path_substr(ir, IR_TYPE_GLOBAL_VARIABLE, "shared_var", "repo_b/b.c");
    const IREntity* c_def = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "shared_fn", "repo_c/c.c");

    assert(a_def != NULL && b_decl != NULL && b_entry != NULL && b_call != NULL && b_var_decl != NULL && c_def != NULL);

    RepoID repo_a = ir_get_file_repo_id(ir, a_def->source_range.file_id);
    RepoID repo_b = ir_get_file_repo_id(ir, b_entry->source_range.file_id);
    RepoID repo_c = ir_get_file_repo_id(ir, c_def->source_range.file_id);
    assert(repo_a != repo_b && repo_b != repo_c && repo_a != repo_c);

    assert(b_decl->definition_id == IR_INVALID_ID);
    assert(b_decl->resolution_state == RES_EXTERNAL);
    assert(b_var_decl->definition_id == IR_INVALID_ID);
    assert(b_var_decl->resolution_state == RES_EXTERNAL);
    assert(b_call->definition_id == IR_INVALID_ID);
    assert(b_call->resolution_state == RES_EXTERNAL);
    assert(!has_call_edge_to_path(ir, b_entry, "repo_a"));
    assert(!has_call_edge_to_path(ir, b_entry, "repo_c"));

    tu_table_destroy(tus);
    ir_destroy(ir);
    rm_rf_temp(root);
}

/*
 * Test 2: Bundled libc shim isolation (reproduces IMUS -> sqlite/ext/wasm & redis -> sqlite).
 * - repo_a calls strcmp() (from system <string.h>) and calls unique external fn wasm_pow()
 * - repo_b has a bundled wasm/string.h declaring strcmp() and wasm/math.c defining wasm_pow()
 * Verify 0 cross-repo CALL edges and 0 cross-repo UNRESOLVED_CALL targets in exported JSON.
 */
static void test_bundled_libc_shim_isolation(void) {
    printf("  [2/6] Testing bundled libc shim isolation (IR + JSON export)...\n");
    char root[PATH_MAX];
    make_temp_workspace(2, root, sizeof(root));

    char ra[PATH_MAX], rb[PATH_MAX], wasm_dir[PATH_MAX], fp[PATH_MAX];
    make_repo_dir(root, "repo_a", ra, sizeof(ra));
    make_repo_dir(root, "repo_b", rb, sizeof(rb));
    snprintf(wasm_dir, sizeof(wasm_dir), "%s/wasm", rb);
    ensure_dir(wasm_dir);

    snprintf(fp, sizeof(fp), "%s/app.c", ra);
    write_text_file(fp,
        "#include <string.h>\n"
        "int app_check(const char* a, const char* b) {\n"
        "    return strcmp(a, b);\n"
        "}\n"
    );

    snprintf(fp, sizeof(fp), "%s/string.h", wasm_dir);
    write_text_file(fp, "int strcmp(const char* s1, const char* s2);\n");

    snprintf(fp, sizeof(fp), "%s/math.c", wasm_dir);
    write_text_file(fp, "int wasm_pow(int x) { return x * x; }\n");

    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    IRIngestionConfig cfg = ir_ingestion_default_config(FRONTEND_CLANG);
    cfg.tu_table = tus;
    IRIngestionReport rep = {0};
    int ingested = ir_ingest_directory_report(ir, root, &cfg, &rep);
    assert(ingested == 3);
    assert(rep.complete);

    /* Export project.analysis.json and verify strcmp UNRESOLVED_CALL has target_id:null and file_edges is empty */
    char json_path[PATH_MAX];
    snprintf(json_path, sizeof(json_path), "%s/project.analysis.json", root);
    FILE* out = fopen(json_path, "wb");
    assert(out != NULL);
    AnalysisExportOptions opts = analysis_export_default_options();
    opts.project_root = root;
    opts.symbols_reconciled = true;
    opts.calls_resolved = true;
    assert(analysis_write_project_index_json(out, ir, tus, NULL, NULL, NULL, 0, &opts) == 0);
    fclose(out);

    FILE* in = fopen(json_path, "rb");
    assert(in != NULL);
    fseek(in, 0, SEEK_END);
    long sz = ftell(in);
    fseek(in, 0, SEEK_SET);
    char* buf = (char*)calloc((size_t)sz + 1, 1);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, in) == (size_t)sz);
    fclose(in);

    assert(strstr(buf, "\"target_id\":null,\"target_name\":\"strcmp\",\"kind\":\"UNRESOLVED_CALL\"") != NULL);
    assert(strstr(buf, "\"file_edges\":[]") != NULL);

    free(buf);
    tu_table_destroy(tus);
    ir_destroy(ir);
    rm_rf_temp(root);
}

/*
 * Test 3: Legitimate cross-repository dependency via explicit #include + -I flag.
 * - repo_a provides include/api_a.h and src/api_a.c
 * - repo_b explicitly #include "api_a.h" and calls api_a_add(3, 4)
 * Verify INCLUDE, DECLARES, and CALL resolve cleanly across repositories.
 */
static void test_legitimate_cross_repo_dependency(void) {
    printf("  [3/6] Testing legitimate cross-repository dependency via #include...\n");
    char root[PATH_MAX];
    make_temp_workspace(3, root, sizeof(root));

    char ra[PATH_MAX], rb[PATH_MAX], ra_inc[PATH_MAX], ra_src[PATH_MAX], fp[PATH_MAX];
    make_repo_dir(root, "repo_a", ra, sizeof(ra));
    make_repo_dir(root, "repo_b", rb, sizeof(rb));
    snprintf(ra_inc, sizeof(ra_inc), "%s/include", ra);
    snprintf(ra_src, sizeof(ra_src), "%s/src", ra);
    ensure_dir(ra_inc);
    ensure_dir(ra_src);

    snprintf(fp, sizeof(fp), "%s/api_a.h", ra_inc);
    write_text_file(fp, "int api_a_add(int x, int y);\n");

    snprintf(fp, sizeof(fp), "%s/api_a.c", ra_src);
    write_text_file(fp, "#include \"api_a.h\"\nint api_a_add(int x, int y) { return x + y; }\n");

    snprintf(fp, sizeof(fp), "%s/consumer.c", rb);
    write_text_file(fp, "#include \"api_a.h\"\nint use_api(void) { return api_a_add(3, 4); }\n");

    char inc_flag[PATH_MAX + 4];
    snprintf(inc_flag, sizeof(inc_flag), "-I%s", ra_inc);
    const char* clang_args[] = { inc_flag };

    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    IRIngestionConfig cfg = ir_ingestion_default_config(FRONTEND_CLANG);
    cfg.tu_table = tus;
    cfg.clang_args = clang_args;
    cfg.num_clang_args = 1;
    IRIngestionReport rep = {0};
    int ingested = ir_ingest_directory_report(ir, root, &cfg, &rep);
    assert(ingested == 3);
    assert(rep.complete);

    const IREntity* a_def = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "api_a_add", "repo_a/src/api_a.c");
    const IREntity* b_fn = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "use_api", "repo_b/consumer.c");
    const IREntity* b_call = find_entity_in_path_substr(ir, IR_TYPE_CALL_EXPR, "api_a_add", "repo_b/consumer.c");
    assert(a_def != NULL && b_fn != NULL && b_call != NULL);

    assert(ir_get_file_repo_id(ir, a_def->source_range.file_id) !=
           ir_get_file_repo_id(ir, b_fn->source_range.file_id));
    assert(b_call->definition_id == a_def->id);
    assert(b_call->resolution_state == RES_INTERNAL);
    assert(has_call_edge_to_path(ir, b_fn, "repo_a/src/api_a.c"));

    tu_table_destroy(tus);
    ir_destroy(ir);
    rm_rf_temp(root);
}

/*
 * Test 4: Internal linkage (`static`) isolation and frontend `IR_LINKAGE_UNKNOWN` rejection.
 */
static void test_linkage_and_unknown_rejection(void) {
    printf("  [4/6] Testing internal linkage & frontend IR_LINKAGE_UNKNOWN rejection...\n");
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    FileID f1 = ir_register_file(ir, "proj/a.c");
    FileID f2 = ir_register_file(ir, "proj/b.c");
    assert(f1 != IR_INVALID_FILE_ID && f2 != IR_INVALID_FILE_ID);

    SourceRange r1 = { .file_id = f1, .start_byte = 0, .end_byte = 10 };
    SourceRange r2 = { .file_id = f2, .start_byte = 0, .end_byte = 10 };

    EntityID tu1 = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "a.c", IR_INVALID_ID, r1, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID tu2 = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "b.c", IR_INVALID_ID, r2, IR_PROV_CLANG, IR_STATUS_VALID);

    /* Tree-sitter-extracted def with IR_LINKAGE_UNKNOWN (e.g. jemalloc pthread_create) */
    EntityID unk_def = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "pthread_create", tu1, r1, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(ir, unk_def, IR_LINKAGE_UNKNOWN) == 0);

    /* Static internal def in f1 */
    EntityID static_def = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "local_only", tu1, r1, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(ir, static_def, IR_LINKAGE_INTERNAL) == 0);

    /* Caller in f2 calling both */
    EntityID caller = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "caller", tu2, r2, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(ir, caller, IR_LINKAGE_EXTERNAL) == 0);
    EntityID call_unk = ir_add_entity(ir, IR_TYPE_CALL_EXPR, "pthread_create", caller, r2, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID call_static = ir_add_entity(ir, IR_TYPE_CALL_EXPR, "local_only", caller, r2, IR_PROV_CLANG, IR_STATUS_VALID);

    TranslationUnitID tuid1 = tu_table_register(tus, f1, IR_PROV_TREE_SITTER, NULL, 0);
    TranslationUnitID tuid2 = tu_table_register(tus, f2, IR_PROV_CLANG, NULL, 0);
    assert(tu_table_add_entity(tus, tuid1, unk_def) == 0);
    assert(tu_table_add_entity(tus, tuid1, static_def) == 0);
    assert(tu_table_add_entity(tus, tuid2, caller) == 0);
    assert(tu_table_add_entity(tus, tuid2, call_unk) == 0);
    assert(tu_table_add_entity(tus, tuid2, call_static) == 0);

    IRReconcileConfig rcfg = ir_reconcile_default_config();
    assert(ir_reconcile_symbols_ex(ir, tus, &rcfg) >= 0);
    assert(ir_resolve_calls(ir, tus) == 0);

    const IREntity* e_call_unk = ir_get_entity_const(ir, call_unk);
    const IREntity* e_call_static = ir_get_entity_const(ir, call_static);
    assert(e_call_unk->definition_id == IR_INVALID_ID && e_call_unk->resolution_state == RES_EXTERNAL);
    assert(e_call_static->definition_id == IR_INVALID_ID && e_call_static->resolution_state == RES_EXTERNAL);

    tu_table_destroy(tus);
    ir_destroy(ir);
}

/*
 * Test 5: Multiple declarations (reconciling to unique def) and ambiguous symbols
 * (RES_AMBIGUOUS distinct from RES_EXTERNAL and RES_UNCHECKED).
 */
static void test_multiple_decls_and_ambiguous(void) {
    printf("  [5/6] Testing multiple declarations and RES_AMBIGUOUS state...\n");
    char root[PATH_MAX];
    make_temp_workspace(5, root, sizeof(root));

    char fp[PATH_MAX];
    snprintf(fp, sizeof(fp), "%s/def1.c", root);
    write_text_file(fp,
        "int unique_helper(void) { return 1; }\n"
        "int dup_fn(void) { return 10; }\n"
    );

    snprintf(fp, sizeof(fp), "%s/def2.c", root);
    write_text_file(fp,
        "extern int unique_helper(void);\n"
        "int dup_fn(void) { return 20; }\n"
    );

    snprintf(fp, sizeof(fp), "%s/user.c", root);
    write_text_file(fp,
        "extern int unique_helper(void);\n"
        "extern int dup_fn(void);\n"
        "extern int missing_fn(void);\n"
        "int run(void) { return unique_helper() + dup_fn() + missing_fn(); }\n"
    );

    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    assert(ir != NULL && tus != NULL);

    IRIngestionConfig cfg = ir_ingestion_default_config(FRONTEND_CLANG);
    cfg.tu_table = tus;
    IRIngestionReport rep = {0};
    int ingested = ir_ingest_directory_report(ir, root, &cfg, &rep);
    assert(ingested == 3);
    assert(rep.complete);

    const IREntity* unique_def = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DEF, "unique_helper", "def1.c");
    const IREntity* decl_in_def2 = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DECL, "unique_helper", "def2.c");
    const IREntity* decl_in_user = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DECL, "unique_helper", "user.c");
    const IREntity* dup_decl = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DECL, "dup_fn", "user.c");
    const IREntity* dup_call = find_entity_in_path_substr(ir, IR_TYPE_CALL_EXPR, "dup_fn", "user.c");
    const IREntity* missing_decl = find_entity_in_path_substr(ir, IR_TYPE_FUNCTION_DECL, "missing_fn", "user.c");
    const IREntity* missing_call = find_entity_in_path_substr(ir, IR_TYPE_CALL_EXPR, "missing_fn", "user.c");

    assert(unique_def != NULL && decl_in_def2 != NULL && decl_in_user != NULL);
    assert(dup_decl != NULL && dup_call != NULL && missing_decl != NULL && missing_call != NULL);

    /* Both declarations reconcile to the single unique definition */
    assert(decl_in_def2->definition_id == unique_def->id && decl_in_def2->resolution_state == RES_INTERNAL);
    assert(decl_in_user->definition_id == unique_def->id && decl_in_user->resolution_state == RES_INTERNAL);

    /* Ambiguous symbol: RES_AMBIGUOUS, never arbitrarily bound */
    assert(dup_decl->definition_id == IR_INVALID_ID && dup_decl->resolution_state == RES_AMBIGUOUS);
    assert(dup_call->definition_id == IR_INVALID_ID && dup_call->resolution_state == RES_AMBIGUOUS);

    /* Missing external symbol: RES_EXTERNAL (distinct from RES_AMBIGUOUS) */
    assert(missing_decl->definition_id == IR_INVALID_ID && missing_decl->resolution_state == RES_EXTERNAL);
    assert(missing_call->definition_id == IR_INVALID_ID && missing_call->resolution_state == RES_EXTERNAL);

    tu_table_destroy(tus);
    ir_destroy(ir);
    rm_rf_temp(root);
}

/*
 * Test 6: Tree-sitter cross-repo type isolation (`ts_find_type_entity`).
 */
static void test_treesitter_cross_repo_type_isolation(void) {
#ifdef IMUS_NO_TREESITTER
    printf("  [6/6] Skipping Tree-sitter type isolation test (IMUS_NO_TREESITTER).\n");
#else
    printf("  [6/6] Testing Tree-sitter cross-repo type isolation...\n");
    char root[PATH_MAX];
    make_temp_workspace(6, root, sizeof(root));

    char ra[PATH_MAX], rb[PATH_MAX], fp[PATH_MAX];
    make_repo_dir(root, "repo_a", ra, sizeof(ra));
    make_repo_dir(root, "repo_b", rb, sizeof(rb));

    snprintf(fp, sizeof(fp), "%s/a_types.h", ra);
    write_text_file(fp, "struct Widget { int a; };\n");

    snprintf(fp, sizeof(fp), "%s/b_user.c", rb);
    write_text_file(fp, "int inspect_widget(struct Widget* w) { return w != 0; }\n");

    IR* ir = ir_create();
    assert(ir != NULL);
    IRIngestionConfig cfg = ir_ingestion_default_config(FRONTEND_TREE_SITTER);
    IRIngestionReport rep = {0};
    int ingested = ir_ingest_directory_report(ir, root, &cfg, &rep);
    assert(ingested == 2);
    assert(rep.complete);

    const IREntity* a_widget = find_entity_in_path_substr(ir, IR_TYPE_STRUCT_DEF, "Widget", "repo_a/a_types.h");
    const IREntity* b_param = find_entity_in_path_substr(ir, IR_TYPE_PARAMETER, "w", "repo_b/b_user.c");
    assert(a_widget != NULL && b_param != NULL);

    /* b_param's pointee TypeNode must NOT point to repo_a's Widget EntityID */
    const TypeTable* tt = ir_get_type_table_const(ir);
    const TypeNode* pnode = type_table_get(tt, b_param->type_id);
    if (pnode != NULL && pnode->kind == TYPE_POINTER) {
        const TypeNode* inner = type_table_get(tt, pnode->as.inner_type);
        if (inner != NULL && inner->kind == TYPE_RECORD) {
            assert(inner->as.symbol_id != a_widget->id);
        }
    }

    ir_destroy(ir);
    rm_rf_temp(root);
#endif
}

int main(void) {
    printf("=== Running Multi-Repository Symbol Resolution Regression Tests ===\n");
    test_three_repo_collision();
    test_bundled_libc_shim_isolation();
    test_legitimate_cross_repo_dependency();
    test_linkage_and_unknown_rejection();
    test_multiple_decls_and_ambiguous();
    test_treesitter_cross_repo_type_isolation();
    printf("All Multi-Repository Symbol Resolution tests PASSED!\n");
    return 0;
}
