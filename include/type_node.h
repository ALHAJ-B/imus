#ifndef TYPE_NODE_H
#define TYPE_NODE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint32_t TypeID;
typedef uint64_t SymbolID;

#define TYPE_INVALID_ID ((TypeID)0)

typedef enum {
    TYPE_BUILTIN,
    TYPE_POINTER,
    TYPE_CONST,
    TYPE_ARRAY,
    TYPE_RECORD,     /* struct, union, enum */
    TYPE_TYPEDEF,
    TYPE_FUNCTION
} TypeKind;

typedef enum {
    BUILTIN_VOID,
    BUILTIN_CHAR,
    BUILTIN_SHORT,
    BUILTIN_INT,
    BUILTIN_LONG,
    BUILTIN_LONG_LONG,
    BUILTIN_FLOAT,
    BUILTIN_DOUBLE,
    BUILTIN_BOOL,
    BUILTIN_SIGNED_CHAR,
    BUILTIN_UNSIGNED_CHAR,
    BUILTIN_UNSIGNED_SHORT,
    BUILTIN_UNSIGNED_INT,
    BUILTIN_UNSIGNED_LONG,
    BUILTIN_UNSIGNED_LONG_LONG,
    BUILTIN_LONG_DOUBLE
} BuiltinKind;

typedef struct {
    TypeID id;
    TypeKind kind;
    TypeID canonical_id; /* Unwrapped base type (e.g. typedef flags_t -> uint32_t -> unsigned int) */

    union {
        BuiltinKind builtin;       /* TYPE_BUILTIN */
        TypeID inner_type;         /* TYPE_POINTER, TYPE_CONST */
        SymbolID symbol_id;        /* TYPE_RECORD (points to struct/union symbol) */

        struct {
            TypeID elem;
            int64_t size;          /* -1 for incomplete/unspecified size, e.g. int[] */
        } array;                   /* TYPE_ARRAY */

        struct {
            SymbolID symbol_id;
            TypeID aliased_type;
        } typedef_info;            /* TYPE_TYPEDEF */

        struct {
            TypeID return_type;
            TypeID* params;
            uint32_t param_count;
        } function_info;           /* TYPE_FUNCTION */
    } as;
} TypeNode;

/*
 * ============================================================================
 * Type Table / Registry Interface (Deduplication & Interning)
 * ============================================================================
 * Because multiple files will declare the exact same types (e.g., int, char*,
 * uint32_t, or struct Point*), the TypeTable acts as an "interning" cache.
 *
 * If a type already exists in the table, the intern functions return the
 * existing TypeID instead of creating a duplicate node.
 */

typedef struct TypeTable TypeTable;

/* Lifecycle */
TypeTable* type_table_create(void);
void type_table_destroy(TypeTable* table);

/* Equality: returns true if two type nodes represent the exact same type */
bool type_node_equals(const TypeNode* a, const TypeNode* b);

/*
 * Deduplication / Interning Helpers:
 * These check the table for an existing matching type. If found, they return
 * its existing TypeID. If not found, they allocate a new TypeNode, store it,
 * and return its new TypeID.
 */
TypeID type_table_intern_builtin(TypeTable* table, BuiltinKind builtin);
TypeID type_table_intern_pointer(TypeTable* table, TypeID inner_type);
TypeID type_table_intern_const(TypeTable* table, TypeID inner_type);
TypeID type_table_intern_array(TypeTable* table, TypeID elem_type, int64_t size);
TypeID type_table_intern_record(TypeTable* table, SymbolID symbol_id);
TypeID type_table_intern_typedef(TypeTable* table, SymbolID symbol_id, TypeID aliased_type);
TypeID type_table_intern_function(
    TypeTable* table,
    TypeID return_type,
    const TypeID* params,
    uint32_t param_count
);

/* Query */
const TypeNode* type_table_get(const TypeTable* table, TypeID id);
TypeID type_table_get_canonical(const TypeTable* table, TypeID id);
size_t type_table_count(const TypeTable* table);

#endif /* TYPE_NODE_H */
