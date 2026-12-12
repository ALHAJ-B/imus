#include <stdio.h>
#include <stdint.h>

typedef uint32_t TypeID;
typedef uint64_t SymbolID;

// 1. The different kinds of "Lego bricks" a type can be
typedef enum {
    TYPE_STRUCT,    // e.g., struct User
    TYPE_POINTER,   // e.g., * (points to another TypeID)
    TYPE_TYPEDEF,   // e.g., UserPtr (alias for another TypeID)
    TYPE_CONST      // e.g., const (wraps another TypeID)
} TypeKind;

// 2. A single "Lego brick" in our Type Table
typedef struct {
    TypeID id;
    TypeKind kind;
    const char *name;      // Human-readable label (for structs/typedefs)
    SymbolID symbol_id;    // Links directly to the Symbol Table!
    TypeID inner_type;     // Arrow pointing to the next brick down (0 if none)
} TypeBrick;

// Our global Type Table (array of bricks)
TypeBrick type_table[10];

// Helper: Walks down through pointers, const, and typedefs to find the root struct
TypeBrick* find_underlying_struct(TypeID start_id) {
    TypeID current = start_id;

    while (current != 0) {
        TypeBrick *brick = &type_table[current];
        printf("  -> Visiting TypeID %u (%s)", brick->id, brick->name);

        if (brick->kind == TYPE_STRUCT) {
            return brick; // Found the actual struct!
        }
        // Otherwise, follow the arrow down to the next brick
        current = brick->inner_type;
    }
    return NULL;
}

int main(void) {
    // Suppose our Symbol Table already gave IDs to these two declarations:
    SymbolID SYM_STRUCT_USER  = 101; // `struct User { ... };` in user.h
    SymbolID SYM_TYPEDEF_UPTR = 102; // `typedef struct User* UserPtr;` in user.h

    // Build the 4 Lego bricks from the bottom up:
    
    // Brick #1: `struct User` (the root struct)
    type_table[1] = (TypeBrick){
        .id = 1, .kind = TYPE_STRUCT, .name = "struct User",
        .symbol_id = SYM_STRUCT_USER, .inner_type = 0
    };

    // Brick #2: `struct User *` (Pointer -> points to Brick #1)
    type_table[2] = (TypeBrick){
        .id = 2, .kind = TYPE_POINTER, .name = "Pointer (*)",
        .symbol_id = 0, .inner_type = 1
    };

    // Brick #3: `UserPtr` (Typedef -> alias for Brick #2)
    type_table[3] = (TypeBrick){
        .id = 3, .kind = TYPE_TYPEDEF, .name = "typedef UserPtr",
        .symbol_id = SYM_TYPEDEF_UPTR, .inner_type = 2
    };

    // Brick #4: `const UserPtr` (Const -> wraps Brick #3)
    type_table[4] = (TypeBrick){
        .id = 4, .kind = TYPE_CONST, .name = "const qualifier",
        .symbol_id = 0, .inner_type = 3
    };

    // Now imagine our IR has a variable: `const UserPtr admin;`
    // Instead of storing a string, `admin` just stores:
    TypeID admin_type_id = 4;

    printf("Analyzing variable `admin` (TypeID %u):", admin_type_id);
    TypeBrick *root = find_underlying_struct(admin_type_id);

    if (root != NULL) {
        printf("Result: `admin` depends on %s (SymbolID %llu)!",  root->name, (unsigned long long)root->symbol_id);
    }

    return 0;
}
