#include <stdio.h>
#include <assert.h>
#include <string.h>

#include "ir.h"
#include "ir_ingestion.h"

int main(void) {
    printf("Running IR unit tests...\n");

    /* 1. Create IR instance */
    IR* ir = ir_create();
    assert(ir != NULL);
    assert(ir_entity_count(ir) == 0);
    assert(ir_file_count(ir) == 0);
    assert(ir_get_type_table(ir) != NULL);
    assert(ir_get_type_table_const(ir) != NULL);
    assert(type_table_count(ir_get_type_table_const(ir)) == 0);
    IR* other_ir = ir_create();
    assert(other_ir != NULL);
    assert(ir_get_type_table(other_ir) != ir_get_type_table(ir));
    ir_destroy(other_ir);

    /* 2. File registration */
    FileID f1 = ir_register_file(ir, "basic.c");
    assert(f1 == 1);
    assert(ir_file_count(ir) == 1);
    assert(strcmp(ir_get_file_path(ir, f1), "basic.c") == 0);

    /* Test idempotency of file registration */
    FileID f1_dup = ir_register_file(ir, "basic.c");
    assert(f1_dup == f1);
    assert(ir_file_count(ir) == 1);

    /* 3. Add entities */
    SourceRange range_tu = { .file_id = f1, .start_byte = 0, .end_byte = 150 };
    EntityID tu_id = ir_add_entity(
        ir,
        IR_TYPE_TRANSLATION_UNIT,
        "basic.c",
        IR_INVALID_ID,
        range_tu,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(tu_id == 1);
    assert(ir_entity_count(ir) == 1);
    assert(ir_get_entity(ir, tu_id)->type_id == TYPE_INVALID_ID);

    /* Core IR initialization sets linkage/storage fields to *_UNKNOWN (never 0 or *_NONE) */
    assert(IR_LINKAGE_INVALID == 0);
    assert(IR_STORAGE_INVALID == 0);
    assert(IR_DURATION_INVALID == 0);
    assert(IR_ROLE_INVALID == 0);
    assert(IR_LINKAGE_UNKNOWN != IR_LINKAGE_NONE);
    assert(IR_STORAGE_UNKNOWN != IR_STORAGE_NONE);
    assert(IR_DURATION_UNKNOWN != IR_DURATION_NONE);
    assert(IR_ROLE_UNKNOWN != IR_ROLE_NONE);

    IREntity* tu_entity = ir_get_entity(ir, tu_id);
    assert(tu_entity->linkage == IR_LINKAGE_UNKNOWN);
    assert(tu_entity->storage_class == IR_STORAGE_UNKNOWN);
    assert(tu_entity->storage_duration == IR_DURATION_UNKNOWN);
    assert(tu_entity->role == IR_ROLE_UNKNOWN);
    assert(ir_entity_get_linkage(tu_entity) == IR_LINKAGE_UNKNOWN);
    assert(ir_entity_get_storage_class(tu_entity) == IR_STORAGE_UNKNOWN);
    assert(ir_entity_get_storage_duration(tu_entity) == IR_DURATION_UNKNOWN);
    assert(ir_entity_get_role(tu_entity) == IR_ROLE_UNKNOWN);
    assert(ir_entity_get_linkage(NULL) == IR_LINKAGE_INVALID);
    assert(ir_entity_get_storage_class(NULL) == IR_STORAGE_INVALID);
    assert(ir_entity_get_storage_duration(NULL) == IR_DURATION_INVALID);
    assert(ir_entity_get_role(NULL) == IR_ROLE_INVALID);

    /* Direct ir_entity_init also defaults semantic fields to *_UNKNOWN */
    IREntity standalone_entity;
    memset(&standalone_entity, 0xFF, sizeof(standalone_entity));
    ir_entity_init(
        &standalone_entity,
        99,
        IR_TYPE_VARIABLE,
        "local_x",
        IR_INVALID_ID,
        range_tu,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(standalone_entity.linkage == IR_LINKAGE_UNKNOWN);
    assert(standalone_entity.storage_class == IR_STORAGE_UNKNOWN);
    assert(standalone_entity.storage_duration == IR_DURATION_UNKNOWN);

    /* Partial enrichment: populating known fields leaves unestablished fields as *_UNKNOWN */
    assert(ir_entity_set_storage_class(&standalone_entity, IR_STORAGE_EXTERN) == 0);
    assert(ir_entity_set_storage_duration(&standalone_entity, IR_DURATION_STATIC) == 0);
    assert(standalone_entity.storage_class == IR_STORAGE_EXTERN);
    assert(standalone_entity.storage_duration == IR_DURATION_STATIC);
    assert(standalone_entity.linkage == IR_LINKAGE_UNKNOWN);

    /* Known absence (*_NONE) is accepted and stays distinct from *_UNKNOWN */
    assert(ir_set_entity_linkage(ir, tu_id, IR_LINKAGE_NONE) == 0);
    assert(ir_set_entity_storage_class(ir, tu_id, IR_STORAGE_NONE) == 0);
    assert(ir_set_entity_storage_duration(ir, tu_id, IR_DURATION_NONE) == 0);
    assert(ir_entity_get_linkage(tu_entity) == IR_LINKAGE_NONE);
    assert(ir_entity_get_storage_class(tu_entity) == IR_STORAGE_NONE);
    assert(ir_entity_get_storage_duration(tu_entity) == IR_DURATION_NONE);

    /* Invalid (0), out-of-range, NULL, and non-existent entity enrichment calls are rejected */
    assert(ir_set_entity_linkage(ir, tu_id, IR_LINKAGE_INVALID) == -1);
    assert(ir_set_entity_linkage(ir, tu_id, (IRLinkage)99) == -1);
    assert(ir_set_entity_linkage(NULL, tu_id, IR_LINKAGE_EXTERNAL) == -1);
    assert(ir_set_entity_linkage(ir, 9999, IR_LINKAGE_EXTERNAL) == -1);
    assert(ir_entity_set_linkage(NULL, IR_LINKAGE_EXTERNAL) == -1);
    assert(ir_entity_get_linkage(tu_entity) == IR_LINKAGE_NONE);

    assert(ir_set_entity_storage_class(ir, tu_id, IR_STORAGE_INVALID) == -1);
    assert(ir_set_entity_storage_class(ir, tu_id, (IRStorageClass)99) == -1);
    assert(ir_set_entity_storage_class(NULL, tu_id, IR_STORAGE_STATIC) == -1);
    assert(ir_set_entity_storage_class(ir, 9999, IR_STORAGE_STATIC) == -1);
    assert(ir_entity_set_storage_class(NULL, IR_STORAGE_STATIC) == -1);
    assert(ir_entity_get_storage_class(tu_entity) == IR_STORAGE_NONE);

    assert(ir_set_entity_storage_duration(ir, tu_id, IR_DURATION_INVALID) == -1);
    assert(ir_set_entity_storage_duration(ir, tu_id, (IRStorageDuration)99) == -1);
    assert(ir_set_entity_storage_duration(NULL, tu_id, IR_DURATION_AUTOMATIC) == -1);
    assert(ir_set_entity_storage_duration(ir, 9999, IR_DURATION_AUTOMATIC) == -1);
    assert(ir_entity_set_storage_duration(NULL, IR_DURATION_AUTOMATIC) == -1);
    assert(ir_entity_get_storage_duration(tu_entity) == IR_DURATION_NONE);

    assert(ir_set_entity_role(ir, tu_id, IR_ROLE_CONDITION) == 0);
    assert(ir_entity_get_role(tu_entity) == IR_ROLE_CONDITION);
    assert(ir_set_entity_role(ir, tu_id, IR_ROLE_NONE) == 0);
    assert(ir_entity_get_role(tu_entity) == IR_ROLE_NONE);
    assert(ir_set_entity_role(ir, tu_id, IR_ROLE_INVALID) == -1);
    assert(ir_set_entity_role(ir, tu_id, (IRChildRole)99) == -1);
    assert(ir_set_entity_role(NULL, tu_id, IR_ROLE_BODY) == -1);
    assert(ir_set_entity_role(ir, 9999, IR_ROLE_BODY) == -1);
    assert(ir_entity_set_role(NULL, IR_ROLE_BODY) == -1);
    assert(ir_entity_get_role(tu_entity) == IR_ROLE_NONE);

    /* Type IDs are owned by this IR and retain typedef identity. */
    TypeTable* types = ir_get_type_table(ir);
    TypeID int_type = type_table_intern_builtin(types, BUILTIN_INT);
    TypeID length_type = type_table_intern_typedef(types, 100, int_type);
    TypeID count_type = type_table_intern_typedef(types, 101, int_type);
    assert(int_type != TYPE_INVALID_ID);
    assert(length_type != TYPE_INVALID_ID);
    assert(count_type != TYPE_INVALID_ID);
    assert(length_type != count_type);
    assert(type_table_get(types, length_type)->kind == TYPE_TYPEDEF);
    assert(type_table_get(types, length_type)->as.typedef_info.symbol_id == 100);
    assert(type_table_get_canonical(types, length_type) == int_type);
    assert(type_table_get_canonical(types, count_type) == int_type);
    assert(ir_set_entity_type_id(ir, tu_id, length_type) == 0);
    assert(ir_get_entity(ir, tu_id)->type_id == length_type);
    assert(ir_set_entity_type_id(ir, tu_id, (TypeID)9999) == -1);
    assert(ir_get_entity(ir, tu_id)->type_id == length_type);
    assert(ir_set_entity_type_id(ir, tu_id, TYPE_INVALID_ID) == 0);
    assert(ir_get_entity(ir, tu_id)->type_id == TYPE_INVALID_ID);

    /* Add function declaration 'add' in a header file */
    FileID f_h = ir_register_file(ir, "math.h");
    SourceRange range_decl = { .file_id = f_h, .start_byte = 10, .end_byte = 35 };
    EntityID decl_id = ir_add_entity(
        ir,
        IR_TYPE_FUNCTION_DECL,
        "add",
        IR_INVALID_ID,
        range_decl,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(decl_id == 2);
    assert(ir_get_entity(ir, decl_id)->definition_id == IR_INVALID_ID);

    /* Add function definition 'add' under TU */
    SourceRange range_fn = { .file_id = f1, .start_byte = 25, .end_byte = 80 };
    EntityID fn_id = ir_add_entity(
        ir,
        IR_TYPE_FUNCTION_DEF,
        "add",
        tu_id,
        range_fn,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(fn_id == 3);

    /* Add parameter 'a' under 'add' */
    SourceRange range_a = { .file_id = f1, .start_byte = 33, .end_byte = 38 };
    EntityID param_a = ir_add_entity(
        ir,
        IR_TYPE_PARAMETER,
        "a",
        fn_id,
        range_a,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(param_a == 4);

    /* Add parameter 'b' under 'add' */
    SourceRange range_b = { .file_id = f1, .start_byte = 40, .end_byte = 45 };
    EntityID param_b = ir_add_entity(
        ir,
        IR_TYPE_PARAMETER,
        "b",
        fn_id,
        range_b,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(param_b == 5);

    /* 4. Test Symbol Reconciliation */
    int reconciled = ir_reconcile_symbols(ir);
    assert(reconciled == 1);

    /* Verify definition points to itself */
    IREntity* e_fn = ir_get_entity(ir, fn_id);
    assert(e_fn != NULL);
    assert(e_fn->definition_id == fn_id);

    /* Verify declaration points to definition */
    IREntity* e_decl = ir_get_entity(ir, decl_id);
    assert(e_decl != NULL);
    assert(e_decl->definition_id == fn_id);

    /* 5. Verify Left-Child Right-Sibling (LCRS) tree wiring */
    /* TU's first child should be 'add' */
    assert(ir_get_first_child(ir, tu_id) == fn_id);

    /* 'add's first child should be 'a' */
    assert(ir_get_first_child(ir, fn_id) == param_a);

    /* 'a's next sibling should be 'b' */
    assert(ir_get_next_sibling(ir, param_a) == param_b);

    /* 'b' has no more siblings */
    assert(ir_get_next_sibling(ir, param_b) == IR_INVALID_ID);

    /* Verify parent pointers */
    IREntity* e_param_b = ir_get_entity(ir, param_b);
    assert(e_param_b != NULL);
    assert(e_param_b->parent_id == fn_id);

    /* 6. Verify Lookup */
    EntityID found_fn = ir_find_entity_by_name(ir, "add", tu_id);
    assert(found_fn == fn_id);

    EntityID found_param = ir_find_entity_by_name(ir, "b", fn_id);
    assert(found_param == param_b);

    /* 7. Verify Extensions */
    uint32_t ext_id = 42;
    char ext_payload[] = "custom_data";
    int add_ext_res = ir_entity_add_extension(e_param_b, ext_id, ext_payload);
    assert(add_ext_res == 0);

    void* retrieved_payload = ir_entity_get_extension(e_param_b, ext_id);
    assert(retrieved_payload == ext_payload);
    assert(strcmp((char*)retrieved_payload, "custom_data") == 0);

    /* 8. Verify Edge Resolution, Add, Find, and Remove */
    /* resolve_definition on declaration & definition */
    assert(resolve_definition(ir, e_decl) == fn_id);
    assert(resolve_definition(ir, e_fn) == fn_id);
    assert(resolve_definition(NULL, e_fn) == IR_INVALID_ID);
    assert(resolve_definition(ir, NULL) == IR_INVALID_ID);

    /* Create a caller function 'main' to add a call edge main -> add */
    SourceRange range_main = { .file_id = f1, .start_byte = 90, .end_byte = 140 };
    EntityID caller_id = ir_add_entity(
        ir,
        IR_TYPE_FUNCTION_DEF,
        "main",
        tu_id,
        range_main,
        IR_PROV_TREE_SITTER,
        IR_STATUS_VALID
    );
    assert(caller_id == 6);

    IREdge call_edge = {
        .id = 1,
        .source_id = caller_id,
        .target_id = fn_id,
        .kind = IR_EDGE_CALL,
        .source_range = { .file_id = f1, .start_byte = 110, .end_byte = 120 }
    };
    assert(ir_add_edge(ir, &call_edge) == 0);

    /* Reject invalid edge arguments and unknown endpoints */
    assert(ir_add_edge(NULL, &call_edge) == -1);
    assert(ir_add_edge(ir, NULL) == -1);
    IREdge invalid_edge = {
        .id = 2,
        .source_id = caller_id,
        .target_id = fn_id,
        .kind = IR_EDGE_INVALID,
        .source_range = range_main
    };
    assert(ir_add_edge(ir, &invalid_edge) == -1);
    invalid_edge.id = IR_INVALID_EDGE_ID;
    invalid_edge.kind = IR_EDGE_CALL;
    assert(ir_add_edge(ir, &invalid_edge) == -1);
    invalid_edge.id = 2;
    invalid_edge.kind = IR_EDGE_INVALID;
    invalid_edge.kind = IR_EDGE_KIND_COUNT;
    assert(ir_add_edge(ir, &invalid_edge) == -1);
    invalid_edge.kind = IR_EDGE_CALL;
    invalid_edge.source_id = 9999;
    assert(ir_add_edge(ir, &invalid_edge) == -1);
    invalid_edge.source_id = caller_id;
    invalid_edge.target_id = 9999;
    assert(ir_add_edge(ir, &invalid_edge) == -1);

    /* Add enough edges to exercise growth and preserve insertion order. */
    for (EdgeID id = 2; id <= 5; id++) {
        IREdge edge = {
            .id = id,
            .source_id = caller_id,
            .target_id = fn_id,
            .kind = IR_EDGE_CALL,
            .source_range = { .file_id = f1, .start_byte = id, .end_byte = id + 1 }
        };
        assert(ir_add_edge(ir, &edge) == 0);
    }
    assert(ir_get_entity(ir, caller_id)->relations.count == 5);
    IREdge* stored_edge = &ir_get_entity(ir, caller_id)->relations.data[0];
    assert(stored_edge->id == call_edge.id);
    assert(stored_edge->source_id == caller_id);
    assert(stored_edge->target_id == fn_id);
    assert(stored_edge->kind == IR_EDGE_CALL);
    assert(stored_edge->source_range.start_byte == call_edge.source_range.start_byte);

    /* Find edges by ID and reject invalid lookup arguments. */
    size_t edge_idx = 999;
    assert(ir_find_edge(ir, caller_id, 1, &edge_idx) == 0);
    assert(edge_idx == 0);
    assert(ir_find_edge(ir, caller_id, 99, &edge_idx) == -1);
    assert(ir_find_edge(ir, caller_id, IR_INVALID_EDGE_ID, &edge_idx) == -1);
    assert(ir_find_edge(ir, IR_INVALID_ID, 1, &edge_idx) == -1);
    assert(ir_find_edge(ir, caller_id, 1, NULL) == -1);

    /* Removing edges compacts the array and keeps remaining IDs findable. */
    assert(ir_remove_edge(ir, caller_id, 1) == 0);
    assert(ir_find_edge(ir, caller_id, 1, &edge_idx) == -1);
    assert(ir_find_edge(ir, caller_id, 2, &edge_idx) == 0);
    assert(edge_idx == 0);
    assert(ir_remove_edge(ir, caller_id, 4) == 0);
    assert(ir_find_edge(ir, caller_id, 3, &edge_idx) == 0);
    assert(edge_idx == 1);
    assert(ir_find_edge(ir, caller_id, 5, &edge_idx) == 0);
    assert(edge_idx == 2);
    assert(ir_remove_edge(ir, caller_id, 99) == -1);
    assert(ir_remove_edge(ir, IR_INVALID_ID, 2) == -1);

    /* Removing an entity releases its attached edge storage. */
    IREdge final_edge = {
        .id = 6,
        .source_id = caller_id,
        .target_id = fn_id,
        .kind = IR_EDGE_CALL,
        .source_range = range_main
    };
    assert(ir_add_edge(ir, &final_edge) == 0);
    assert(ir_remove_entity(ir, caller_id) == 0);
    assert(ir_get_entity(ir, caller_id) == NULL);
    assert(ir_set_entity_linkage(ir, caller_id, IR_LINKAGE_EXTERNAL) == -1);
    assert(ir_set_entity_storage_class(ir, caller_id, IR_STORAGE_STATIC) == -1);
    assert(ir_set_entity_storage_duration(ir, caller_id, IR_DURATION_STATIC) == -1);

    /* 9. Linkage-aware reconciliation & post-reconciliation call resolution */
    IR* call_ir = ir_create();
    TUTable* call_tus = tu_table_create();
    assert(call_ir != NULL && call_tus != NULL);

    FileID cf_hdr = ir_register_file(call_ir, "api.h");
    FileID cf_a   = ir_register_file(call_ir, "a.c");
    FileID cf_b   = ir_register_file(call_ir, "b.c");
    TranslationUnitID ctu_a = tu_table_register(call_tus, cf_a, IR_PROV_TREE_SITTER, NULL, 0);
    TranslationUnitID ctu_b = tu_table_register(call_tus, cf_b, IR_PROV_TREE_SITTER, NULL, 0);

    SourceRange cr_hdr = { .file_id = cf_hdr, .start_byte = 0, .end_byte = 40 };
    SourceRange cr_a1  = { .file_id = cf_a,   .start_byte = 10, .end_byte = 30 };
    SourceRange cr_a2  = { .file_id = cf_a,   .start_byte = 40, .end_byte = 90 };
    SourceRange cr_b1  = { .file_id = cf_b,   .start_byte = 10, .end_byte = 45 };
    SourceRange cr_b2  = { .file_id = cf_b,   .start_byte = 50, .end_byte = 160 };

    /* Shared external prototype + unresolved external prototype */
    EntityID ext_decl = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DECL, "shared_op", IR_INVALID_ID, cr_hdr, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID unres_decl = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DECL, "ext_logger", IR_INVALID_ID, cr_hdr, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, ext_decl, IR_LINKAGE_EXTERNAL) == 0);
    assert(ir_set_entity_linkage(call_ir, unres_decl, IR_LINKAGE_EXTERNAL) == 0);

    /* TU A: static helper forward decl + static helper def + shared_op def */
    EntityID a_help_decl = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DECL, "helper", IR_INVALID_ID, cr_a1, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID a_help_def  = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF,  "helper", IR_INVALID_ID, cr_a2, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID shared_def  = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF,  "shared_op", IR_INVALID_ID, cr_a2, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, a_help_decl, IR_LINKAGE_INTERNAL) == 0);
    assert(ir_set_entity_linkage(call_ir, a_help_def,  IR_LINKAGE_INTERNAL) == 0);
    assert(ir_set_entity_linkage(call_ir, shared_def,  IR_LINKAGE_EXTERNAL) == 0);
    assert(tu_table_add_entity(call_tus, ctu_a, a_help_decl) == 0);
    assert(tu_table_add_entity(call_tus, ctu_a, a_help_def) == 0);
    assert(tu_table_add_entity(call_tus, ctu_a, shared_def) == 0);

    /* TU B: distinct static helper def + entry(cb) calling helper, shared_op twice, cb, and ext_logger */
    EntityID b_help_def = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF, "helper", IR_INVALID_ID, cr_b1, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID b_entry    = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF, "entry",  IR_INVALID_ID, cr_b2, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID b_cb_param = ir_add_entity(call_ir, IR_TYPE_PARAMETER,    "cb",     b_entry,       (SourceRange){ .file_id = cf_b, .start_byte = 56, .end_byte = 70 }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, b_help_def, IR_LINKAGE_INTERNAL) == 0);
    assert(ir_set_entity_linkage(call_ir, b_entry,    IR_LINKAGE_EXTERNAL) == 0);
    assert(ir_set_entity_linkage(call_ir, b_cb_param, IR_LINKAGE_NONE) == 0);
    assert(tu_table_add_entity(call_tus, ctu_b, b_help_def) == 0);
    assert(tu_table_add_entity(call_tus, ctu_b, b_entry) == 0);
    assert(tu_table_add_entity(call_tus, ctu_b, b_cb_param) == 0);

    EntityID c1 = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "helper",     b_entry, (SourceRange){ .file_id = cf_b, .start_byte = 80,  .end_byte = 90  }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID c2 = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "shared_op",  b_entry, (SourceRange){ .file_id = cf_b, .start_byte = 95,  .end_byte = 108 }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID c3 = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "shared_op",  b_entry, (SourceRange){ .file_id = cf_b, .start_byte = 112, .end_byte = 125 }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID c4 = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "cb",         b_entry, (SourceRange){ .file_id = cf_b, .start_byte = 130, .end_byte = 136 }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    EntityID c5 = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "ext_logger", b_entry, (SourceRange){ .file_id = cf_b, .start_byte = 140, .end_byte = 154 }, IR_PROV_TREE_SITTER, IR_STATUS_VALID);

    IRReconcileConfig strict_cfg = ir_reconcile_default_config();
    assert(ir_reconcile_symbols_ex(call_ir, call_tus, &strict_cfg) == 2);
    assert(ir_get_entity(call_ir, ext_decl)->definition_id == shared_def);
    assert(ir_get_entity(call_ir, a_help_decl)->definition_id == a_help_def);
    assert(ir_get_entity(call_ir, unres_decl)->definition_id == IR_INVALID_ID);

    assert(ir_resolve_calls(call_ir, call_tus) == 3);
    /* Idempotent second invocation emits 0 duplicate edges */
    assert(ir_resolve_calls(call_ir, call_tus) == 0);

    assert(ir_get_entity(call_ir, c1)->definition_id == b_help_def);
    assert(ir_get_entity(call_ir, c2)->definition_id == shared_def);
    assert(ir_get_entity(call_ir, c3)->definition_id == shared_def);
    assert(ir_get_entity(call_ir, c4)->definition_id == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, c5)->definition_id == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, b_entry)->relations.count == 3);

    /*
     * Priority-2 same-TU declaration blocking regression:
     * 1. An unresolved same-TU `static` forward declaration must NOT fall through to an
     *    external definition of the same name in another TU.
     * 2. A same-TU `extern` prototype whose signature conflicts with another TU's definition
     *    must stay unresolved rather than bypassing signature checking via Priority 3.
     */
    TypeTable* call_types = ir_get_type_table(call_ir);
    TypeID ct_int = type_table_intern_builtin(call_types, BUILTIN_INT);
    TypeID ct_dbl = type_table_intern_builtin(call_types, BUILTIN_DOUBLE);
    TypeID ct_fn_int = type_table_intern_function(call_types, ct_int, &ct_int, 1);
    TypeID ct_fn_dbl = type_table_intern_function(call_types, ct_dbl, &ct_dbl, 1);

    EntityID a_shadow_def = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF, "shadow_fn", IR_INVALID_ID, cr_a2, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, a_shadow_def, IR_LINKAGE_EXTERNAL) == 0);
    assert(tu_table_add_entity(call_tus, ctu_a, a_shadow_def) == 0);

    EntityID b_shadow_static_decl = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DECL, "shadow_fn", IR_INVALID_ID, cr_b1, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, b_shadow_static_decl, IR_LINKAGE_INTERNAL) == 0);
    assert(tu_table_add_entity(call_tus, ctu_b, b_shadow_static_decl) == 0);

    EntityID a_mismatch_def = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DEF, "mismatch_fn", IR_INVALID_ID, cr_a2, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, a_mismatch_def, IR_LINKAGE_EXTERNAL) == 0);
    assert(ir_set_entity_type_id(call_ir, a_mismatch_def, ct_fn_dbl) == 0);
    assert(tu_table_add_entity(call_tus, ctu_a, a_mismatch_def) == 0);

    EntityID b_mismatch_decl = ir_add_entity(call_ir, IR_TYPE_FUNCTION_DECL, "mismatch_fn", IR_INVALID_ID, cr_b1, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(call_ir, b_mismatch_decl, IR_LINKAGE_EXTERNAL) == 0);
    assert(ir_set_entity_type_id(call_ir, b_mismatch_decl, ct_fn_int) == 0);
    assert(tu_table_add_entity(call_tus, ctu_b, b_mismatch_decl) == 0);

    EntityID c_shadow = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "shadow_fn", b_entry, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID r_shadow = ir_add_entity(call_ir, IR_TYPE_REFERENCE_EXPR, "shadow_fn", b_entry, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID c_mismatch = ir_add_entity(call_ir, IR_TYPE_CALL_EXPR, "mismatch_fn", b_entry, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);

    assert(ir_reconcile_symbols_ex(call_ir, call_tus, &strict_cfg) == 2);
    assert(ir_get_entity(call_ir, b_shadow_static_decl)->definition_id == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, b_mismatch_decl)->definition_id == IR_INVALID_ID);
    assert(ir_resolve_calls(call_ir, call_tus) == 0);
    assert(ir_resolve_references(call_ir, call_tus) == 1); /* r_shadow resolves to b_shadow_static_decl */
    assert(ir_get_entity(call_ir, c_shadow)->definition_id == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, r_shadow)->definition_id == b_shadow_static_decl);
    assert(ir_get_entity(call_ir, c_mismatch)->definition_id == IR_INVALID_ID);

    /* Tree invariant regressions: invalid/cycle reparenting & child detachment on parent removal */
    assert(ir_add_entity(call_ir, IR_TYPE_VARIABLE, "bad_parent_var", 9999, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID) == IR_INVALID_ID);
    assert(ir_set_parent(call_ir, c1, 9999) == -1);
    assert(ir_get_entity(call_ir, c1)->parent_id == b_entry); /* Unchanged on failure */
    assert(ir_set_parent(call_ir, b_entry, b_entry) == -1);   /* Rejects self-cycle */
    assert(ir_set_parent(call_ir, b_entry, c1) == -1);        /* Rejects descendant cycle */

    EntityID tmp_parent = ir_add_entity(call_ir, IR_TYPE_COMPOUND_STMT, NULL, IR_INVALID_ID, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID tmp_child1 = ir_add_entity(call_ir, IR_TYPE_VARIABLE, "ch1", tmp_parent, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID tmp_child2 = ir_add_entity(call_ir, IR_TYPE_VARIABLE, "ch2", tmp_parent, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_remove_entity(call_ir, tmp_parent) == 0);
    assert(ir_get_entity(call_ir, tmp_child1)->parent_id == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, tmp_child1)->next_sibling == IR_INVALID_ID);
    assert(ir_get_entity(call_ir, tmp_child2)->parent_id == IR_INVALID_ID);
    assert(ir_add_entity(call_ir, IR_TYPE_VARIABLE, "under_tombstone", tmp_parent, cr_b2, IR_PROV_CLANG, IR_STATUS_VALID) == IR_INVALID_ID);

    tu_table_destroy(call_tus);
    ir_destroy(call_ir);

    /* 10. Destroy IR cleanly without leaks */
    ir_destroy(ir);

    printf("All IR unit tests passed successfully!\n");
    return 0;
}
