#ifndef FRONTEND_H
#define FRONTEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ir.h"
#include "ir_entity.h"
#include "translation/translation_unit.h"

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

/* Sub-phase wall-clock breakdown (nanoseconds) for a single parse_c_clang_timed() call */
typedef struct {
    uint64_t libclang_parse_ns;   /* clang_createIndex + clang_parseTranslationUnit + diagnostics (Phases 1-7) */
    uint64_t imus_extract_ns;     /* clang_visitChildren AST walk + IR/TypeTable/Include extraction */
    uint64_t libclang_dispose_ns; /* clang_disposeTranslationUnit + clang_disposeIndex teardown */
} ClangParseTimings;

/* Parse C source file via libclang into the IR with optional sub-phase timing breakdown */
int parse_c_clang_timed(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args,
    ClangParseTimings* out_timings
);

/* Parse C source file via libclang into the IR with compiler arguments */
int parse_c_clang(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args
);

/* Per-file diagnostic report populated by parse_c_clang_batch() */
typedef struct {
    const char* path;
    FileID file_id;
    bool is_header;
    bool ok;
    bool parsed_as_tu;          /* true for .c TUs and orphan .h; false for headers extracted in a .c TU */
    size_t entities_added;
    ClangParseTimings timings;
} ClangBatchFileReport;

/* Aggregate timing & parallelism report for parse_c_clang_batch() */
typedef struct {
    uint64_t wall_ns;             /* End-to-end batch wall time */
    uint64_t libclang_parse_ns;   /* Sum of worker libclang Phases 1-7 time across all parsed TUs */
    uint64_t imus_extract_ns;     /* Sum of worker IMUS AST extraction time across all parsed TUs */
    uint64_t libclang_dispose_ns; /* Sum of worker libclang teardown time across all parsed TUs */
    uint64_t merge_ns;            /* Main-thread deterministic IR/TypeTable/TUTable merge time */
    size_t worker_threads;        /* Number of worker threads spawned */
    size_t tus_parsed;            /* Total libclang TUs parsed (.c TUs + orphan .h fallbacks) */
    size_t orphan_headers;        /* Number of .h files parsed via orphan fallback */
    size_t files_ingested;        /* Total valid project files ingested (.c + .h) */
    size_t files_failed;          /* Total failed or partial project files */
} ClangBatchTimings;

/*
 * Batch Clang frontend:
 * - Parses only .c translation units in parallel (one CXIndex per worker thread) into
 *   private per-TU staging IRs, extracting project-scoped .h headers via a per-TU CXFile cache.
 * - Merges staged results into `ir` (and optional `tu_table`) on the main thread in
 *   deterministic sorted order, deduplicating shared project headers.
 * - Falls back to parsing any unreferenced (orphan) .h files not included by any .c TU.
 */
int parse_c_clang_batch(
    IR* ir,
    TUTable* tu_table,
    const FileID* file_ids,
    const char* const* file_paths,
    size_t file_count,
    const char* const* clang_args,
    int num_args,
    size_t num_threads,
    ClangBatchFileReport* out_file_reports,
    ClangBatchTimings* out_timings
);

#endif /* FRONTEND_H */
