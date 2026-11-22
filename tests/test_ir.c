#include <stdio.h>
#include <assert.h>
#include <string.h>

#include "ir.h"

int main(void) {
    printf("Running IR unit tests...\n");

    /* 1. Create IR instance */
    IR* ir = ir_create();
    assert(ir != NULL);
    assert(ir_entity_count(ir) == 0);
    assert(ir_file_count(ir) == 0);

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

    /* Add function 'add' under TU */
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
    assert(fn_id == 2);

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
    assert(param_a == 3);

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
    assert(param_b == 4);

    /* 4. Verify Left-Child Right-Sibling (LCRS) tree wiring */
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

    /* 5. Verify Lookup */
    EntityID found_fn = ir_find_entity_by_name(ir, "add", tu_id);
    assert(found_fn == fn_id);

    EntityID found_param = ir_find_entity_by_name(ir, "b", fn_id);
    assert(found_param == param_b);

    /* 6. Verify Extensions */
    uint32_t ext_id = 42;
    char ext_payload[] = "custom_data";
    int add_ext_res = ir_entity_add_extension(e_param_b, ext_id, ext_payload);
    assert(add_ext_res == 0);

    void* retrieved_payload = ir_entity_get_extension(e_param_b, ext_id);
    assert(retrieved_payload == ext_payload);
    assert(strcmp((char*)retrieved_payload, "custom_data") == 0);

    /* 7. Destroy IR cleanly without leaks */
    ir_destroy(ir);

    printf("All IR unit tests passed successfully!\n");
    return 0;
}
