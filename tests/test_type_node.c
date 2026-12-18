#include <stdio.h>
#include <assert.h>

#include "type_node.h"

int main(void) {
    printf("Running TypeNode and TypeTable unit tests...\n");

    TypeTable* table = type_table_create();
    assert(table != NULL);
    assert(type_table_count(table) == 0);

    /* 1. Builtin types and deduplication */
    TypeID int_t1 = type_table_intern_builtin(table, BUILTIN_INT);
    assert(int_t1 != TYPE_INVALID_ID);
    assert(type_table_count(table) == 1);

    /* Interning BUILTIN_INT again must return the exact same TypeID! */
    TypeID int_t2 = type_table_intern_builtin(table, BUILTIN_INT);
    assert(int_t2 == int_t1);
    assert(type_table_count(table) == 1); /* No duplicates! */

    TypeID char_t = type_table_intern_builtin(table, BUILTIN_CHAR);
    assert(char_t != int_t1);
    assert(type_table_count(table) == 2);

    /* 2. Pointer types and deduplication */
    TypeID ptr_int1 = type_table_intern_pointer(table, int_t1);
    assert(ptr_int1 != TYPE_INVALID_ID);
    assert(type_table_count(table) == 3);

    TypeID ptr_int2 = type_table_intern_pointer(table, int_t1);
    assert(ptr_int2 == ptr_int1);
    assert(type_table_count(table) == 3); /* No duplicate int* */

    /* Pointer to pointer: int** */
    TypeID ptr_ptr_int = type_table_intern_pointer(table, ptr_int1);
    assert(ptr_ptr_int != ptr_int1);
    assert(type_table_count(table) == 4);

    /* 3. Record (struct) types */
    SymbolID point_sym = 100;
    TypeID point_t1 = type_table_intern_record(table, point_sym);
    TypeID point_t2 = type_table_intern_record(table, point_sym);
    assert(point_t1 == point_t2);

    /* 4. Typedef unwrapping / Canonicalization */
    /* typedef uint32_t = unsigned int (let's use int_t1) */
    SymbolID u32_sym = 101;
    TypeID u32_t = type_table_intern_typedef(table, u32_sym, int_t1);
    assert(u32_t != int_t1);
    assert(type_table_get_canonical(table, u32_t) == int_t1);

    /* typedef flags_t = uint32_t */
    SymbolID flags_sym = 102;
    TypeID flags_t = type_table_intern_typedef(table, flags_sym, u32_t);
    assert(flags_t != u32_t);
    /* Canonical unwrapping follows the alias chain: flags_t -> uint32_t -> int */
    assert(type_table_get_canonical(table, flags_t) == int_t1);

    /* Pointer to typedef: uint32_t* should have canonical type int* */
    TypeID ptr_u32 = type_table_intern_pointer(table, u32_t);
    assert(type_table_get_canonical(table, ptr_u32) == ptr_int1);

    /* Function signature canonicalization across typedef chains:
     * flags_t fn(uint32_t, flags_t*) -> canonical int fn(int, int*) */
    TypeID ptr_flags = type_table_intern_pointer(table, flags_t);
    TypeID aliased_params[2] = { u32_t, ptr_flags };
    TypeID raw_params[2]     = { int_t1, ptr_int1 };
    TypeID fn_aliased = type_table_intern_function(table, flags_t, aliased_params, 2);
    TypeID fn_raw     = type_table_intern_function(table, int_t1, raw_params, 2);
    assert(fn_aliased != TYPE_INVALID_ID && fn_raw != TYPE_INVALID_ID);
    assert(fn_aliased != fn_raw); /* Preserves distinct declared typedef TypeIDs */
    assert(type_table_get(table, fn_aliased)->as.function_info.return_type == flags_t);
    assert(type_table_get_canonical(table, fn_aliased) == fn_raw);
    assert(type_table_get_canonical(table, fn_raw) == fn_raw);

    /* Invalid NULL params with non-zero param_count must fail cleanly without NULL dereference */
    assert(type_table_intern_function(table, int_t1, NULL, 2) == TYPE_INVALID_ID);
    assert(type_table_intern_function(table, int_t1, NULL, 0) != TYPE_INVALID_ID);

    /* 5. Cleanup */
    type_table_destroy(table);

    printf("All TypeTable tests passed successfully! Deduplication & canonicalization verified.\n");
    return 0;
}
