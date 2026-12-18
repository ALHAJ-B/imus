#ifndef FILE_INCLUDE_H
#define FILE_INCLUDE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ir_base.h"

typedef struct IR IR;

typedef uint32_t IncludeID;
#define INCLUDE_INVALID_ID ((IncludeID)0)

typedef enum {
    IR_INCLUDE_KIND_INVALID = 0,
    IR_INCLUDE_KIND_LOCAL = 1,      /* #include "..." */
    IR_INCLUDE_KIND_SYSTEM,         /* #include <...> */
    IR_INCLUDE_KIND_UNKNOWN         /* Macro / computed #include */
} IRIncludeKind;

typedef enum {
    IR_INCLUDE_RES_INVALID = 0,
    IR_INCLUDE_RES_RESOLVED = 1,        /* Matched to a registered FileID in IR */
    IR_INCLUDE_RES_EXTERNAL_SYSTEM,     /* External or system header outside project IR */
    IR_INCLUDE_RES_UNRESOLVED           /* Target file could not be resolved (UNKNOWN) */
} IRIncludeResolution;

typedef struct {
    IncludeID id;                       /* 1-based ID */
    FileID source_file_id;              /* Including file in IR */
    FileID target_file_id;              /* Resolved project FileID, or IR_INVALID_FILE_ID (0) */
    IRIncludeKind kind;
    IRIncludeResolution resolution;
    const char* raw_path;               /* Header spelling inside "" or <> */
    const char* resolved_path;          /* Optional filesystem path from frontend, or NULL */
    SourceRange source_range;           /* Location of #include directive in source_file_id */
} FileIncludeEntry;

typedef struct FileIncludeTable FileIncludeTable;

/* Lifecycle */
FileIncludeTable* file_include_table_create(void);
void file_include_table_destroy(FileIncludeTable* table);

/*
 * Track which FileIDs have been scanned for #include directives so downstream
 * consumers and exporters distinguish UNKNOWN (never scanned) from NONE (0 includes).
 */
int file_include_table_mark_scanned(FileIncludeTable* table, FileID file_id);
bool file_include_table_is_scanned(const FileIncludeTable* table, FileID file_id);
size_t file_include_table_scanned_file_count(const FileIncludeTable* table);

/* Add and query include directives (1-based IncludeID; 0 = INCLUDE_INVALID_ID) */
IncludeID file_include_table_add(
    FileIncludeTable* table,
    FileID source_file_id,
    IRIncludeKind kind,
    const char* raw_path,
    const char* resolved_path,
    FileID target_file_id,
    IRIncludeResolution resolution,
    SourceRange source_range
);

size_t file_include_table_count(const FileIncludeTable* table);
const FileIncludeEntry* file_include_table_get(const FileIncludeTable* table, IncludeID id);

/*
 * Resolve target_file_id and resolution across recorded include entries against
 * files registered in `ir`, using frontend `resolved_path` when available, relative
 * lookup from the including file's directory, `-I` arguments from `clang_args`,
 * and `project_root`. Returns the number of entries resolved to a project FileID,
 * or -1 on invalid arguments or allocation failure.
 */
int file_include_table_resolve(
    FileIncludeTable* table,
    const IR* ir,
    const char* project_root,
    const char* const* clang_args,
    int num_clang_args
);

#endif /* FILE_INCLUDE_H */
