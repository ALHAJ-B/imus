#include "../../include/file_include.h"
#include "../../include/ir.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define INCLUDE_PATH_BUF_MAX 2048

struct FileIncludeTable {
    FileIncludeEntry* entries;
    size_t count;
    size_t capacity;

    bool* scanned_files;        /* 0-based index: file_id - 1 */
    size_t scanned_capacity;
    size_t scanned_count;
};

static char* dup_cstr(const char* s) {
    if (s == NULL) {
        return NULL;
    }
    size_t len = strlen(s);
    char* copy = (char*)malloc(len + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, s, len + 1);
    return copy;
}

/*
 * Lexical POSIX path normalizer:
 * - Collapses consecutive '/' separators and '.' segments.
 * - Resolves 'dir/..' pairs while preserving leading '../' on relative paths
 *   and preventing '/../' past root on absolute paths.
 */
static int normalize_posix_path(const char* input, char* out, size_t out_size) {
    if (input == NULL || input[0] == '\0' || out == NULL || out_size < 2) {
        return -1;
    }

    char scratch[INCLUDE_PATH_BUF_MAX];
    size_t in_len = strlen(input);
    if (in_len >= sizeof(scratch)) {
        return -1;
    }
    memcpy(scratch, input, in_len + 1);
    for (size_t i = 0; i < in_len; i++) {
        if (scratch[i] == '\\') {
            scratch[i] = '/';
        }
    }

    bool is_abs = scratch[0] == '/';
    const char* segments[256];
    size_t seg_count = 0;

    char* cursor = scratch;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            cursor++;
        }
        if (*cursor == '\0') {
            break;
        }
        char* start = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        if (*cursor == '/') {
            *cursor = '\0';
            cursor++;
        }

        if (strcmp(start, ".") == 0) {
            continue;
        }
        if (strcmp(start, "..") == 0) {
            if (seg_count > 0 && strcmp(segments[seg_count - 1], "..") != 0) {
                seg_count--;
            } else if (!is_abs) {
                if (seg_count >= sizeof(segments) / sizeof(segments[0])) {
                    return -1;
                }
                segments[seg_count++] = "..";
            }
            continue;
        }

        if (seg_count >= sizeof(segments) / sizeof(segments[0])) {
            return -1;
        }
        segments[seg_count++] = start;
    }

    size_t pos = 0;
    if (is_abs) {
        out[pos++] = '/';
    }
    for (size_t i = 0; i < seg_count; i++) {
        size_t slen = strlen(segments[i]);
        if (i > 0) {
            if (pos + 1 >= out_size) {
                return -1;
            }
            out[pos++] = '/';
        }
        if (pos + slen >= out_size) {
            return -1;
        }
        memcpy(out + pos, segments[i], slen);
        pos += slen;
    }
    if (pos == 0) {
        out[pos++] = '.';
    }
    out[pos] = '\0';
    return 0;
}

static int anchor_and_normalize(
    const char* cwd,
    const char* path,
    char* out_rel_norm,
    size_t rel_size,
    char* out_abs_norm,
    size_t abs_size
) {
    if (normalize_posix_path(path, out_rel_norm, rel_size) != 0) {
        return -1;
    }
    if (path[0] == '/') {
        return normalize_posix_path(path, out_abs_norm, abs_size);
    }
    if (cwd == NULL || cwd[0] == '\0') {
        out_abs_norm[0] = '\0';
        return 0;
    }
    char joined[INCLUDE_PATH_BUF_MAX];
    size_t cwd_len = strlen(cwd);
    size_t path_len = strlen(path);
    if (cwd_len + 1 + path_len >= sizeof(joined)) {
        out_abs_norm[0] = '\0';
        return 0;
    }
    memcpy(joined, cwd, cwd_len);
    joined[cwd_len] = '/';
    memcpy(joined + cwd_len + 1, path, path_len + 1);
    if (normalize_posix_path(joined, out_abs_norm, abs_size) != 0) {
        out_abs_norm[0] = '\0';
    }
    return 0;
}

static void extract_dirname(const char* file_path, char* out_dir, size_t out_size) {
    if (file_path == NULL || out_size == 0) {
        return;
    }
    const char* slash = strrchr(file_path, '/');
    if (slash == NULL) {
        out_dir[0] = '.';
        out_dir[1] = '\0';
        return;
    }
    if (slash == file_path) {
        out_dir[0] = '/';
        out_dir[1] = '\0';
        return;
    }
    size_t len = (size_t)(slash - file_path);
    if (len >= out_size) {
        len = out_size - 1;
    }
    memcpy(out_dir, file_path, len);
    out_dir[len] = '\0';
}

typedef struct {
    FileID file_id;
    char rel_norm[INCLUDE_PATH_BUF_MAX];
    char abs_norm[INCLUDE_PATH_BUF_MAX];
} NormalizedFileRecord;

static FileID match_candidate_path(
    const char* candidate,
    const char* cwd,
    const NormalizedFileRecord* records,
    size_t record_count
) {
    if (candidate == NULL || candidate[0] == '\0') {
        return IR_INVALID_FILE_ID;
    }
    char cand_rel[INCLUDE_PATH_BUF_MAX];
    char cand_abs[INCLUDE_PATH_BUF_MAX];
    if (anchor_and_normalize(
            cwd,
            candidate,
            cand_rel,
            sizeof(cand_rel),
            cand_abs,
            sizeof(cand_abs)) != 0) {
        return IR_INVALID_FILE_ID;
    }

    for (size_t i = 0; i < record_count; i++) {
        if (records[i].rel_norm[0] != '\0' &&
            strcmp(cand_rel, records[i].rel_norm) == 0) {
            return records[i].file_id;
        }
        if (cand_abs[0] != '\0' &&
            records[i].abs_norm[0] != '\0' &&
            strcmp(cand_abs, records[i].abs_norm) == 0) {
            return records[i].file_id;
        }
    }
    return IR_INVALID_FILE_ID;
}

static FileID match_joined_path(
    const char* base_dir,
    const char* raw_path,
    const char* cwd,
    const NormalizedFileRecord* records,
    size_t record_count
) {
    if (base_dir == NULL || base_dir[0] == '\0' ||
        raw_path == NULL || raw_path[0] == '\0') {
        return IR_INVALID_FILE_ID;
    }
    char joined[INCLUDE_PATH_BUF_MAX];
    size_t blen = strlen(base_dir);
    size_t rlen = strlen(raw_path);
    if (blen + 1 + rlen >= sizeof(joined)) {
        return IR_INVALID_FILE_ID;
    }
    memcpy(joined, base_dir, blen);
    joined[blen] = '/';
    memcpy(joined + blen + 1, raw_path, rlen + 1);
    return match_candidate_path(joined, cwd, records, record_count);
}

FileIncludeTable* file_include_table_create(void) {
    return (FileIncludeTable*)calloc(1, sizeof(FileIncludeTable));
}

void file_include_table_destroy(FileIncludeTable* table) {
    if (table == NULL) {
        return;
    }
    for (size_t i = 0; i < table->count; i++) {
        free((void*)table->entries[i].raw_path);
        free((void*)table->entries[i].resolved_path);
    }
    free(table->entries);
    free(table->scanned_files);
    free(table);
}

int file_include_table_mark_scanned(FileIncludeTable* table, FileID file_id) {
    if (table == NULL || file_id == IR_INVALID_FILE_ID) {
        return -1;
    }
    size_t index = (size_t)(file_id - 1);
    if (index >= table->scanned_capacity) {
        size_t new_cap = table->scanned_capacity == 0 ? 16 : table->scanned_capacity;
        while (new_cap <= index) {
            new_cap *= 2;
        }
        bool* grown = (bool*)realloc(table->scanned_files, new_cap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        memset(
            grown + table->scanned_capacity,
            0,
            (new_cap - table->scanned_capacity) * sizeof(*grown)
        );
        table->scanned_files = grown;
        table->scanned_capacity = new_cap;
    }
    if (!table->scanned_files[index]) {
        table->scanned_files[index] = true;
        table->scanned_count++;
    }
    return 0;
}

bool file_include_table_is_scanned(const FileIncludeTable* table, FileID file_id) {
    if (table == NULL || file_id == IR_INVALID_FILE_ID) {
        return false;
    }
    size_t index = (size_t)(file_id - 1);
    if (index >= table->scanned_capacity) {
        return false;
    }
    return table->scanned_files[index];
}

size_t file_include_table_scanned_file_count(const FileIncludeTable* table) {
    return table != NULL ? table->scanned_count : 0;
}

IncludeID file_include_table_add(
    FileIncludeTable* table,
    FileID source_file_id,
    IRIncludeKind kind,
    const char* raw_path,
    const char* resolved_path,
    FileID target_file_id,
    IRIncludeResolution resolution,
    SourceRange source_range
) {
    if (table == NULL ||
        source_file_id == IR_INVALID_FILE_ID ||
        kind == IR_INCLUDE_KIND_INVALID ||
        resolution == IR_INCLUDE_RES_INVALID ||
        raw_path == NULL ||
        raw_path[0] == '\0') {
        return INCLUDE_INVALID_ID;
    }

    if (file_include_table_mark_scanned(table, source_file_id) != 0) {
        return INCLUDE_INVALID_ID;
    }

    if (table->count == table->capacity) {
        size_t new_cap = table->capacity == 0 ? 16 : table->capacity * 2;
        FileIncludeEntry* grown = (FileIncludeEntry*)realloc(
            table->entries,
            new_cap * sizeof(*grown)
        );
        if (grown == NULL) {
            return INCLUDE_INVALID_ID;
        }
        table->entries = grown;
        table->capacity = new_cap;
    }

    char* raw_copy = dup_cstr(raw_path);
    if (raw_copy == NULL) {
        return INCLUDE_INVALID_ID;
    }
    char* resolved_copy = NULL;
    if (resolved_path != NULL && resolved_path[0] != '\0') {
        resolved_copy = dup_cstr(resolved_path);
        if (resolved_copy == NULL) {
            free(raw_copy);
            return INCLUDE_INVALID_ID;
        }
    }

    IncludeID id = (IncludeID)(table->count + 1);
    table->entries[table->count++] = (FileIncludeEntry){
        .id = id,
        .source_file_id = source_file_id,
        .target_file_id = target_file_id,
        .kind = kind,
        .resolution = resolution,
        .raw_path = raw_copy,
        .resolved_path = resolved_copy,
        .source_range = source_range
    };
    return id;
}

size_t file_include_table_count(const FileIncludeTable* table) {
    return table != NULL ? table->count : 0;
}

const FileIncludeEntry* file_include_table_get(const FileIncludeTable* table, IncludeID id) {
    if (table == NULL || id == INCLUDE_INVALID_ID || (size_t)id > table->count) {
        return NULL;
    }
    return &table->entries[id - 1];
}

int file_include_table_resolve(
    FileIncludeTable* table,
    const IR* ir,
    const char* project_root,
    const char* const* clang_args,
    int num_clang_args
) {
    if (table == NULL || ir == NULL) {
        return -1;
    }
    if (num_clang_args < 0 || (num_clang_args > 0 && clang_args == NULL)) {
        return -1;
    }
    if (table->count == 0) {
        return 0;
    }

    char cwd[INCLUDE_PATH_BUF_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        cwd[0] = '\0';
    }

    size_t file_count = ir_file_count(ir);
    NormalizedFileRecord* records = NULL;
    if (file_count > 0) {
        records = (NormalizedFileRecord*)calloc(file_count, sizeof(*records));
        if (records == NULL) {
            return -1;
        }
        for (size_t i = 0; i < file_count; i++) {
            FileID fid = (FileID)(i + 1);
            const char* path = ir_get_file_path(ir, fid);
            records[i].file_id = fid;
            if (path != NULL) {
                anchor_and_normalize(
                    cwd,
                    path,
                    records[i].rel_norm,
                    sizeof(records[i].rel_norm),
                    records[i].abs_norm,
                    sizeof(records[i].abs_norm)
                );
            }
        }
    }

    int resolved_project_count = 0;
    for (size_t i = 0; i < table->count; i++) {
        FileIncludeEntry* entry = &table->entries[i];
        if (entry->target_file_id != IR_INVALID_FILE_ID &&
            (size_t)entry->target_file_id <= file_count) {
            entry->resolution = IR_INCLUDE_RES_RESOLVED;
            resolved_project_count++;
            continue;
        }

        FileID matched = IR_INVALID_FILE_ID;

        /* 1. Exact frontend-resolved filesystem path (e.g. libclang clang_getIncludedFile) */
        if (entry->resolved_path != NULL && entry->resolved_path[0] != '\0') {
            matched = match_candidate_path(entry->resolved_path, cwd, records, file_count);
            if (matched != IR_INVALID_FILE_ID) {
                entry->target_file_id = matched;
                entry->resolution = IR_INCLUDE_RES_RESOLVED;
                resolved_project_count++;
                continue;
            }
            /* Frontend found the header on disk outside registered project files */
            entry->target_file_id = IR_INVALID_FILE_ID;
            entry->resolution = IR_INCLUDE_RES_EXTERNAL_SYSTEM;
            continue;
        }

        /* 2. Quoted local include: search relative to including file's directory first */
        if (entry->kind == IR_INCLUDE_KIND_LOCAL) {
            const char* src_path = ir_get_file_path(ir, entry->source_file_id);
            if (src_path != NULL) {
                char src_dir[INCLUDE_PATH_BUF_MAX];
                extract_dirname(src_path, src_dir, sizeof(src_dir));
                matched = match_joined_path(src_dir, entry->raw_path, cwd, records, file_count);
            }
        }

        /* 3. Explicit -I<dir> or -I <dir> compiler include directories */
        for (int a = 0; matched == IR_INVALID_FILE_ID && a < num_clang_args; a++) {
            const char* arg = clang_args[a];
            if (arg == NULL) {
                continue;
            }
            const char* inc_dir = NULL;
            if (strncmp(arg, "-I", 2) == 0) {
                if (arg[2] != '\0') {
                    inc_dir = arg + 2;
                } else if (a + 1 < num_clang_args && clang_args[a + 1] != NULL) {
                    inc_dir = clang_args[++a];
                }
            } else if (strcmp(arg, "-isystem") == 0 &&
                       a + 1 < num_clang_args &&
                       clang_args[a + 1] != NULL) {
                inc_dir = clang_args[++a];
            }
            if (inc_dir != NULL) {
                matched = match_joined_path(inc_dir, entry->raw_path, cwd, records, file_count);
            }
        }

        /* 4. Relative to project_root or direct normalized path */
        if (matched == IR_INVALID_FILE_ID && project_root != NULL && project_root[0] != '\0') {
            matched = match_joined_path(project_root, entry->raw_path, cwd, records, file_count);
        }
        if (matched == IR_INVALID_FILE_ID) {
            matched = match_candidate_path(entry->raw_path, cwd, records, file_count);
        }

        if (matched != IR_INVALID_FILE_ID) {
            entry->target_file_id = matched;
            entry->resolution = IR_INCLUDE_RES_RESOLVED;
            resolved_project_count++;
        } else if (entry->kind == IR_INCLUDE_KIND_SYSTEM) {
            entry->target_file_id = IR_INVALID_FILE_ID;
            entry->resolution = IR_INCLUDE_RES_EXTERNAL_SYSTEM;
        } else {
            entry->target_file_id = IR_INVALID_FILE_ID;
            entry->resolution = IR_INCLUDE_RES_UNRESOLVED;
        }
    }

    free(records);
    return resolved_project_count;
}
