#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ir.h"
#include "translation/translation_unit.h"
#include "reconciliation/candidate.h"
#include "reconciliation/registry.h"

/*
 * Helper demonstrating V1 lexical scope derivation from Core IR's LCRS tree.
 */
static SymbolScopeKind derive_v1_lexical_scope(
    const IR* ir,
    EntityID entity_id,
    EntityID* out_owner_id
) {
    if (out_owner_id != NULL) {
        *out_owner_id = IR_INVALID_ID;
    }

    const IREntity* entity = ir_get_entity_const(ir, entity_id);
    if (entity == NULL) {
        return SCOPE_INVALID;
    }

    if (entity->parent_id == IR_INVALID_ID) {
        return SCOPE_FILE;
    }

    const IREntity* parent = ir_get_entity_const(ir, entity->parent_id);
    if (parent == NULL) {
        return SCOPE_UNKNOWN;
    }

    if (parent->type == IR_TYPE_TRANSLATION_UNIT) {
        return SCOPE_FILE;
    }

    if (parent->type == IR_TYPE_FUNCTION_DEF ||
        parent->type == IR_TYPE_FUNCTION_DECL ||
        parent->type == IR_TYPE_FOR_STMT ||
        parent->type == IR_TYPE_WHILE_STMT ||
        parent->type == IR_TYPE_DO_WHILE_STMT ||
        parent->type == IR_TYPE_IF_STMT ||
        parent->type == IR_TYPE_SWITCH_STMT ||
        parent->type == IR_TYPE_COMPOUND_STMT) {
        if (out_owner_id != NULL) {
            *out_owner_id = parent->id;
        }
        return SCOPE_BLOCK;
    }

    if (out_owner_id != NULL) {
        *out_owner_id = parent->id;
    }
    return SCOPE_OTHER;
}

static void test_tu_lifecycle_and_validation(void) {
    assert(TU_INVALID_ID == 0);
    assert(tu_table_count(NULL) == 0);
    assert(tu_table_get(NULL, 1) == NULL);
    tu_table_destroy(NULL);

    TUTable* table = tu_table_create();
    assert(table != NULL);
    assert(tu_table_count(table) == 0);

    /* Reject invalid registration inputs */
    assert(tu_table_register(NULL, 1, IR_PROV_CLANG, NULL, 0) == TU_INVALID_ID);
    assert(tu_table_register(table, IR_INVALID_FILE_ID, IR_PROV_CLANG, NULL, 0) == TU_INVALID_ID);
    assert(tu_table_register(table, 1, (IRProvenance)99, NULL, 0) == TU_INVALID_ID);
    assert(tu_table_register(table, 1, IR_PROV_CLANG, NULL, 2) == TU_INVALID_ID);

    const char* bad_args[] = { "-Iinclude", NULL };
    assert(tu_table_register(table, 1, IR_PROV_CLANG, bad_args, 2) == TU_INVALID_ID);
    assert(tu_table_count(table) == 0);

    /* Deep-copy compile_args and verify 1-based ID assignment */
    char arg0_buf[] = "-DBUF_SIZE=64";
    const char* args[] = { arg0_buf, "-Iinclude" };
    TranslationUnitID tu1 = tu_table_register(table, 10, IR_PROV_CLANG, args, 2);
    assert(tu1 == 1);
    assert(tu_table_count(table) == 1);

    /* Mutate caller buffer to confirm TUTable owns an independent copy */
    arg0_buf[10] = '9';

    const TranslationUnit* u1 = tu_table_get(table, tu1);
    assert(u1 != NULL);
    assert(u1->id == 1);
    assert(u1->primary_file_id == 10);
    assert(u1->provenance == IR_PROV_CLANG);
    assert(u1->compile_arg_count == 2);
    assert(strcmp(u1->compile_args[0], "-DBUF_SIZE=64") == 0);
    assert(strcmp(u1->compile_args[1], "-Iinclude") == 0);

    /* Out-of-range and 0 lookups return NULL */
    assert(tu_table_get(table, TU_INVALID_ID) == NULL);
    assert(tu_table_get(table, 2) == NULL);

    /* Exercise unit array growth past initial capacity (8) */
    for (FileID f = 11; f <= 22; f++) {
        TranslationUnitID id = tu_table_register(table, f, IR_PROV_TREE_SITTER, NULL, 0);
        assert(id != TU_INVALID_ID);
    }
    assert(tu_table_count(table) == 13);
    assert(tu_table_get(table, 13)->primary_file_id == 22);
    assert(tu_table_get(table, 13)->compile_args == NULL);
    assert(tu_table_get(table, 13)->compile_arg_count == 0);

    tu_table_destroy(table);
}

static void test_tu_membership_and_removal(void) {
    TUTable* table = tu_table_create();
    assert(table != NULL);

    TranslationUnitID tu1 = tu_table_register(table, 1, IR_PROV_CLANG, NULL, 0);
    TranslationUnitID tu2 = tu_table_register(table, 2, IR_PROV_CLANG, NULL, 0);
    TranslationUnitID tu3 = tu_table_register(table, 3, IR_PROV_CLANG, NULL, 0);
    assert(tu1 == 1 && tu2 == 2 && tu3 == 3);

    /* Reject invalid membership calls */
    assert(tu_table_add_entity(NULL, tu1, 1) == -1);
    assert(tu_table_add_entity(table, TU_INVALID_ID, 1) == -1);
    assert(tu_table_add_entity(table, 99, 1) == -1);
    assert(tu_table_add_entity(table, tu1, IR_INVALID_ID) == -1);
    assert(!tu_table_has_entity(table, tu1, IR_INVALID_ID));
    assert(!tu_table_has_entity(table, TU_INVALID_ID, 1));

    /* Multi-TU membership for shared entity (e.g. canonical header declaration) */
    EntityID shared_decl = 5;
    EntityID tu1_only = 12;
    EntityID sparse_high_id = 150; /* Forces entity_sets growth past 64 */

    assert(tu_table_add_entity(table, tu1, shared_decl) == 0);
    assert(tu_table_add_entity(table, tu2, shared_decl) == 0);
    assert(tu_table_add_entity(table, tu3, shared_decl) == 0);
    /* Idempotent duplicate insertion */
    assert(tu_table_add_entity(table, tu2, shared_decl) == 0);

    assert(tu_table_add_entity(table, tu1, tu1_only) == 0);
    assert(tu_table_add_entity(table, tu2, sparse_high_id) == 0);

    assert(tu_table_has_entity(table, tu1, shared_decl));
    assert(tu_table_has_entity(table, tu2, shared_decl));
    assert(tu_table_has_entity(table, tu3, shared_decl));
    assert(!tu_table_has_entity(table, tu2, tu1_only));
    assert(tu_table_has_entity(table, tu2, sparse_high_id));

    /* Query entity -> TUs */
    size_t unit_count = 99;
    const TranslationUnitID* shared_units = tu_table_get_entity_units(table, shared_decl, &unit_count);
    assert(shared_units != NULL);
    assert(unit_count == 3);
    assert(shared_units[0] == tu1 && shared_units[1] == tu2 && shared_units[2] == tu3);

    /* Untracked entity returns NULL and zeroes out_count */
    const TranslationUnitID* untracked = tu_table_get_entity_units(table, 77, &unit_count);
    assert(untracked == NULL);
    assert(unit_count == 0);

    /* Query TU -> entities */
    size_t entity_count = 0;
    const EntityID* tu1_entities = tu_table_get_unit_entities(table, tu1, &entity_count);
    assert(tu1_entities != NULL);
    assert(entity_count == 2);
    assert(tu1_entities[0] == shared_decl && tu1_entities[1] == tu1_only);

    /* Remove shared_decl (simulating ir_remove_entity synchronization) */
    assert(tu_table_remove_entity(table, shared_decl) == 0);
    assert(tu_table_remove_entity(table, shared_decl) == -1);
    assert(!tu_table_has_entity(table, tu1, shared_decl));
    assert(!tu_table_has_entity(table, tu2, shared_decl));
    assert(!tu_table_has_entity(table, tu3, shared_decl));
    assert(tu_table_get_entity_units(table, shared_decl, &unit_count) == NULL);
    assert(unit_count == 0);

    tu1_entities = tu_table_get_unit_entities(table, tu1, &entity_count);
    assert(tu1_entities != NULL && entity_count == 1 && tu1_entities[0] == tu1_only);
    assert(tu_table_get_unit_entities(table, tu3, &entity_count) == NULL);
    assert(entity_count == 0);

    tu_table_destroy(table);
}

static void test_ir_tu_reconciliation_architecture(void) {
    IR* ir = ir_create();
    TUTable* tus = tu_table_create();
    SymbolRegistry registry;
    assert(ir != NULL && tus != NULL);
    assert(symbol_registry_init(&registry) == 0);

    /* Register physical files in Core IR */
    FileID f_math_h   = ir_register_file(ir, "include/math.h");
    FileID f_config_h = ir_register_file(ir, "include/config.h");
    FileID f_math_c   = ir_register_file(ir, "src/math.c");
    FileID f_main_c   = ir_register_file(ir, "src/main.c");

    /* Register two Translation Units with differing macro configurations */
    const char* tu1_args[] = { "-DBUF_LEN=64" };
    const char* tu2_args[] = { "-DBUF_LEN=256" };
    TranslationUnitID tu_math = tu_table_register(tus, f_math_c, IR_PROV_CLANG, tu1_args, 1);
    TranslationUnitID tu_main = tu_table_register(tus, f_main_c, IR_PROV_CLANG, tu2_args, 1);
    assert(tu_math == 1 && tu_main == 2);

    TypeTable* types = ir_get_type_table(ir);
    TypeID t_int = type_table_intern_builtin(types, BUILTIN_INT);
    TypeID fn_params[2] = { t_int, t_int };
    TypeID t_fn_add = type_table_intern_function(types, t_int, fn_params, 2);
    TypeID t_buf_64  = type_table_intern_array(types, t_int, 64);
    TypeID t_buf_256 = type_table_intern_array(types, t_int, 256);
    assert(t_buf_64 != t_buf_256);

    /* Preserve LCRS lexical scope roots in Core IR */
    SourceRange r_math_tu = { .file_id = f_math_c, .start_byte = 0, .end_byte = 200 };
    SourceRange r_main_tu = { .file_id = f_main_c, .start_byte = 0, .end_byte = 200 };
    EntityID e_tu_math = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "src/math.c", IR_INVALID_ID, r_math_tu, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID e_tu_main = ir_add_entity(ir, IR_TYPE_TRANSLATION_UNIT, "src/main.c", IR_INVALID_ID, r_main_tu, IR_PROV_CLANG, IR_STATUS_VALID);

    /*
     * Case 1: Identical shared-header declaration (`int add(int, int);` in math.h).
     * One canonical EntityID in IR, member of BOTH tu_math and tu_main in TUTable.
     */
    SourceRange r_add_decl = { .file_id = f_math_h, .start_byte = 10, .end_byte = 35 };
    EntityID e_add_decl = ir_add_entity(ir, IR_TYPE_FUNCTION_DECL, "add", e_tu_math, r_add_decl, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_type_id(ir, e_add_decl, t_fn_add) == 0);
    assert(ir_set_entity_linkage(ir, e_add_decl, IR_LINKAGE_EXTERNAL) == 0);
    assert(tu_table_add_entity(tus, tu_math, e_add_decl) == 0);
    assert(tu_table_add_entity(tus, tu_main, e_add_decl) == 0);

    /* Definition of `add` in math.c + local variable demonstrating LCRS block scope preservation */
    SourceRange r_add_def = { .file_id = f_math_c, .start_byte = 40, .end_byte = 120 };
    EntityID e_add_def = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "add", e_tu_math, r_add_def, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_type_id(ir, e_add_def, t_fn_add) == 0);
    assert(ir_set_entity_linkage(ir, e_add_def, IR_LINKAGE_EXTERNAL) == 0);
    assert(tu_table_add_entity(tus, tu_math, e_add_def) == 0);

    SourceRange r_local = { .file_id = f_math_c, .start_byte = 60, .end_byte = 75 };
    EntityID e_local_sum = ir_add_entity(ir, IR_TYPE_VARIABLE, "sum", e_add_def, r_local, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_type_id(ir, e_local_sum, t_int) == 0);
    assert(ir_set_entity_linkage(ir, e_local_sum, IR_LINKAGE_NONE) == 0);
    assert(tu_table_add_entity(tus, tu_math, e_local_sum) == 0);

    /* Verify LCRS lexical scope derivation remains intact */
    EntityID scope_owner = IR_INVALID_ID;
    assert(derive_v1_lexical_scope(ir, e_add_def, &scope_owner) == SCOPE_FILE);
    assert(scope_owner == IR_INVALID_ID);
    assert(derive_v1_lexical_scope(ir, e_local_sum, &scope_owner) == SCOPE_BLOCK);
    assert(scope_owner == e_add_def);

    /*
     * Case 2: Macro-divergent header entity (`extern int shared_buf[BUF_LEN];` in config.h).
     * Different TypeIDs across TUs -> separate EntityIDs preserved in IR.
     */
    SourceRange r_buf = { .file_id = f_config_h, .start_byte = 20, .end_byte = 55 };
    EntityID e_buf_tu1 = ir_add_entity(ir, IR_TYPE_GLOBAL_VARIABLE, "shared_buf", e_tu_math, r_buf, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID e_buf_tu2 = ir_add_entity(ir, IR_TYPE_GLOBAL_VARIABLE, "shared_buf", e_tu_main, r_buf, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(e_buf_tu1 != e_buf_tu2);
    assert(ir_set_entity_type_id(ir, e_buf_tu1, t_buf_64) == 0);
    assert(ir_set_entity_type_id(ir, e_buf_tu2, t_buf_256) == 0);
    assert(ir_set_entity_linkage(ir, e_buf_tu1, IR_LINKAGE_EXTERNAL) == 0);
    assert(ir_set_entity_linkage(ir, e_buf_tu2, IR_LINKAGE_EXTERNAL) == 0);
    assert(tu_table_add_entity(tus, tu_math, e_buf_tu1) == 0);
    assert(tu_table_add_entity(tus, tu_main, e_buf_tu2) == 0);

    /*
     * Case 3: Internal-linkage (`static`) functions with the same name in different TUs.
     * Separate EntityIDs, separate TUs -> separate SymbolIDs in SymbolRegistry.
     */
    EntityID e_helper_tu1 = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "helper", e_tu_math, r_math_tu, IR_PROV_CLANG, IR_STATUS_VALID);
    EntityID e_helper_tu2 = ir_add_entity(ir, IR_TYPE_FUNCTION_DEF, "helper", e_tu_main, r_main_tu, IR_PROV_CLANG, IR_STATUS_VALID);
    assert(ir_set_entity_linkage(ir, e_helper_tu1, IR_LINKAGE_INTERNAL) == 0);
    assert(ir_set_entity_linkage(ir, e_helper_tu2, IR_LINKAGE_INTERNAL) == 0);
    assert(tu_table_add_entity(tus, tu_math, e_helper_tu1) == 0);
    assert(tu_table_add_entity(tus, tu_main, e_helper_tu2) == 0);

    /*
     * Expand canonical `e_add_decl` into per-TU lean SymbolCandidates (no duplicated IREntity fields)
     * and verify idempotent registration into SymbolRegistry.
     */
    size_t add_decl_tu_count = 0;
    const TranslationUnitID* add_decl_tus = tu_table_get_entity_units(tus, e_add_decl, &add_decl_tu_count);
    assert(add_decl_tus != NULL && add_decl_tu_count == 2);

    SymbolID sym_add = SYMBOL_INVALID_ID;
    assert(symbol_registry_create(&registry, &sym_add) == 0);
    assert(symbol_registry_add_entity(&registry, e_add_def, sym_add) == 0);

    for (size_t i = 0; i < add_decl_tu_count; i++) {
        EntityID owner = IR_INVALID_ID;
        SymbolCandidate cand = {
            .entity_id = e_add_decl,
            .unit_id = add_decl_tus[i],
            .scope = derive_v1_lexical_scope(ir, e_add_decl, &owner),
            .scope_owner_id = owner
        };
        const IREntity* ent = ir_get_entity_const(ir, cand.entity_id);
        assert(ent != NULL);
        assert(strcmp(ent->name, "add") == 0);
        assert(ent->linkage == IR_LINKAGE_EXTERNAL);
        assert(cand.scope == SCOPE_FILE);
        assert(cand.unit_id != TU_INVALID_ID);

        /* Both (e_add_decl, tu_math) and (e_add_decl, tu_main) map e_add_decl -> sym_add idempotently */
        assert(symbol_registry_add_entity(&registry, cand.entity_id, sym_add) == 0);
    }

    const SymbolEntry* add_entry = symbol_registry_get(&registry, sym_add);
    assert(add_entry != NULL && add_entry->entity_count == 2);

    /* Internal helpers in different TUs receive distinct SymbolIDs */
    SymbolID sym_helper_1 = SYMBOL_INVALID_ID;
    SymbolID sym_helper_2 = SYMBOL_INVALID_ID;
    assert(symbol_registry_create(&registry, &sym_helper_1) == 0);
    assert(symbol_registry_create(&registry, &sym_helper_2) == 0);
    assert(sym_helper_1 != sym_helper_2);
    assert(symbol_registry_add_entity(&registry, e_helper_tu1, sym_helper_1) == 0);
    assert(symbol_registry_add_entity(&registry, e_helper_tu2, sym_helper_2) == 0);
    /* Enforces 1 EntityID -> at most 1 SymbolID */
    assert(symbol_registry_add_entity(&registry, e_helper_tu1, sym_helper_2) == -1);
    SymbolID found_sym = SYMBOL_INVALID_ID;
    assert(symbol_registry_find_symbol(&registry, e_add_def, &found_sym) == 0 && found_sym == sym_add);
    assert(symbol_registry_find_symbol(&registry, e_add_decl, &found_sym) == 0 && found_sym == sym_add);
    assert(symbol_registry_find_symbol(&registry, e_helper_tu1, &found_sym) == 0 && found_sym == sym_helper_1);
    assert(symbol_registry_find_symbol(&registry, e_helper_tu2, &found_sym) == 0 && found_sym == sym_helper_2);
    assert(symbol_registry_find_symbol(&registry, IR_INVALID_ID, &found_sym) == -1 && found_sym == SYMBOL_INVALID_ID);

    /* Case 4: Untracked standalone header entity yields TU_INVALID_ID and keeps *_UNKNOWN intact */
    EntityID e_orphan_decl = ir_add_entity(ir, IR_TYPE_FUNCTION_DECL, "mystery_fn", IR_INVALID_ID, r_add_decl, IR_PROV_TREE_SITTER, IR_STATUS_VALID);
    assert(symbol_registry_find_symbol(&registry, e_orphan_decl, &found_sym) == -1 && found_sym == SYMBOL_INVALID_ID);
    size_t orphan_tu_count = 99;
    assert(tu_table_get_entity_units(tus, e_orphan_decl, &orphan_tu_count) == NULL);
    assert(orphan_tu_count == 0);
    SymbolCandidate orphan_cand = {
        .entity_id = e_orphan_decl,
        .unit_id = TU_INVALID_ID,
        .scope = derive_v1_lexical_scope(ir, e_orphan_decl, NULL),
        .scope_owner_id = IR_INVALID_ID
    };
    assert(orphan_cand.unit_id == TU_INVALID_ID);
    assert(ir_get_entity_const(ir, orphan_cand.entity_id)->linkage == IR_LINKAGE_UNKNOWN);

    symbol_registry_destroy(&registry);
    tu_table_destroy(tus);
    ir_destroy(ir);
}

int main(void) {
    printf("Running Translation Unit subsystem & architecture tests...\n");
    test_tu_lifecycle_and_validation();
    test_tu_membership_and_removal();
    test_ir_tu_reconciliation_architecture();
    printf("All Translation Unit tests passed successfully!\n");
    return 0;
}
