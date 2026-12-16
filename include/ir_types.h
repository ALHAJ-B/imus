#ifndef IR_TYPES_H
#define IR_TYPES_H

#include <stdint.h>

typedef enum {
    IR_TYPE_UNKNOWN = 0,

    /* Top-level structures */
    IR_TYPE_TRANSLATION_UNIT,
    IR_TYPE_FUNCTION,              /* Generic function entity */
    IR_TYPE_FUNCTION_DECL,         /* Function declaration/prototype */
    IR_TYPE_FUNCTION_DEF,          /* Function definition with body */
    IR_TYPE_GLOBAL_VARIABLE,

    /* Types and composite structures (critical for C systems code) */
    IR_TYPE_STRUCT_DEF,            /* struct definition */
    IR_TYPE_UNION_DEF,             /* union definition */
    IR_TYPE_ENUM_DEF,              /* enum definition */
    IR_TYPE_ENUM_MEMBER,           /* enum constant */
    IR_TYPE_FIELD,                 /* struct/union member */
    IR_TYPE_TYPEDEF,               /* typedef alias */

    /* Function structures */
    IR_TYPE_PARAMETER,
    IR_TYPE_VARIABLE,              /* Local variable */

    /* Statements */
    IR_TYPE_COMPOUND_STMT,         /* { ... } block */
    IR_TYPE_DECL_STMT,
    IR_TYPE_IF_STMT,
    IR_TYPE_SWITCH_STMT,
    IR_TYPE_CASE_STMT,
    IR_TYPE_DEFAULT_STMT,
    IR_TYPE_FOR_STMT,
    IR_TYPE_WHILE_STMT,
    IR_TYPE_DO_WHILE_STMT,
    IR_TYPE_RETURN_STMT,
    IR_TYPE_BREAK_STMT,
    IR_TYPE_CONTINUE_STMT,
    IR_TYPE_GOTO_STMT,
    IR_TYPE_LABEL_STMT,
    IR_TYPE_EXPR_STMT,

    /* Expressions */
    IR_TYPE_BINARY_EXPR,
    IR_TYPE_UNARY_EXPR,
    IR_TYPE_CALL_EXPR,
    IR_TYPE_CAST_EXPR,
    IR_TYPE_LITERAL,
    IR_TYPE_REFERENCE_EXPR,         /* Variable / identifier reference */
    IR_TYPE_MEMBER_EXPR,            /* struct.field or ptr->field */
    IR_TYPE_INDEX_EXPR,             /* array[index] */
    IR_TYPE_ASSIGNMENT_EXPR,
    IR_TYPE_CONDITIONAL_EXPR,       /* cond ? then_expr : else_expr */
    IR_TYPE_SIZEOF_EXPR,            /* sizeof(...) / _Alignof(...) (unevaluated operand) */
    IR_TYPE_INIT_LIST_EXPR,         /* { ... } aggregate initializer list */

    /* Preprocessor & comments */
    IR_TYPE_COMMENT,
    IR_TYPE_PREPROC_DIRECTIVE       /* #include, #define, #ifdef */
} IRType;

typedef IRType IRtype;

#endif /* IR_TYPES_H */
