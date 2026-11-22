# Structural Extraction Test Fixtures & Expected Entities

This document defines the ground-truth contract for Week 1 structural extraction. Both the **Tree-sitter** and **Clang** frontends must extract these exact structural entities into the common IR, establishing parity across parsers before any downstream graph or behavioral analysis begins.

> [!NOTE]
> **Scope Boundary:** These fixtures test **structural extraction** (translation units, declarations, definitions, composite types, fields, parameters, variables, and high-level control blocks). They deliberately do not evaluate fine-grained sub-expressions (arithmetic operators, literal values) in this milestone.

---

## Fixture 1: `basic.c`
**Focus:** Global variables, function definitions, parameters, local variables, and return statements.

```c
int global_count = 10;

int add(int a, int b) {
    int result = a + b;
    return result;
}

void reset(void) {
    global_count = 0;
}
```

### Expected Entity Contract

| Entity Name | IRType | Parent Entity | Notes |
| :--- | :--- | :--- | :--- |
| `translation_unit` | `IR_TYPE_TRANSLATION_UNIT` | `IR_INVALID_ID` (Root) | File-level root container |
| `global_count` | `IR_TYPE_GLOBAL_VARIABLE` | `translation_unit` | Top-level variable |
| `add` | `IR_TYPE_FUNCTION_DEF` | `translation_unit` | Function definition with body |
| `a` | `IR_TYPE_PARAMETER` | `add` | First parameter |
| `b` | `IR_TYPE_PARAMETER` | `add` | Second parameter |
| `result` | `IR_TYPE_VARIABLE` | `add` | Local variable inside `add` |
| `reset` | `IR_TYPE_FUNCTION_DEF` | `translation_unit` | Void parameter function definition |

---

## Fixture 2: `structures.c`
**Focus:** Composite types, typedefs, enums, struct members/fields, and function prototypes (declarations).

```c
typedef unsigned int uint32_t;

enum LogLevel {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_ERROR
};

struct Point {
    int x;
    int y;
};

typedef struct Node {
    uint32_t id;
    struct Point location;
    struct Node *next;
} Node;

Node *create_node(uint32_t id, int x, int y);
```

### Expected Entity Contract

| Entity Name | IRType | Parent Entity | Notes |
| :--- | :--- | :--- | :--- |
| `translation_unit` | `IR_TYPE_TRANSLATION_UNIT` | `IR_INVALID_ID` (Root) | File-level root container |
| `uint32_t` | `IR_TYPE_TYPEDEF` | `translation_unit` | Scalar typedef alias |
| `LogLevel` | `IR_TYPE_ENUM_DEF` | `translation_unit` | Named enum definition |
| `LOG_DEBUG` | `IR_TYPE_ENUM_MEMBER` | `LogLevel` | Enum member (explicit value) |
| `LOG_INFO` | `IR_TYPE_ENUM_MEMBER` | `LogLevel` | Enum member (implicit value) |
| `LOG_ERROR` | `IR_TYPE_ENUM_MEMBER` | `LogLevel` | Enum member (implicit value) |
| `Point` | `IR_TYPE_STRUCT_DEF` | `translation_unit` | Named struct definition |
| `x` | `IR_TYPE_FIELD` | `Point` | Member of `Point` |
| `y` | `IR_TYPE_FIELD` | `Point` | Member of `Point` |
| `Node` | `IR_TYPE_STRUCT_DEF` | `translation_unit` | Underlying struct tag |
| `id` | `IR_TYPE_FIELD` | `Node` (struct) | Member of `Node` |
| `location` | `IR_TYPE_FIELD` | `Node` (struct) | Nested composite field |
| `next` | `IR_TYPE_FIELD` | `Node` (struct) | Self-referential pointer field |
| `Node` | `IR_TYPE_TYPEDEF` | `translation_unit` | Typedef alias for `struct Node` |
| `create_node` | `IR_TYPE_FUNCTION_DECL` | `translation_unit` | Function prototype (no body) |
| `id` | `IR_TYPE_PARAMETER` | `create_node` | Parameter 1 |
| `x` | `IR_TYPE_PARAMETER` | `create_node` | Parameter 2 |
| `y` | `IR_TYPE_PARAMETER` | `create_node` | Parameter 3 |

---

## Fixture 3: `control_flow.c`
**Focus:** Control structures (`for`, `if`/`else`), scoped loop variables, nested blocks, and jump statements (`continue`).

```c
int classify_and_accumulate(int *values, int length, int threshold) {
    int total = 0;

    for (int i = 0; i < length; i++) {
        int current = values[i];

        if (current > threshold) {
            total += current;
        } else if (current < 0) {
            continue;
        } else {
            total += 1;
        }
    }

    return total;
}
```

### Expected Entity Contract

| Entity Name | IRType | Parent Entity | Notes |
| :--- | :--- | :--- | :--- |
| `translation_unit` | `IR_TYPE_TRANSLATION_UNIT` | `IR_INVALID_ID` (Root) | File-level root container |
| `classify_and_accumulate` | `IR_TYPE_FUNCTION_DEF` | `translation_unit` | Function definition |
| `values` | `IR_TYPE_PARAMETER` | `classify_and_accumulate` | Pointer parameter |
| `length` | `IR_TYPE_PARAMETER` | `classify_and_accumulate` | Integer parameter |
| `threshold` | `IR_TYPE_PARAMETER` | `classify_and_accumulate` | Integer parameter |
| `total` | `IR_TYPE_VARIABLE` | `classify_and_accumulate` | Function-scoped accumulator |
| `NULL` (or `"for"`) | `IR_TYPE_LOOP_STMT` | `classify_and_accumulate` | Loop construct |
| `i` | `IR_TYPE_VARIABLE` | `IR_TYPE_LOOP_STMT` | Loop induction variable |
| `current` | `IR_TYPE_VARIABLE` | `IR_TYPE_LOOP_STMT` | Body-scoped local variable |
| `NULL` (or `"if"`) | `IR_TYPE_IF_STMT` | `IR_TYPE_LOOP_STMT` | Conditional branch construct |
