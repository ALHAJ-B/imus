#ifndef FRONTEND_H
#define FRONTEND_H

#include <stddef.h>
#include "ir.h"
#include "ir_entity.h"

/*
 * Tree-sitter C Frontend
 */

/* Parse in-memory C source buffer into the IR */
int parse_c_treesitter(IR* ir, FileID file_id, const char* source_code, size_t length);

/* Convenience wrapper: reads file from disk and parses with Tree-sitter */
int parse_c_treesitter_file(IR* ir, FileID file_id, const char* file_path);

/*
 * Clang C Frontend
 */

/* Parse C source file via libclang into the IR with compiler arguments */
int parse_c_clang(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args
);

#endif /* FRONTEND_H */
