#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#if !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include "frontend.h"

#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <clang-c/Index.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/*
 * ============================================================================
 * Per-TU O(1) Type-Cursor Cache (Eliminates O(N^2) Global IR Scans)
 * ============================================================================
 */
typedef struct {
    CXCursor decl_cursor;
    uint32_t hash;
    EntityID entity_id; /* IR_INVALID_ID caches known negative hits (e.g. system typedefs) */
    bool occupied;
} ClangTypeCacheSlot;

typedef struct {
    ClangTypeCacheSlot* slots;
    size_t capacity;
    size_t count;
} ClangTypeEntityCache;

static int clang_type_cache_init(ClangTypeEntityCache* cache, size_t initial_cap) {
    size_t cap = 256;
    while (cap < initial_cap) {
        cap *= 2;
    }
    cache->slots = (ClangTypeCacheSlot*)calloc(cap, sizeof(ClangTypeCacheSlot));
    if (cache->slots == NULL) {
        cache->capacity = 0;
        cache->count = 0;
        return -1;
    }
    cache->capacity = cap;
    cache->count = 0;
    return 0;
}

static void clang_type_cache_destroy(ClangTypeEntityCache* cache) {
    if (cache == NULL) return;
    free(cache->slots);
    cache->slots = NULL;
    cache->capacity = 0;
    cache->count = 0;
}

static int clang_type_cache_grow(ClangTypeEntityCache* cache) {
    size_t new_cap = cache->capacity == 0 ? 256 : cache->capacity * 2;
    ClangTypeCacheSlot* new_slots = (ClangTypeCacheSlot*)calloc(new_cap, sizeof(ClangTypeCacheSlot));
    if (new_slots == NULL) {
        return -1;
    }
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < cache->capacity; i++) {
        if (!cache->slots[i].occupied) continue;
        size_t idx = (size_t)cache->slots[i].hash & mask;
        while (new_slots[idx].occupied) {
            idx = (idx + 1) & mask;
        }
        new_slots[idx] = cache->slots[i];
    }
    free(cache->slots);
    cache->slots = new_slots;
    cache->capacity = new_cap;
    return 0;
}

static bool clang_type_cache_lookup(
    const ClangTypeEntityCache* cache,
    CXCursor decl,
    EntityID* out_entity_id
) {
    if (cache == NULL || cache->slots == NULL || cache->capacity == 0) {
        return false;
    }
    uint32_t h = clang_hashCursor(decl);
    size_t mask = cache->capacity - 1;
    size_t idx = (size_t)h & mask;
    for (size_t probe = 0; probe < cache->capacity; probe++) {
        const ClangTypeCacheSlot* slot = &cache->slots[idx];
        if (!slot->occupied) {
            return false;
        }
        if (slot->hash == h && clang_equalCursors(slot->decl_cursor, decl)) {
            if (out_entity_id != NULL) {
                *out_entity_id = slot->entity_id;
            }
            return true;
        }
        idx = (idx + 1) & mask;
    }
    return false;
}

static void clang_type_cache_put(
    ClangTypeEntityCache* cache,
    CXCursor decl,
    EntityID entity_id
) {
    if (cache == NULL || cache->slots == NULL) {
        return;
    }
    if ((cache->count + 1) * 10 >= cache->capacity * 7) {
        if (clang_type_cache_grow(cache) != 0) {
            return;
        }
    }
    uint32_t h = clang_hashCursor(decl);
    size_t mask = cache->capacity - 1;
    size_t idx = (size_t)h & mask;
    while (cache->slots[idx].occupied) {
        if (cache->slots[idx].hash == h &&
            clang_equalCursors(cache->slots[idx].decl_cursor, decl)) {
            if (cache->slots[idx].entity_id == IR_INVALID_ID) {
                cache->slots[idx].entity_id = entity_id;
            }
            return;
        }
        idx = (idx + 1) & mask;
    }
    cache->slots[idx].decl_cursor = decl;
    cache->slots[idx].hash = h;
    cache->slots[idx].entity_id = entity_id;
    cache->slots[idx].occupied = true;
    cache->count++;
}

/*
 * ============================================================================
 * Project File Index & Per-TU CXFile Decision Cache
 * ============================================================================
 */
typedef struct {
    FileID file_id;
    const char* path;
    char* real_path;
    const char* basename;
    bool is_header;
} ClangProjectFileEntry;

typedef struct {
    ClangProjectFileEntry* entries;
    size_t count;
    FileID max_file_id;
    size_t* index_by_fid; /* Maps FileID -> index in entries[], or SIZE_MAX */
} ClangProjectFileIndex;

typedef enum {
    CLANG_FILE_DECISION_SKIP = 0,
    CLANG_FILE_DECISION_MAIN = 1,
    CLANG_FILE_DECISION_PROJECT_HDR = 2
} ClangFileDecision;

typedef struct {
    CXFile cx_file;
    ClangFileDecision decision;
    FileID file_id;
    EntityID tu_entity_id;
    char* source_buf;
    size_t source_len;
    bool occupied;
} ClangFileCacheEntry;

typedef struct {
    ClangFileCacheEntry* slots;
    size_t capacity;
    size_t count;
    IR* ir;
    CXTranslationUnit tu;
    CXFile main_cx_file;
    FileID main_file_id;
    EntityID main_tu_entity_id;
    const char* main_source_buf;
    size_t main_source_len;
    const ClangProjectFileIndex* project_index;
    const bool* error_by_fid; /* Optional array indexed by FileID */
} ClangFileCache;

/*
 * ============================================================================
 * Clang AST Visitor Context
 * ============================================================================
 * State passed to clang_visitChildren during recursive AST traversal.
 */
typedef struct {
    IR* ir;
    CXTranslationUnit tu;
    FileID file_id;
    EntityID current_parent_id;
    const char* target_file_path;
    const char* source_buf;
    size_t source_len;
    IRChildRole pending_role;
    bool emit_stmt_expr;
    bool is_tu_root;
    ClangTypeEntityCache* type_cache;
    ClangFileCache* file_cache;
} ClangVisitorCtx;

static char* clang_read_file_bytes(const char* file_path, size_t* out_len) {
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (file_path == NULL) {
        return NULL;
    }
    FILE* fp = fopen(file_path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    char* buf = (char*)malloc((size_t)sz + 1);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    if (out_len != NULL) {
        *out_len = n;
    }
    return buf;
}

static IRIncludeKind clang_detect_include_kind(
    const char* source_buf,
    size_t source_len,
    SourceRange range
) {
    if (source_buf == NULL || range.start_byte >= source_len) {
        return IR_INCLUDE_KIND_UNKNOWN;
    }
    size_t end = range.end_byte <= source_len ? (size_t)range.end_byte : source_len;
    for (size_t i = (size_t)range.start_byte; i < end; i++) {
        if (source_buf[i] == '<') {
            return IR_INCLUDE_KIND_SYSTEM;
        }
        if (source_buf[i] == '"') {
            return IR_INCLUDE_KIND_LOCAL;
        }
        if (source_buf[i] == '\n') {
            break;
        }
    }
    return IR_INCLUDE_KIND_UNKNOWN;
}

/*
 * Convert a CXSourceLocation to our canonical SourceRange.
 */
static SourceRange clang_loc_to_range(CXCursor cursor, FileID file_id) {
    CXSourceRange cx_range = clang_getCursorExtent(cursor);
    CXSourceLocation start_loc = clang_getRangeStart(cx_range);
    CXSourceLocation end_loc = clang_getRangeEnd(cx_range);

    unsigned start_line = 0, start_col = 0, start_offset = 0;
    unsigned end_line = 0, end_col = 0, end_offset = 0;

    clang_getSpellingLocation(start_loc, NULL, &start_line, &start_col, &start_offset);
    clang_getSpellingLocation(end_loc, NULL, &end_line, &end_col, &end_offset);

    SourceRange range = {
        .file_id = file_id,
        .start_byte = (uint64_t)start_offset,
        .end_byte = (uint64_t)end_offset,
        .start_line = (uint32_t)start_line,
        .start_col = (uint32_t)start_col,
        .end_line = (uint32_t)end_line,
        .end_col = (uint32_t)end_col
    };

    return range;
}

static IRType clang_type_entity_kind(CXCursor cursor) {
    switch (clang_getCursorKind(cursor)) {
        case CXCursor_TypedefDecl: return IR_TYPE_TYPEDEF;
        case CXCursor_StructDecl: return IR_TYPE_STRUCT_DEF;
        case CXCursor_UnionDecl: return IR_TYPE_UNION_DEF;
        case CXCursor_EnumDecl: return IR_TYPE_ENUM_DEF;
        default: return IR_TYPE_UNKNOWN;
    }
}

static const char* clang_path_basename(const char* path) {
    if (path == NULL) {
        return NULL;
    }
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static FileID clang_match_registered_file(const IR* ir, CXFile cx_file) {
    if (ir == NULL || cx_file == NULL) {
        return IR_INVALID_FILE_ID;
    }

    CXString file_name_cx = clang_getFileName(cx_file);
    const char* decl_path = clang_getCString(file_name_cx);
    if (decl_path == NULL || decl_path[0] == '\0') {
        clang_disposeString(file_name_cx);
        return IR_INVALID_FILE_ID;
    }

    size_t file_count = ir_file_count(ir);
    for (FileID fid = 1; fid <= (FileID)file_count; fid++) {
        const char* reg_path = ir_get_file_path(ir, fid);
        if (reg_path != NULL && strcmp(reg_path, decl_path) == 0) {
            clang_disposeString(file_name_cx);
            return fid;
        }
    }

    const char* decl_base = clang_path_basename(decl_path);
    FileID basename_match = IR_INVALID_FILE_ID;
    size_t basename_matches = 0;
    for (FileID fid = 1; fid <= (FileID)file_count; fid++) {
        const char* reg_path = ir_get_file_path(ir, fid);
        const char* reg_base = clang_path_basename(reg_path);
        if (reg_base != NULL && decl_base != NULL && strcmp(reg_base, decl_base) == 0) {
            basename_match = fid;
            basename_matches++;
        }
    }

    clang_disposeString(file_name_cx);
    return basename_matches == 1 ? basename_match : IR_INVALID_FILE_ID;
}

static bool clang_is_header_path(const char* path) {
    if (path == NULL) return false;
    size_t len = strlen(path);
    return len >= 3 && strcmp(path + len - 2, ".h") == 0;
}

static size_t clang_ptr_hash(const void* ptr) {
    uintptr_t v = (uintptr_t)ptr;
    v ^= v >> 16;
    v *= (uintptr_t)0x45d9f3bU;
    v ^= v >> 16;
    return (size_t)v;
}

static int clang_project_index_init(
    ClangProjectFileIndex* idx,
    const FileID* file_ids,
    const char* const* file_paths,
    size_t file_count
) {
    memset(idx, 0, sizeof(*idx));
    if (file_count == 0) return 0;

    idx->entries = (ClangProjectFileEntry*)calloc(file_count, sizeof(ClangProjectFileEntry));
    if (idx->entries == NULL) return -1;
    idx->count = file_count;

    FileID max_fid = 0;
    for (size_t i = 0; i < file_count; i++) {
        if (file_ids[i] > max_fid) max_fid = file_ids[i];
    }
    idx->max_file_id = max_fid;
    idx->index_by_fid = (size_t*)malloc(((size_t)max_fid + 1) * sizeof(size_t));
    if (idx->index_by_fid == NULL) {
        free(idx->entries);
        memset(idx, 0, sizeof(*idx));
        return -1;
    }
    for (size_t i = 0; i <= (size_t)max_fid; i++) {
        idx->index_by_fid[i] = SIZE_MAX;
    }

    for (size_t i = 0; i < file_count; i++) {
        idx->entries[i].file_id = file_ids[i];
        idx->entries[i].path = file_paths[i];
        idx->entries[i].basename = clang_path_basename(file_paths[i]);
        idx->entries[i].is_header = clang_is_header_path(file_paths[i]);
        char resolved[PATH_MAX];
        if (file_paths[i] != NULL && realpath(file_paths[i], resolved) != NULL) {
            idx->entries[i].real_path = strdup(resolved);
        } else if (file_paths[i] != NULL) {
            idx->entries[i].real_path = strdup(file_paths[i]);
        }
        if (file_ids[i] <= max_fid) {
            idx->index_by_fid[file_ids[i]] = i;
        }
    }
    return 0;
}

static void clang_project_index_destroy(ClangProjectFileIndex* idx) {
    if (idx == NULL) return;
    if (idx->entries != NULL) {
        for (size_t i = 0; i < idx->count; i++) {
            free(idx->entries[i].real_path);
        }
        free(idx->entries);
    }
    free(idx->index_by_fid);
    memset(idx, 0, sizeof(*idx));
}

static const ClangProjectFileEntry* clang_project_index_match_cxfile(
    const ClangProjectFileIndex* idx,
    CXFile cx_file
) {
    if (idx == NULL || cx_file == NULL || idx->count == 0) {
        return NULL;
    }
    CXString fname_cx = clang_getFileName(cx_file);
    const char* raw_path = clang_getCString(fname_cx);
    if (raw_path == NULL || raw_path[0] == '\0') {
        clang_disposeString(fname_cx);
        return NULL;
    }

    /* Fast exact string match */
    for (size_t i = 0; i < idx->count; i++) {
        if (idx->entries[i].path != NULL && strcmp(idx->entries[i].path, raw_path) == 0) {
            clang_disposeString(fname_cx);
            return &idx->entries[i];
        }
    }

    /* Canonical realpath match (handles ./include/foo.h vs /abs/include/foo.h vs include/../include/foo.h) */
    char resolved[PATH_MAX];
    const char* cmp_path = (realpath(raw_path, resolved) != NULL) ? resolved : raw_path;
    for (size_t i = 0; i < idx->count; i++) {
        if (idx->entries[i].real_path != NULL && strcmp(idx->entries[i].real_path, cmp_path) == 0) {
            clang_disposeString(fname_cx);
            return &idx->entries[i];
        }
    }

    clang_disposeString(fname_cx);
    return NULL;
}

static void clang_enrich_entity_semantics(
    IR* ir,
    EntityID entity_id,
    CXCursor cursor,
    IRType entity_type,
    IRChildRole role
);

static int clang_file_cache_init(
    ClangFileCache* cache,
    IR* ir,
    CXTranslationUnit tu,
    CXFile main_cx_file,
    FileID main_file_id,
    EntityID main_tu_entity_id,
    const char* main_source_buf,
    size_t main_source_len,
    const ClangProjectFileIndex* project_index,
    const bool* error_by_fid
) {
    memset(cache, 0, sizeof(*cache));
    size_t cap = 256;
    cache->slots = (ClangFileCacheEntry*)calloc(cap, sizeof(ClangFileCacheEntry));
    if (cache->slots == NULL) {
        return -1;
    }
    cache->capacity = cap;
    cache->ir = ir;
    cache->tu = tu;
    cache->main_cx_file = main_cx_file;
    cache->main_file_id = main_file_id;
    cache->main_tu_entity_id = main_tu_entity_id;
    cache->main_source_buf = main_source_buf;
    cache->main_source_len = main_source_len;
    cache->project_index = project_index;
    cache->error_by_fid = error_by_fid;
    return 0;
}

static void clang_file_cache_destroy(ClangFileCache* cache) {
    if (cache == NULL) return;
    if (cache->slots != NULL) {
        for (size_t i = 0; i < cache->capacity; i++) {
            if (cache->slots[i].occupied &&
                cache->slots[i].decision == CLANG_FILE_DECISION_PROJECT_HDR) {
                free(cache->slots[i].source_buf);
            }
        }
        free(cache->slots);
    }
    memset(cache, 0, sizeof(*cache));
}

static int clang_file_cache_grow(ClangFileCache* cache) {
    size_t new_cap = cache->capacity == 0 ? 256 : cache->capacity * 2;
    ClangFileCacheEntry* new_slots = (ClangFileCacheEntry*)calloc(new_cap, sizeof(ClangFileCacheEntry));
    if (new_slots == NULL) return -1;
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < cache->capacity; i++) {
        if (!cache->slots[i].occupied) continue;
        size_t idx = clang_ptr_hash(cache->slots[i].cx_file) & mask;
        while (new_slots[idx].occupied) {
            idx = (idx + 1) & mask;
        }
        new_slots[idx] = cache->slots[i];
    }
    free(cache->slots);
    cache->slots = new_slots;
    cache->capacity = new_cap;
    return 0;
}

static ClangFileCacheEntry* clang_file_cache_resolve(
    ClangFileCache* cache,
    CXFile cx_file
) {
    if (cache == NULL || cache->slots == NULL || cx_file == NULL) {
        return NULL;
    }

    size_t mask = cache->capacity - 1;
    size_t idx = clang_ptr_hash(cx_file) & mask;
    for (size_t probe = 0; probe < cache->capacity; probe++) {
        ClangFileCacheEntry* slot = &cache->slots[idx];
        if (!slot->occupied) {
            break;
        }
        if (slot->cx_file == cx_file || clang_File_isEqual(slot->cx_file, cx_file)) {
            return slot;
        }
        idx = (idx + 1) & mask;
    }

    if ((cache->count + 1) * 10 >= cache->capacity * 7) {
        if (clang_file_cache_grow(cache) != 0) {
            return NULL;
        }
        mask = cache->capacity - 1;
        idx = clang_ptr_hash(cx_file) & mask;
        while (cache->slots[idx].occupied) {
            idx = (idx + 1) & mask;
        }
    }

    ClangFileCacheEntry* slot = &cache->slots[idx];
    memset(slot, 0, sizeof(*slot));
    slot->cx_file = cx_file;
    slot->occupied = true;
    cache->count++;

    if (cache->main_cx_file != NULL &&
        (cx_file == cache->main_cx_file || clang_File_isEqual(cx_file, cache->main_cx_file))) {
        slot->decision = CLANG_FILE_DECISION_MAIN;
        slot->file_id = cache->main_file_id;
        slot->tu_entity_id = cache->main_tu_entity_id;
        slot->source_buf = (char*)cache->main_source_buf;
        slot->source_len = cache->main_source_len;
        return slot;
    }

    const ClangProjectFileEntry* match = clang_project_index_match_cxfile(cache->project_index, cx_file);
    if (match != NULL && match->is_header && match->file_id != cache->main_file_id) {
        slot->decision = CLANG_FILE_DECISION_PROJECT_HDR;
        slot->file_id = match->file_id;
        slot->source_buf = clang_read_file_bytes(match->path, &slot->source_len);

        SourceRange hdr_range = {
            .file_id = match->file_id,
            .start_byte = 0,
            .end_byte = (uint64_t)slot->source_len,
            .start_line = 1,
            .start_col = 1,
            .end_line = 1,
            .end_col = 1
        };
        IRStatus hdr_status = (cache->error_by_fid != NULL &&
                               match->file_id <= cache->project_index->max_file_id &&
                               cache->error_by_fid[match->file_id])
            ? IR_STATUS_PARTIAL
            : IR_STATUS_VALID;
        CXCursor root_cursor = clang_getTranslationUnitCursor(cache->tu);
        slot->tu_entity_id = ir_add_entity(
            cache->ir,
            IR_TYPE_TRANSLATION_UNIT,
            match->path,
            IR_INVALID_ID,
            hdr_range,
            IR_PROV_CLANG,
            hdr_status
        );
        clang_enrich_entity_semantics(
            cache->ir,
            slot->tu_entity_id,
            root_cursor,
            IR_TYPE_TRANSLATION_UNIT,
            IR_ROLE_NONE
        );
        file_include_table_mark_scanned(ir_get_include_table(cache->ir), match->file_id);
        return slot;
    }

    slot->decision = CLANG_FILE_DECISION_SKIP;
    slot->file_id = IR_INVALID_FILE_ID;
    slot->tu_entity_id = IR_INVALID_ID;
    return slot;
}

static EntityID clang_find_type_entity(
    ClangVisitorCtx* ctx,
    CXCursor declaration,
    FileID current_file_id
) {
    if (ctx == NULL || ctx->ir == NULL) {
        return IR_INVALID_ID;
    }
    IRType wanted_type = clang_type_entity_kind(declaration);
    if (wanted_type == IR_TYPE_UNKNOWN) {
        return IR_INVALID_ID;
    }

    /* Fast O(1) per-TU cache lookup (covers both positive matches and system-header misses) */
    EntityID cached_id = IR_INVALID_ID;
    if (clang_type_cache_lookup(ctx->type_cache, declaration, &cached_id)) {
        return cached_id;
    }

    CXSourceLocation decl_loc = clang_getCursorLocation(declaration);
    CXFile decl_file = NULL;
    unsigned start_line = 0, start_col = 0, start_offset = 0;
    clang_getSpellingLocation(decl_loc, &decl_file, &start_line, &start_col, &start_offset);

    FileID target_file_id = IR_INVALID_FILE_ID;
    if (ctx->file_cache != NULL) {
        /* In project-scoped batch mode, any declaration from a SKIP (system) file cannot be in IR */
        ClangFileCacheEntry* fentry = clang_file_cache_resolve(ctx->file_cache, decl_file);
        if (fentry == NULL || fentry->decision == CLANG_FILE_DECISION_SKIP) {
            clang_type_cache_put(ctx->type_cache, declaration, IR_INVALID_ID);
            return IR_INVALID_ID;
        }
        target_file_id = fentry->file_id;
    } else {
        bool is_from_main_file = clang_Location_isFromMainFile(decl_loc);
        target_file_id = is_from_main_file
            ? current_file_id
            : clang_match_registered_file(ctx->ir, decl_file);
        /* If decl is outside all registered project files (e.g. system typedef size_t), cache miss immediately */
        if (!is_from_main_file && target_file_id == IR_INVALID_FILE_ID) {
            clang_type_cache_put(ctx->type_cache, declaration, IR_INVALID_ID);
            return IR_INVALID_ID;
        }
    }

    CXString name_cx = clang_getCursorSpelling(declaration);
    const char* name = clang_getCString(name_cx);
    bool has_name = name != NULL && name[0] != '\0';

    if (!has_name && target_file_id == IR_INVALID_FILE_ID) {
        clang_disposeString(name_cx);
        clang_type_cache_put(ctx->type_cache, declaration, IR_INVALID_ID);
        return IR_INVALID_ID;
    }

    RepoID target_repo = ir_get_file_repo_id(ctx->ir, target_file_id);
    EntityID result = IR_INVALID_ID;
    EntityID unique_match = IR_INVALID_ID;
    size_t matches = 0;
    size_t entity_count = ir_entity_count(ctx->ir);
    for (EntityID id = 1; id <= entity_count; id++) {
        const IREntity* entity = ir_get_entity_const(ctx->ir, id);
        if (entity == NULL || entity->type != wanted_type ||
            (has_name && (entity->name == NULL || strcmp(entity->name, name) != 0))) {
            continue;
        }
        if (target_file_id != IR_INVALID_FILE_ID &&
            entity->source_range.file_id == target_file_id &&
            entity->source_range.start_byte == (uint64_t)start_offset) {
            result = id;
            break;
        }
        RepoID cand_repo = ir_get_file_repo_id(ctx->ir, entity->source_range.file_id);
        if (target_repo != IR_INVALID_REPO_ID && cand_repo != IR_INVALID_REPO_ID &&
            target_repo != cand_repo) {
            continue;
        }
        unique_match = id;
        matches++;
    }

    if (result == IR_INVALID_ID && has_name && matches == 1) {
        result = unique_match;
    }

    clang_disposeString(name_cx);
    /* Only cache positive matches for project files; a forward/inline struct inside a typedef
     * may be visited immediately after the enclosing TypedefDecl is finalized. */
    if (result != IR_INVALID_ID) {
        clang_type_cache_put(ctx->type_cache, declaration, result);
    }
    return result;
}

static TypeID clang_type_to_id(ClangVisitorCtx* ctx, CXType type, FileID file_id) {
    IR* ir = ctx->ir;
    TypeTable* types = ir_get_type_table(ir);
    TypeID result = TYPE_INVALID_ID;

    switch (type.kind) {
        case CXType_Void: result = type_table_intern_builtin(types, BUILTIN_VOID); break;
        case CXType_Char_S:
        case CXType_Char_U: result = type_table_intern_builtin(types, BUILTIN_CHAR); break;
        case CXType_SChar: result = type_table_intern_builtin(types, BUILTIN_SIGNED_CHAR); break;
        case CXType_UChar: result = type_table_intern_builtin(types, BUILTIN_UNSIGNED_CHAR); break;
        case CXType_Short: result = type_table_intern_builtin(types, BUILTIN_SHORT); break;
        case CXType_UShort: result = type_table_intern_builtin(types, BUILTIN_UNSIGNED_SHORT); break;
        case CXType_Int: result = type_table_intern_builtin(types, BUILTIN_INT); break;
        case CXType_UInt: result = type_table_intern_builtin(types, BUILTIN_UNSIGNED_INT); break;
        case CXType_Long: result = type_table_intern_builtin(types, BUILTIN_LONG); break;
        case CXType_ULong: result = type_table_intern_builtin(types, BUILTIN_UNSIGNED_LONG); break;
        case CXType_LongLong: result = type_table_intern_builtin(types, BUILTIN_LONG_LONG); break;
        case CXType_ULongLong: result = type_table_intern_builtin(types, BUILTIN_UNSIGNED_LONG_LONG); break;
        case CXType_Float: result = type_table_intern_builtin(types, BUILTIN_FLOAT); break;
        case CXType_Double: result = type_table_intern_builtin(types, BUILTIN_DOUBLE); break;
        case CXType_LongDouble: result = type_table_intern_builtin(types, BUILTIN_LONG_DOUBLE); break;
        case CXType_Bool: result = type_table_intern_builtin(types, BUILTIN_BOOL); break;

        case CXType_Pointer:
            result = type_table_intern_pointer(
                types,
                clang_type_to_id(ctx, clang_getPointeeType(type), file_id)
            );
            break;

        case CXType_ConstantArray:
        case CXType_IncompleteArray:
        case CXType_VariableArray: {
            int64_t size = type.kind == CXType_ConstantArray ? clang_getArraySize(type) : -1;
            result = type_table_intern_array(
                types,
                clang_type_to_id(ctx, clang_getArrayElementType(type), file_id),
                size
            );
            break;
        }

        case CXType_Record:
        case CXType_Enum: {
            EntityID symbol_id = clang_find_type_entity(
                ctx,
                clang_getTypeDeclaration(type),
                file_id
            );
            if (symbol_id != IR_INVALID_ID) {
                result = type_table_intern_record(types, symbol_id);
            }
            break;
        }

        case CXType_Typedef: {
            CXCursor declaration = clang_getTypeDeclaration(type);
            EntityID symbol_id = clang_find_type_entity(ctx, declaration, file_id);
            if (symbol_id != IR_INVALID_ID) {
                const IREntity* entity = ir_get_entity_const(ir, symbol_id);
                result = entity != NULL ? entity->type_id : TYPE_INVALID_ID;
                if (result == TYPE_INVALID_ID) {
                    TypeID underlying = clang_type_to_id(
                        ctx,
                        clang_getTypedefDeclUnderlyingType(declaration),
                        file_id
                    );
                    result = type_table_intern_typedef(types, symbol_id, underlying);
                }
            } else {
                result = clang_type_to_id(
                    ctx,
                    clang_getTypedefDeclUnderlyingType(declaration),
                    file_id
                );
            }
            break;
        }

        case CXType_FunctionProto:
        case CXType_FunctionNoProto: {
            TypeID return_type = clang_type_to_id(ctx, clang_getResultType(type), file_id);
            int argument_count = type.kind == CXType_FunctionProto
                ? clang_getNumArgTypes(type)
                : 0;
            TypeID* parameters = argument_count > 0
                ? (TypeID*)malloc((size_t)argument_count * sizeof(TypeID))
                : NULL;
            if (argument_count > 0 && parameters == NULL) {
                return TYPE_INVALID_ID;
            }
            for (int i = 0; i < argument_count; i++) {
                parameters[i] = clang_type_to_id(ctx, clang_getArgType(type, (unsigned)i), file_id);
                if (parameters[i] == TYPE_INVALID_ID) {
                    free(parameters);
                    return TYPE_INVALID_ID;
                }
            }
            result = type_table_intern_function(
                types,
                return_type,
                parameters,
                (uint32_t)argument_count
            );
            free(parameters);
            break;
        }

        case CXType_Elaborated:
            result = clang_type_to_id(ctx, clang_Type_getNamedType(type), file_id);
            break;

        default:
            break;
    }

    if (result != TYPE_INVALID_ID && clang_isConstQualifiedType(type)) {
        result = type_table_intern_const(types, result);
    }
    return result;
}

static TypeID clang_entity_type_id(
    ClangVisitorCtx* ctx,
    CXCursor cursor,
    EntityID entity_id,
    FileID file_id,
    IRType entity_type
) {
    TypeTable* types = ir_get_type_table(ctx->ir);
    if (entity_type == IR_TYPE_TYPEDEF) {
        TypeID underlying = clang_type_to_id(
            ctx,
            clang_getTypedefDeclUnderlyingType(cursor),
            file_id
        );
        return type_table_intern_typedef(types, entity_id, underlying);
    }
    if (entity_type == IR_TYPE_STRUCT_DEF ||
        entity_type == IR_TYPE_UNION_DEF ||
        entity_type == IR_TYPE_ENUM_DEF) {
        return type_table_intern_record(types, entity_id);
    }
    return clang_type_to_id(ctx, clang_getCursorType(cursor), file_id);
}

static bool clang_is_stmt_or_expr_type(IRType type) {
    switch (type) {
        case IR_TYPE_TRANSLATION_UNIT:
        case IR_TYPE_COMPOUND_STMT:
        case IR_TYPE_DECL_STMT:
        case IR_TYPE_IF_STMT:
        case IR_TYPE_SWITCH_STMT:
        case IR_TYPE_CASE_STMT:
        case IR_TYPE_DEFAULT_STMT:
        case IR_TYPE_FOR_STMT:
        case IR_TYPE_WHILE_STMT:
        case IR_TYPE_DO_WHILE_STMT:
        case IR_TYPE_RETURN_STMT:
        case IR_TYPE_BREAK_STMT:
        case IR_TYPE_CONTINUE_STMT:
        case IR_TYPE_GOTO_STMT:
        case IR_TYPE_LABEL_STMT:
        case IR_TYPE_EXPR_STMT:
        case IR_TYPE_BINARY_EXPR:
        case IR_TYPE_UNARY_EXPR:
        case IR_TYPE_CALL_EXPR:
        case IR_TYPE_CAST_EXPR:
        case IR_TYPE_LITERAL:
        case IR_TYPE_REFERENCE_EXPR:
        case IR_TYPE_MEMBER_EXPR:
        case IR_TYPE_INDEX_EXPR:
        case IR_TYPE_ASSIGNMENT_EXPR:
        case IR_TYPE_CONDITIONAL_EXPR:
        case IR_TYPE_SIZEOF_EXPR:
        case IR_TYPE_INIT_LIST_EXPR:
            return true;
        default:
            return false;
    }
}

static void clang_enrich_entity_semantics(
    IR* ir,
    EntityID entity_id,
    CXCursor cursor,
    IRType entity_type,
    IRChildRole role
) {
    if (ir == NULL || entity_id == IR_INVALID_ID) {
        return;
    }

    ir_set_entity_role(ir, entity_id, role != IR_ROLE_INVALID ? role : IR_ROLE_NONE);

    /* Non-declaration structural/statement/expression nodes have known absence */
    if (clang_is_stmt_or_expr_type(entity_type)) {
        ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_NONE);
        ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_NONE);
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
        return;
    }

    /* 1. Linkage */
    enum CXLinkageKind cx_linkage = clang_getCursorLinkage(cursor);
    switch (cx_linkage) {
        case CXLinkage_NoLinkage:
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_NONE);
            break;
        case CXLinkage_Internal:
        case CXLinkage_UniqueExternal:
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_INTERNAL);
            break;
        case CXLinkage_External:
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_EXTERNAL);
            break;
        case CXLinkage_Invalid:
        default:
            /* Leave as IR_LINKAGE_UNKNOWN */
            break;
    }

    /* 2. Storage class */
    if (entity_type == IR_TYPE_TYPEDEF) {
        ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_TYPEDEF);
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
        return;
    }

    if (entity_type == IR_TYPE_STRUCT_DEF ||
        entity_type == IR_TYPE_UNION_DEF ||
        entity_type == IR_TYPE_ENUM_DEF ||
        entity_type == IR_TYPE_ENUM_MEMBER ||
        entity_type == IR_TYPE_FIELD) {
        ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_NONE);
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
        return;
    }

    enum CX_StorageClass sc = clang_Cursor_getStorageClass(cursor);
    enum CXTLSKind tls = clang_getCursorTLSKind(cursor);

    switch (sc) {
        case CX_SC_Static:
            ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_STATIC);
            break;
        case CX_SC_Extern:
            ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_EXTERN);
            break;
        case CX_SC_Auto:
            ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_AUTO);
            break;
        case CX_SC_Register:
            ir_set_entity_storage_class(ir, entity_id, IR_STORAGE_REGISTER);
            break;
        case CX_SC_None:
            ir_set_entity_storage_class(
                ir,
                entity_id,
                tls != CXTLS_None ? IR_STORAGE_THREAD_LOCAL : IR_STORAGE_NONE
            );
            break;
        default:
            /* Leave as IR_STORAGE_UNKNOWN */
            break;
    }

    /* 3. Storage duration */
    if (entity_type == IR_TYPE_FUNCTION_DEF || entity_type == IR_TYPE_FUNCTION_DECL) {
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
    } else if (entity_type == IR_TYPE_PARAMETER) {
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_AUTOMATIC);
    } else if (entity_type == IR_TYPE_GLOBAL_VARIABLE) {
        ir_set_entity_storage_duration(
            ir,
            entity_id,
            tls != CXTLS_None ? IR_DURATION_THREAD : IR_DURATION_STATIC
        );
    } else if (entity_type == IR_TYPE_VARIABLE) {
        if (tls != CXTLS_None) {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_THREAD);
        } else if (sc == CX_SC_Static || sc == CX_SC_Extern) {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_STATIC);
        } else if (sc == CX_SC_None || sc == CX_SC_Auto || sc == CX_SC_Register) {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_AUTOMATIC);
        }
    }
}

typedef struct {
    CXString spelling;
    bool has_spelling;
    bool is_indirect;
} ClangCalleeSearchCtx;

static enum CXChildVisitResult clang_find_callee_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    (void)parent;
    ClangCalleeSearchCtx* search = (ClangCalleeSearchCtx*)client_data;
    enum CXCursorKind kind = clang_getCursorKind(cursor);

    if (kind == CXCursor_MemberRefExpr || kind == CXCursor_ArraySubscriptExpr) {
        search->is_indirect = true;
        return CXChildVisit_Break;
    }

    if (kind == CXCursor_DeclRefExpr) {
        CXCursor ref = clang_getCursorReferenced(cursor);
        if (!clang_Cursor_isNull(ref) && !clang_isInvalid(clang_getCursorKind(ref))) {
            if (clang_getCursorKind(ref) != CXCursor_FunctionDecl) {
                search->is_indirect = true;
                return CXChildVisit_Break;
            }
        }
        search->spelling = clang_getCursorSpelling(cursor);
        search->has_spelling = true;
        return CXChildVisit_Break;
    }

    if (kind == CXCursor_UnexposedExpr || kind == CXCursor_ParenExpr) {
        return CXChildVisit_Recurse;
    }

    return CXChildVisit_Continue;
}

#define CLANG_MAX_DIRECT_CHILDREN 8

typedef struct {
    CXCursor items[CLANG_MAX_DIRECT_CHILDREN];
    size_t count;
} ClangChildList;

static enum CXChildVisitResult clang_collect_children_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    (void)parent;
    ClangChildList* list = (ClangChildList*)client_data;
    if (list->count < CLANG_MAX_DIRECT_CHILDREN) {
        list->items[list->count++] = cursor;
    }
    return CXChildVisit_Continue;
}

static enum CXChildVisitResult clang_find_label_ref_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    (void)parent;
    ClangCalleeSearchCtx* search = (ClangCalleeSearchCtx*)client_data;
    if (clang_getCursorKind(cursor) == CXCursor_LabelRef) {
        search->spelling = clang_getCursorSpelling(cursor);
        search->has_spelling = true;
        return CXChildVisit_Break;
    }
    return CXChildVisit_Recurse;
}

typedef struct {
    CXCursor* items;
    size_t count;
    size_t capacity;
} ClangDynChildList;

static enum CXChildVisitResult clang_collect_dyn_children_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    (void)parent;
    ClangDynChildList* list = (ClangDynChildList*)client_data;
    if (list->count >= list->capacity) {
        size_t new_cap = (list->capacity == 0) ? 8 : (list->capacity * 2);
        CXCursor* grown = (CXCursor*)realloc(list->items, new_cap * sizeof(CXCursor));
        if (grown == NULL) {
            return CXChildVisit_Break;
        }
        list->items = grown;
        list->capacity = new_cap;
    }
    list->items[list->count++] = cursor;
    return CXChildVisit_Continue;
}

static bool clang_locate_vardecl_equals(
    CXTranslationUnit tu,
    CXCursor var_cursor,
    uint64_t* out_eq_offset
) {
    *out_eq_offset = 0;
    if (tu == NULL) {
        return false;
    }

    CXToken* tokens = NULL;
    unsigned num_tokens = 0;
    clang_tokenize(tu, clang_getCursorExtent(var_cursor), &tokens, &num_tokens);
    if (tokens == NULL || num_tokens == 0) {
        if (tokens != NULL) {
            clang_disposeTokens(tu, tokens, num_tokens);
        }
        return false;
    }

    int depth = 0;
    bool found = false;
    for (unsigned i = 0; i < num_tokens; i++) {
        CXString spell_cx = clang_getTokenSpelling(tu, tokens[i]);
        const char* spell = clang_getCString(spell_cx);
        if (spell != NULL) {
            if (strcmp(spell, "(") == 0 || strcmp(spell, "[") == 0 || strcmp(spell, "{") == 0) {
                depth++;
            } else if (strcmp(spell, ")") == 0 || strcmp(spell, "]") == 0 || strcmp(spell, "}") == 0) {
                if (depth > 0) {
                    depth--;
                }
            } else if (depth == 0 && strcmp(spell, "=") == 0) {
                unsigned line = 0, col = 0, offset = 0;
                CXSourceLocation tok_loc = clang_getTokenLocation(tu, tokens[i]);
                clang_getSpellingLocation(tok_loc, NULL, &line, &col, &offset);
                *out_eq_offset = (uint64_t)offset;
                found = true;
            }
        }
        clang_disposeString(spell_cx);
        if (found) {
            break;
        }
    }

    clang_disposeTokens(tu, tokens, num_tokens);
    return found;
}

static bool clang_member_is_arrow(
    CXTranslationUnit tu,
    CXCursor member_cursor,
    CXCursor base_cursor
) {
    if (tu != NULL) {
        CXSourceLocation base_end = clang_getRangeEnd(clang_getCursorExtent(base_cursor));
        CXSourceLocation mem_end = clang_getRangeEnd(clang_getCursorExtent(member_cursor));
        CXSourceRange tail_range = clang_getRange(base_end, mem_end);

        CXToken* tokens = NULL;
        unsigned num_tokens = 0;
        clang_tokenize(tu, tail_range, &tokens, &num_tokens);
        bool seen_op = false;
        bool is_arrow = false;
        for (unsigned i = 0; i < num_tokens; i++) {
            CXString spell_cx = clang_getTokenSpelling(tu, tokens[i]);
            const char* spell = clang_getCString(spell_cx);
            if (spell != NULL) {
                if (strcmp(spell, "->") == 0) {
                    seen_op = true;
                    is_arrow = true;
                } else if (strcmp(spell, ".") == 0) {
                    seen_op = true;
                    is_arrow = false;
                }
            }
            clang_disposeString(spell_cx);
            if (seen_op) {
                break;
            }
        }
        if (tokens != NULL) {
            clang_disposeTokens(tu, tokens, num_tokens);
        }
        if (seen_op) {
            return is_arrow;
        }
    }

    CXType base_canon = clang_getCanonicalType(clang_getCursorType(base_cursor));
    return base_canon.kind == CXType_Pointer;
}

static char* clang_first_token_text(CXTranslationUnit tu, CXCursor cursor) {
    if (tu == NULL) {
        return NULL;
    }

    CXToken* tokens = NULL;
    unsigned num_tokens = 0;
    clang_tokenize(tu, clang_getCursorExtent(cursor), &tokens, &num_tokens);
    if (tokens == NULL || num_tokens == 0) {
        if (tokens != NULL) {
            clang_disposeTokens(tu, tokens, num_tokens);
        }
        return NULL;
    }

    CXString tok_cx = clang_getTokenSpelling(tu, tokens[0]);
    const char* raw = clang_getCString(tok_cx);
    char* copy = (raw != NULL && raw[0] != '\0') ? strdup(raw) : NULL;
    clang_disposeString(tok_cx);
    clang_disposeTokens(tu, tokens, num_tokens);
    return copy;
}

static bool clang_locate_for_semicolons(
    CXTranslationUnit tu,
    CXCursor for_cursor,
    CXCursor body_cursor,
    uint64_t* out_semi1,
    uint64_t* out_semi2
) {
    *out_semi1 = 0;
    *out_semi2 = 0;
    if (tu == NULL) {
        return false;
    }

    CXSourceLocation start_loc = clang_getRangeStart(clang_getCursorExtent(for_cursor));
    CXSourceLocation end_loc = clang_getRangeStart(clang_getCursorExtent(body_cursor));
    CXSourceRange header_range = clang_getRange(start_loc, end_loc);

    CXToken* tokens = NULL;
    unsigned num_tokens = 0;
    clang_tokenize(tu, header_range, &tokens, &num_tokens);
    if (tokens == NULL || num_tokens == 0) {
        if (tokens != NULL) {
            clang_disposeTokens(tu, tokens, num_tokens);
        }
        return false;
    }

    int paren_depth = 0;
    unsigned semis_found = 0;
    for (unsigned i = 0; i < num_tokens; i++) {
        CXString spell_cx = clang_getTokenSpelling(tu, tokens[i]);
        const char* spell = clang_getCString(spell_cx);
        if (spell != NULL) {
            if (strcmp(spell, "(") == 0) {
                paren_depth++;
            } else if (strcmp(spell, ")") == 0) {
                if (paren_depth > 0) {
                    paren_depth--;
                }
            } else if (paren_depth == 1 && strcmp(spell, ";") == 0) {
                unsigned line = 0, col = 0, offset = 0;
                CXSourceLocation tok_loc = clang_getTokenLocation(tu, tokens[i]);
                clang_getSpellingLocation(tok_loc, NULL, &line, &col, &offset);
                if (semis_found == 0) {
                    *out_semi1 = (uint64_t)offset;
                } else if (semis_found == 1) {
                    *out_semi2 = (uint64_t)offset;
                }
                semis_found++;
            }
        }
        clang_disposeString(spell_cx);
        if (semis_found >= 2) {
            break;
        }
    }

    clang_disposeTokens(tu, tokens, num_tokens);
    return semis_found >= 2;
}

static enum CXChildVisitResult clang_ast_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
);

static void clang_finalize_entity(
    ClangVisitorCtx* ctx,
    EntityID entity_id,
    CXCursor cursor,
    IRChildRole role
) {
    const IREntity* entity = ir_get_entity_const(ctx->ir, entity_id);
    if (entity == NULL) {
        return;
    }

    clang_enrich_entity_semantics(ctx->ir, entity_id, cursor, entity->type, role);
    if (entity->type == IR_TYPE_STRUCT_DEF ||
        entity->type == IR_TYPE_UNION_DEF ||
        entity->type == IR_TYPE_ENUM_DEF ||
        entity->type == IR_TYPE_TYPEDEF) {
        clang_type_cache_put(ctx->type_cache, cursor, entity_id);
    }
    TypeID type_id = clang_entity_type_id(
        ctx,
        cursor,
        entity_id,
        ctx->file_id,
        entity->type
    );
    if (type_id != TYPE_INVALID_ID) {
        ir_set_entity_type_id(ctx->ir, entity_id, type_id);
    }
}

static void clang_dispatch_direct_child(
    ClangVisitorCtx* base_ctx,
    EntityID parent_entity_id,
    CXCursor parent_cursor,
    CXCursor child_cursor,
    IRChildRole role,
    bool emit_stmt_expr
) {
    ClangVisitorCtx sub_ctx = {
        .ir = base_ctx->ir,
        .tu = base_ctx->tu,
        .file_id = base_ctx->file_id,
        .current_parent_id = parent_entity_id,
        .target_file_path = base_ctx->target_file_path,
        .source_buf = base_ctx->source_buf,
        .source_len = base_ctx->source_len,
        .pending_role = role,
        .emit_stmt_expr = emit_stmt_expr,
        .is_tu_root = false,
        .type_cache = base_ctx->type_cache,
        .file_cache = base_ctx->file_cache
    };
    enum CXChildVisitResult res = clang_ast_visitor(child_cursor, parent_cursor, &sub_ctx);
    if (res == CXChildVisit_Recurse) {
        clang_visitChildren(child_cursor, clang_ast_visitor, &sub_ctx);
    }
}

/*
 * Visitor callback invoked for each AST cursor node.
 */
static enum CXChildVisitResult clang_ast_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    ClangVisitorCtx* ctx = (ClangVisitorCtx*)client_data;
    ClangVisitorCtx scoped_ctx = *ctx;

    /* Filter cursors by spelling location (matching clang_Location_isFromMainFile semantics
     * and clang_loc_to_range byte offsets): O(1) CXFile cache in batch mode. */
    CXSourceLocation loc = clang_getCursorLocation(cursor);
    if (ctx->file_cache != NULL) {
        CXFile cursor_file = NULL;
        clang_getSpellingLocation(loc, &cursor_file, NULL, NULL, NULL);
        if (cursor_file == NULL) {
            return CXChildVisit_Continue;
        }
        ClangFileCacheEntry* fentry = clang_file_cache_resolve(ctx->file_cache, cursor_file);
        if (fentry == NULL || fentry->decision == CLANG_FILE_DECISION_SKIP) {
            return CXChildVisit_Continue;
        }
        if (ctx->is_tu_root) {
            scoped_ctx.file_id = fentry->file_id;
            scoped_ctx.current_parent_id = fentry->tu_entity_id;
            scoped_ctx.source_buf = fentry->source_buf;
            scoped_ctx.source_len = fentry->source_len;
            scoped_ctx.is_tu_root = false;
        } else if (fentry->file_id != ctx->file_id) {
            return CXChildVisit_Continue;
        }
    } else {
        if (!clang_Location_isFromMainFile(loc)) {
            return CXChildVisit_Continue;
        }
    }
    ctx = &scoped_ctx;

    enum CXCursorKind kind = clang_getCursorKind(cursor);
    SourceRange range = clang_loc_to_range(cursor, ctx->file_id);

    /* Unwrap function's outermost CompoundStmt so parameters and top-level locals share FUNCTION_DEF parent */
    if (kind == CXCursor_CompoundStmt && clang_getCursorKind(parent) == CXCursor_FunctionDecl) {
        ClangVisitorCtx body_ctx = {
            .ir = ctx->ir,
            .tu = ctx->tu,
            .file_id = ctx->file_id,
            .current_parent_id = ctx->current_parent_id,
            .target_file_path = ctx->target_file_path,
            .source_buf = ctx->source_buf,
            .source_len = ctx->source_len,
            .pending_role = IR_ROLE_NONE,
            .emit_stmt_expr = true,
            .is_tu_root = false,
            .type_cache = ctx->type_cache,
            .file_cache = ctx->file_cache
        };
        clang_visitChildren(cursor, clang_ast_visitor, &body_ctx);
        return CXChildVisit_Continue;
    }

    CXString name_cx = clang_getCursorSpelling(cursor);
    const char* raw_name = clang_getCString(name_cx);
    const char* name = (raw_name != NULL && strlen(raw_name) > 0) ? raw_name : NULL;

    EntityID new_entity_id = IR_INVALID_ID;
    IRChildRole assigned_role = ctx->pending_role != IR_ROLE_INVALID
        ? ctx->pending_role
        : IR_ROLE_NONE;
    bool custom_child_dispatch = false;
    bool child_emit_stmt_expr = false;

    switch (kind) {
        /*
         * Syntactic #include directives (stored in FileIncludeTable without adding AST entities)
         */
        case CXCursor_InclusionDirective: {
            if (ctx->file_id != IR_INVALID_FILE_ID && name != NULL && name[0] != '\0') {
                IRIncludeKind ikind = clang_detect_include_kind(
                    ctx->source_buf,
                    ctx->source_len,
                    range
                );
                if (ikind == IR_INCLUDE_KIND_UNKNOWN) {
                    ikind = IR_INCLUDE_KIND_LOCAL;
                }
                CXFile inc_file = clang_getIncludedFile(cursor);
                CXString inc_path_cx = {0};
                const char* resolved_path = NULL;
                if (inc_file != NULL) {
                    inc_path_cx = clang_getFileName(inc_file);
                    resolved_path = clang_getCString(inc_path_cx);
                }
                file_include_table_add(
                    ir_get_include_table(ctx->ir),
                    ctx->file_id,
                    ikind,
                    name,
                    resolved_path,
                    IR_INVALID_FILE_ID,
                    IR_INCLUDE_RES_UNRESOLVED,
                    range
                );
                if (inc_file != NULL) {
                    clang_disposeString(inc_path_cx);
                }
            }
            clang_disposeString(name_cx);
            return CXChildVisit_Continue;
        }

        /*
         * Functions: distinguish definition (with body) from declaration (prototype)
         */
        case CXCursor_FunctionDecl: {
            unsigned is_def = clang_isCursorDefinition(cursor);
            IRType fn_type = is_def ? IR_TYPE_FUNCTION_DEF : IR_TYPE_FUNCTION_DECL;

            new_entity_id = ir_add_entity(
                ctx->ir,
                fn_type,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        /*
         * Parameters
         */
        case CXCursor_ParmDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_PARAMETER,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            assigned_role = IR_ROLE_NONE;
            break;
        }

        /*
         * Variables: global if parent is TU, local if enclosed in a function/block.
         * Only cursors occurring strictly after top-level `=` are extracted as IR_ROLE_INIT,
         * preventing array bounds (`int *arr[3];`) or TypeRefs from acting as initializers.
         */
        case CXCursor_VarDecl: {
            const IREntity* parent_entity = ir_get_entity_const(ctx->ir, ctx->current_parent_id);
            IRType var_type = (parent_entity != NULL && parent_entity->type == IR_TYPE_TRANSLATION_UNIT)
                ? IR_TYPE_GLOBAL_VARIABLE
                : IR_TYPE_VARIABLE;

            new_entity_id = ir_add_entity(
                ctx->ir,
                var_type,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            uint64_t eq_offset = 0;
            bool has_eq = clang_locate_vardecl_equals(ctx->tu, cursor, &eq_offset);

            ClangDynChildList vchildren = {0};
            clang_visitChildren(cursor, clang_collect_dyn_children_visitor, &vchildren);
            for (size_t i = 0; i < vchildren.count; i++) {
                SourceRange cr = clang_loc_to_range(vchildren.items[i], ctx->file_id);
                if (has_eq && cr.start_byte > eq_offset) {
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        vchildren.items[i],
                        IR_ROLE_INIT,
                        true
                    );
                } else {
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        vchildren.items[i],
                        IR_ROLE_NONE,
                        false
                    );
                }
            }
            free(vchildren.items);
            custom_child_dispatch = true;
            break;
        }

        /*
         * Composite types (struct, union, enum)
         */
        case CXCursor_StructDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_STRUCT_DEF,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_UnionDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_UNION_DEF,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_EnumDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_ENUM_DEF,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_EnumConstantDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_ENUM_MEMBER,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_FieldDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_FIELD,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_TypedefDecl: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_TYPEDEF,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        /*
         * Nested Compound Blocks (`{ ... }` inside control flow or nested lexical scopes)
         */
        case CXCursor_CompoundStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_COMPOUND_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            child_emit_stmt_expr = true;
            break;
        }

        /*
         * Specific Loop Constructs (`for`, `while`, `do-while`) with Clause Roles
         */
        case CXCursor_ForStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_FOR_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count > 0) {
                CXCursor body_cursor = children.items[children.count - 1];
                uint64_t semi1 = 0, semi2 = 0;
                bool have_semis = children.count > 1 &&
                    clang_locate_for_semicolons(ctx->tu, cursor, body_cursor, &semi1, &semi2);

                for (size_t i = 0; i + 1 < children.count; i++) {
                    SourceRange cr = clang_loc_to_range(children.items[i], ctx->file_id);
                    IRChildRole crole = IR_ROLE_UNKNOWN;
                    if (have_semis) {
                        if (cr.start_byte < semi1) crole = IR_ROLE_INIT;
                        else if (cr.start_byte < semi2) crole = IR_ROLE_CONDITION;
                        else crole = IR_ROLE_UPDATE;
                    } else if (children.count == 4) {
                        crole = (i == 0) ? IR_ROLE_INIT : ((i == 1) ? IR_ROLE_CONDITION : IR_ROLE_UPDATE);
                    }
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[i], crole, true);
                }
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, body_cursor, IR_ROLE_BODY, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_WhileStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_WHILE_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_CONDITION, true);
            }
            if (children.count >= 2) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[1], IR_ROLE_BODY, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_DoStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_DO_WHILE_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_BODY, true);
            }
            if (children.count >= 2) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[1], IR_ROLE_CONDITION, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_IfStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_IF_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_CONDITION, true);
            }
            if (children.count >= 2) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[1], IR_ROLE_THEN, true);
            }
            if (children.count >= 3) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[2], IR_ROLE_ELSE, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_SwitchStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_SWITCH_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_CONDITION, true);
            }
            if (children.count >= 2) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[1], IR_ROLE_BODY, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_CaseStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_CASE_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_CASE_VALUE, true);
            }
            /* Emit attached statement into the enclosing switch block sequence */
            if (children.count >= 2) {
                clang_dispatch_direct_child(ctx, ctx->current_parent_id, cursor, children.items[1], IR_ROLE_NONE, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_DefaultStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_DEFAULT_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, ctx->current_parent_id, cursor, children.items[0], IR_ROLE_NONE, true);
            }
            custom_child_dispatch = true;
            break;
        }

        /*
         * Terminators, Jumps & Labels (`return`, `break`, `continue`, `goto`, `label:`)
         */
        case CXCursor_ReturnStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_RETURN_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_RETURN_VALUE, true);
            }
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_BreakStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_BREAK_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_ContinueStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_CONTINUE_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            break;
        }

        case CXCursor_GotoStmt: {
            ClangCalleeSearchCtx label_search = { .has_spelling = false, .is_indirect = false };
            clang_visitChildren(cursor, clang_find_label_ref_visitor, &label_search);
            const char* target_label = name;
            if (label_search.has_spelling) {
                const char* raw_lbl = clang_getCString(label_search.spelling);
                if (raw_lbl != NULL && raw_lbl[0] != '\0') {
                    target_label = raw_lbl;
                }
            }

            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_GOTO_STMT,
                target_label,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            if (label_search.has_spelling) {
                clang_disposeString(label_search.spelling);
            }
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);
            custom_child_dispatch = true;
            break;
        }

        case CXCursor_LabelStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_LABEL_STMT,
                name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangChildList children = { .count = 0 };
            clang_visitChildren(cursor, clang_collect_children_visitor, &children);
            if (children.count >= 1) {
                clang_dispatch_direct_child(ctx, new_entity_id, cursor, children.items[0], IR_ROLE_BODY, true);
            }
            custom_child_dispatch = true;
            break;
        }

        /*
         * Call Expressions: preserve individual call occurrences, callee target, and ordered arguments
         */
        case CXCursor_CallExpr: {
            const char* callee_name = NULL;
            CXString ref_name_cx;
            bool dispose_ref_name = false;

            CXCursor ref = clang_getCursorReferenced(cursor);
            if (!clang_Cursor_isNull(ref) && !clang_isInvalid(clang_getCursorKind(ref))) {
                if (clang_getCursorKind(ref) == CXCursor_FunctionDecl) {
                    ref_name_cx = clang_getCursorSpelling(ref);
                    dispose_ref_name = true;
                    const char* raw_ref = clang_getCString(ref_name_cx);
                    if (raw_ref != NULL && raw_ref[0] != '\0') {
                        callee_name = raw_ref;
                    }
                }
            } else {
                ClangCalleeSearchCtx search = { .has_spelling = false, .is_indirect = false };
                clang_visitChildren(cursor, clang_find_callee_visitor, &search);
                if (search.has_spelling) {
                    ref_name_cx = search.spelling;
                    dispose_ref_name = true;
                    if (!search.is_indirect) {
                        const char* raw_ref = clang_getCString(ref_name_cx);
                        if (raw_ref != NULL && raw_ref[0] != '\0') {
                            callee_name = raw_ref;
                        }
                    }
                } else if (!search.is_indirect && name != NULL) {
                    callee_name = name;
                }
            }

            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_CALL_EXPR,
                callee_name,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );

            if (dispose_ref_name) {
                clang_disposeString(ref_name_cx);
            }

            clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

            ClangDynChildList cchildren = {0};
            clang_visitChildren(cursor, clang_collect_dyn_children_visitor, &cchildren);
            if (cchildren.count >= 1) {
                clang_dispatch_direct_child(
                    ctx,
                    new_entity_id,
                    cursor,
                    cchildren.items[0],
                    IR_ROLE_CALLEE,
                    true
                );
            }
            for (size_t i = 1; i < cchildren.count; i++) {
                clang_dispatch_direct_child(
                    ctx,
                    new_entity_id,
                    cursor,
                    cchildren.items[i],
                    IR_ROLE_ARG,
                    true
                );
            }
            free(cchildren.items);
            custom_child_dispatch = true;
            break;
        }

        /*
         * Recursive Statement & Sub-Expressions (decomposed into individual operations)
         */
        case CXCursor_CompoundAssignOperator:
        case CXCursor_BinaryOperator: {
            if (ctx->emit_stmt_expr) {
                enum CXBinaryOperatorKind bop = clang_getCursorBinaryOperatorKind(cursor);
                CXString op_cx = clang_getBinaryOperatorKindSpelling(bop);
                const char* op_raw = clang_getCString(op_cx);
                const char* op_name = (op_raw != NULL && op_raw[0] != '\0') ? op_raw : NULL;
                bool is_assign = (kind == CXCursor_CompoundAssignOperator) ||
                                 (bop >= CXBinaryOperator_Assign && bop <= CXBinaryOperator_OrAssign);

                new_entity_id = ir_add_entity(
                    ctx->ir,
                    is_assign ? IR_TYPE_ASSIGNMENT_EXPR : IR_TYPE_BINARY_EXPR,
                    op_name,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_disposeString(op_cx);
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList bchildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &bchildren);
                if (bchildren.count >= 1) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, bchildren.items[0], IR_ROLE_LHS, true);
                }
                if (bchildren.count >= 2) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, bchildren.items[1], IR_ROLE_RHS, true);
                }
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_UnaryOperator: {
            if (ctx->emit_stmt_expr) {
                enum CXUnaryOperatorKind uop = clang_getCursorUnaryOperatorKind(cursor);
                CXString op_cx = clang_getUnaryOperatorKindSpelling(uop);
                const char* op_raw = clang_getCString(op_cx);
                const char* op_name = (op_raw != NULL && op_raw[0] != '\0') ? op_raw : NULL;
                bool is_postfix = (uop == CXUnaryOperator_PostInc || uop == CXUnaryOperator_PostDec);

                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_UNARY_EXPR,
                    op_name,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_disposeString(op_cx);
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList uchildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &uchildren);
                if (uchildren.count >= 1) {
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        uchildren.items[0],
                        is_postfix ? IR_ROLE_POSTFIX_OPERAND : IR_ROLE_OPERAND,
                        true
                    );
                }
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_UnaryExpr: {
            /* sizeof(...) / _Alignof(...): operand is unevaluated at runtime */
            if (ctx->emit_stmt_expr) {
                char* kw = clang_first_token_text(ctx->tu, cursor);
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_SIZEOF_EXPR,
                    kw != NULL ? kw : "sizeof",
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                free(kw);
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_ConditionalOperator: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_CONDITIONAL_EXPR,
                    "?:",
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList tchildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &tchildren);
                if (tchildren.count >= 1) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, tchildren.items[0], IR_ROLE_CONDITION, true);
                }
                if (tchildren.count >= 2) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, tchildren.items[1], IR_ROLE_THEN, true);
                }
                if (tchildren.count >= 3) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, tchildren.items[2], IR_ROLE_ELSE, true);
                }
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_InitListExpr: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_INIT_LIST_EXPR,
                    NULL,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangDynChildList ichildren = {0};
                clang_visitChildren(cursor, clang_collect_dyn_children_visitor, &ichildren);
                for (size_t i = 0; i < ichildren.count; i++) {
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        ichildren.items[i],
                        IR_ROLE_ARG,
                        true
                    );
                }
                free(ichildren.items);
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_DeclRefExpr: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_REFERENCE_EXPR,
                    name,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
            }
            break;
        }

        case CXCursor_IntegerLiteral:
        case CXCursor_FloatingLiteral:
        case CXCursor_CharacterLiteral:
        case CXCursor_StringLiteral: {
            if (ctx->emit_stmt_expr) {
                char* lit_text = clang_first_token_text(ctx->tu, cursor);
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_LITERAL,
                    lit_text != NULL ? lit_text : name,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                free(lit_text);
            }
            break;
        }

        case CXCursor_MemberRefExpr: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_MEMBER_EXPR,
                    name,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList mchildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &mchildren);
                if (mchildren.count >= 1) {
                    bool is_arrow = clang_member_is_arrow(ctx->tu, cursor, mchildren.items[0]);
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        mchildren.items[0],
                        is_arrow ? IR_ROLE_DEREF_BASE : IR_ROLE_MEMBER_BASE,
                        true
                    );
                }
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_ArraySubscriptExpr: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_INDEX_EXPR,
                    NULL,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList achildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &achildren);
                if (achildren.count >= 1) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, achildren.items[0], IR_ROLE_LHS, true);
                }
                if (achildren.count >= 2) {
                    clang_dispatch_direct_child(ctx, new_entity_id, cursor, achildren.items[1], IR_ROLE_RHS, true);
                }
                custom_child_dispatch = true;
            }
            break;
        }

        case CXCursor_CStyleCastExpr: {
            if (ctx->emit_stmt_expr) {
                new_entity_id = ir_add_entity(
                    ctx->ir,
                    IR_TYPE_CAST_EXPR,
                    NULL,
                    ctx->current_parent_id,
                    range,
                    IR_PROV_CLANG,
                    IR_STATUS_VALID
                );
                clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

                ClangChildList kchildren = { .count = 0 };
                clang_visitChildren(cursor, clang_collect_children_visitor, &kchildren);
                if (kchildren.count >= 1) {
                    clang_dispatch_direct_child(
                        ctx,
                        new_entity_id,
                        cursor,
                        kchildren.items[kchildren.count - 1],
                        IR_ROLE_OPERAND,
                        true
                    );
                }
                custom_child_dispatch = true;
            }
            break;
        }

        default:
            /* Transparent AST nodes (DeclStmt, UnexposedExpr, ParenExpr): recurse preserving ctx */
            break;
    }

    clang_disposeString(name_cx);

    if (custom_child_dispatch) {
        return CXChildVisit_Continue;
    }

    if (new_entity_id != IR_INVALID_ID) {
        clang_finalize_entity(ctx, new_entity_id, cursor, assigned_role);

        ClangVisitorCtx child_ctx = {
            .ir = ctx->ir,
            .tu = ctx->tu,
            .file_id = ctx->file_id,
            .current_parent_id = new_entity_id,
            .target_file_path = ctx->target_file_path,
            .source_buf = ctx->source_buf,
            .source_len = ctx->source_len,
            .pending_role = IR_ROLE_NONE,
            .emit_stmt_expr = child_emit_stmt_expr,
            .is_tu_root = false,
            .type_cache = ctx->type_cache,
            .file_cache = ctx->file_cache
        };
        clang_visitChildren(cursor, clang_ast_visitor, &child_ctx);
        const IREntity* entity = ir_get_entity_const(ctx->ir, new_entity_id);
        if (entity != NULL && entity->type == IR_TYPE_TYPEDEF) {
            TypeID type_id = clang_entity_type_id(
                ctx,
                cursor,
                new_entity_id,
                ctx->file_id,
                entity->type
            );
            if (type_id != TYPE_INVALID_ID) {
                ir_set_entity_type_id(ctx->ir, new_entity_id, type_id);
            }
        }
        return CXChildVisit_Continue;
    }

    /* If no entity was created for this cursor, continue recursing under existing parent & role */
    return CXChildVisit_Recurse;
}

/*
 * ============================================================================
 * Public Interface: parse_c_clang
 * ============================================================================
 */

static bool clang_args_contain_flag(
    const char* const* clang_args,
    int num_args,
    const char* flag
) {
    if (clang_args == NULL || num_args <= 0 || flag == NULL) {
        return false;
    }
    size_t flag_len = strlen(flag);
    for (int i = 0; i < num_args; i++) {
        if (clang_args[i] == NULL) {
            continue;
        }
        if (strcmp(clang_args[i], flag) == 0) {
            return true;
        }
        if (strncmp(clang_args[i], flag, flag_len) == 0 &&
            clang_args[i][flag_len] == '=') {
            return true;
        }
    }
    return false;
}

static uint64_t clang_monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

int parse_c_clang_timed(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args,
    ClangParseTimings* out_timings
) {
    if (out_timings != NULL) {
        *out_timings = (ClangParseTimings){0, 0, 0};
    }

    if (ir == NULL || file_path == NULL || num_args < 0 ||
        (num_args > 0 && clang_args == NULL)) {
        return -1;
    }

    uint64_t t0 = out_timings != NULL ? clang_monotonic_ns() : 0;

    /*
     * libclang resolves builtin compiler headers (stdbool.h, stddef.h, stdarg.h, etc.)
     * relative to the current executable path rather than libclang's install prefix,
     * and on macOS does not automatically query xcrun for the SDK sysroot.
     * Inject compile-time defaults when the caller has not explicitly supplied them.
     */
    const char** effective_args = NULL;
    int effective_num_args = num_args;
    const char* default_resource_dir = NULL;
    const char* default_sysroot = NULL;

#ifdef IMUS_CLANG_RESOURCE_DIR
    if (IMUS_CLANG_RESOURCE_DIR[0] != '\0' &&
        !clang_args_contain_flag(clang_args, num_args, "-resource-dir") &&
        access(IMUS_CLANG_RESOURCE_DIR, R_OK) == 0) {
        default_resource_dir = IMUS_CLANG_RESOURCE_DIR;
    }
#endif
#ifdef IMUS_CLANG_SYSROOT
    if (IMUS_CLANG_SYSROOT[0] != '\0' &&
        !clang_args_contain_flag(clang_args, num_args, "-isysroot") &&
        !clang_args_contain_flag(clang_args, num_args, "--sysroot") &&
        access(IMUS_CLANG_SYSROOT, R_OK) == 0) {
        default_sysroot = IMUS_CLANG_SYSROOT;
    }
#endif

    int extra_args = (default_resource_dir != NULL ? 2 : 0) +
                     (default_sysroot != NULL ? 2 : 0);
    if (extra_args > 0) {
        effective_args = (const char**)malloc((size_t)(num_args + extra_args) * sizeof(*effective_args));
        if (effective_args == NULL) {
            return -1;
        }
        int idx = 0;
        if (default_resource_dir != NULL) {
            effective_args[idx++] = "-resource-dir";
            effective_args[idx++] = default_resource_dir;
        }
        if (default_sysroot != NULL) {
            effective_args[idx++] = "-isysroot";
            effective_args[idx++] = default_sysroot;
        }
        for (int i = 0; i < num_args; i++) {
            effective_args[idx++] = clang_args[i];
        }
        effective_num_args = idx;
    }

    /* 1. Create Clang Index */
    CXIndex index = clang_createIndex(0, 0);
    if (index == NULL) {
        free((void*)effective_args);
        if (out_timings != NULL) {
            out_timings->libclang_parse_ns = clang_monotonic_ns() - t0;
        }
        return -1;
    }

    /* 2. Parse the Translation Unit (libclang Phases 1-7) */
    unsigned options = CXTranslationUnit_DetailedPreprocessingRecord;
    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        file_path,
        effective_args != NULL ? effective_args : clang_args,
        effective_num_args,
        NULL,
        0,
        options
    );
    free((void*)effective_args);

    if (tu == NULL) {
        uint64_t t_fail = out_timings != NULL ? clang_monotonic_ns() : 0;
        clang_disposeIndex(index);
        if (out_timings != NULL) {
            uint64_t t_end = clang_monotonic_ns();
            out_timings->libclang_parse_ns = t_fail - t0;
            out_timings->libclang_dispose_ns = t_end - t_fail;
        }
        return -1; /* Failed to parse translation unit */
    }

    /* 3. Check for compilation diagnostics / errors */
    IRStatus overall_status = IR_STATUS_VALID;
    unsigned diag_count = clang_getNumDiagnostics(tu);
    for (unsigned i = 0; i < diag_count; i++) {
        CXDiagnostic diag = clang_getDiagnostic(tu, i);
        enum CXDiagnosticSeverity severity = clang_getDiagnosticSeverity(diag);
        if (severity == CXDiagnostic_Error || severity == CXDiagnostic_Fatal) {
            CXString diag_text = clang_formatDiagnostic(
                diag,
                clang_defaultDiagnosticDisplayOptions()
            );
            const char* diag_cstr = clang_getCString(diag_text);
            if (diag_cstr != NULL && diag_cstr[0] != '\0') {
                fprintf(stderr, "  [clang] %s\n", diag_cstr);
            }
            clang_disposeString(diag_text);
            overall_status = IR_STATUS_PARTIAL;
            clang_disposeDiagnostic(diag);
            break;
        }
        clang_disposeDiagnostic(diag);
    }

    uint64_t t1 = out_timings != NULL ? clang_monotonic_ns() : 0;

    /* 4. Obtain the root cursor for the Translation Unit */
    CXCursor root_cursor = clang_getTranslationUnitCursor(tu);
    SourceRange tu_range = clang_loc_to_range(root_cursor, file_id);

    /* 5. Create the root TranslationUnit entity */
    EntityID tu_id = ir_add_entity(
        ir,
        IR_TYPE_TRANSLATION_UNIT,
        file_path,
        IR_INVALID_ID,
        tu_range,
        IR_PROV_CLANG,
        overall_status
    );
    clang_enrich_entity_semantics(ir, tu_id, root_cursor, IR_TYPE_TRANSLATION_UNIT, IR_ROLE_NONE);

    /* 6. Record file scan for #include tracking and visit all child cursors */
    if (file_id != IR_INVALID_FILE_ID) {
        file_include_table_mark_scanned(ir_get_include_table(ir), file_id);
    }
    size_t source_len = 0;
    char* source_buf = clang_read_file_bytes(file_path, &source_len);

    ClangTypeEntityCache type_cache = {0};
    (void)clang_type_cache_init(&type_cache, 256);

    ClangVisitorCtx ctx = {
        .ir = ir,
        .tu = tu,
        .file_id = file_id,
        .current_parent_id = tu_id,
        .target_file_path = file_path,
        .source_buf = source_buf,
        .source_len = source_len,
        .pending_role = IR_ROLE_NONE,
        .emit_stmt_expr = false,
        .is_tu_root = true,
        .type_cache = &type_cache,
        .file_cache = NULL
    };

    clang_visitChildren(root_cursor, clang_ast_visitor, &ctx);
    clang_type_cache_destroy(&type_cache);
    free(source_buf);

    file_include_table_resolve(
        ir_get_include_table(ir),
        ir,
        NULL,
        clang_args,
        num_args
    );

    uint64_t t2 = out_timings != NULL ? clang_monotonic_ns() : 0;

    /* 7. Clean up Clang AST allocations */
    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);

    if (out_timings != NULL) {
        uint64_t t3 = clang_monotonic_ns();
        out_timings->libclang_parse_ns = t1 - t0;
        out_timings->imus_extract_ns = t2 - t1;
        out_timings->libclang_dispose_ns = t3 - t2;
    }

    return 0; /* Success */
}

int parse_c_clang(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args
) {
    return parse_c_clang_timed(ir, file_id, file_path, clang_args, num_args, NULL);
}

/*
 * ============================================================================
 * Batch Multi-Threaded Clang Frontend (Proposals 1 & 2)
 * ============================================================================
 * - Parses .c translation units in parallel (one CXIndex per worker thread) into
 *   private per-TU staging IRs, extracting project-scoped .h headers via a per-TU
 *   CXFile cache without calling clang_getFileName() per cursor.
 * - Merges staged results into global IR on the main thread in deterministic sorted
 *   order, deduplicating shared project headers and remapping TypeIDs/EntityIDs.
 * - Parses any unreferenced (orphan) .h files in a fallback pass.
 */

typedef struct {
    FileID file_id;
    uint64_t start_byte;
    uint64_t end_byte;
    IRType type;
    const char* name; /* Borrowed from global IR entity */
    EntityID global_id;
    uint64_t hash;
    bool occupied;
} CommittedEntitySlot;

typedef struct {
    CommittedEntitySlot* slots;
    size_t capacity;
    size_t count;
} CommittedEntityMap;

static uint64_t clang_hash_entity_key(
    FileID fid,
    uint64_t start_byte,
    uint64_t end_byte,
    IRType type,
    const char* name
) {
    uint64_t h = 1469598103934665603ULL;
    h = (h ^ (uint64_t)fid) * 1099511628211ULL;
    h = (h ^ start_byte) * 1099511628211ULL;
    h = (h ^ end_byte) * 1099511628211ULL;
    h = (h ^ (uint64_t)type) * 1099511628211ULL;
    if (name != NULL) {
        for (const unsigned char* p = (const unsigned char*)name; *p != '\0'; p++) {
            h = (h ^ (uint64_t)*p) * 1099511628211ULL;
        }
    }
    return h;
}

static bool clang_entity_key_eq(
    const CommittedEntitySlot* slot,
    FileID fid,
    uint64_t start_byte,
    uint64_t end_byte,
    IRType type,
    const char* name
) {
    if (slot->file_id != fid ||
        slot->start_byte != start_byte ||
        slot->end_byte != end_byte ||
        slot->type != type) {
        return false;
    }
    if (slot->name == NULL && name == NULL) return true;
    if (slot->name == NULL || name == NULL) return false;
    return strcmp(slot->name, name) == 0;
}

static int committed_map_init(CommittedEntityMap* map, size_t initial_cap) {
    size_t cap = 512;
    while (cap < initial_cap) cap *= 2;
    map->slots = (CommittedEntitySlot*)calloc(cap, sizeof(CommittedEntitySlot));
    if (map->slots == NULL) {
        map->capacity = 0;
        map->count = 0;
        return -1;
    }
    map->capacity = cap;
    map->count = 0;
    return 0;
}

static void committed_map_destroy(CommittedEntityMap* map) {
    if (map == NULL) return;
    free(map->slots);
    map->slots = NULL;
    map->capacity = 0;
    map->count = 0;
}

static int committed_map_grow(CommittedEntityMap* map) {
    size_t new_cap = map->capacity == 0 ? 512 : map->capacity * 2;
    CommittedEntitySlot* new_slots = (CommittedEntitySlot*)calloc(new_cap, sizeof(CommittedEntitySlot));
    if (new_slots == NULL) return -1;
    size_t mask = new_cap - 1;
    for (size_t i = 0; i < map->capacity; i++) {
        if (!map->slots[i].occupied) continue;
        size_t idx = (size_t)map->slots[i].hash & mask;
        while (new_slots[idx].occupied) {
            idx = (idx + 1) & mask;
        }
        new_slots[idx] = map->slots[i];
    }
    free(map->slots);
    map->slots = new_slots;
    map->capacity = new_cap;
    return 0;
}

static void committed_map_put(
    CommittedEntityMap* map,
    FileID fid,
    uint64_t start_byte,
    uint64_t end_byte,
    IRType type,
    const char* name,
    EntityID global_id
) {
    if (map == NULL || map->slots == NULL) return;
    if ((map->count + 1) * 10 >= map->capacity * 7) {
        if (committed_map_grow(map) != 0) return;
    }
    uint64_t h = clang_hash_entity_key(fid, start_byte, end_byte, type, name);
    size_t mask = map->capacity - 1;
    size_t idx = (size_t)h & mask;
    while (map->slots[idx].occupied) {
        if (map->slots[idx].hash == h &&
            clang_entity_key_eq(&map->slots[idx], fid, start_byte, end_byte, type, name)) {
            return;
        }
        idx = (idx + 1) & mask;
    }
    map->slots[idx].file_id = fid;
    map->slots[idx].start_byte = start_byte;
    map->slots[idx].end_byte = end_byte;
    map->slots[idx].type = type;
    map->slots[idx].name = name;
    map->slots[idx].global_id = global_id;
    map->slots[idx].hash = h;
    map->slots[idx].occupied = true;
    map->count++;
}

static EntityID committed_map_find(
    const CommittedEntityMap* map,
    FileID fid,
    uint64_t start_byte,
    uint64_t end_byte,
    IRType type,
    const char* name
) {
    if (map == NULL || map->slots == NULL || map->capacity == 0) {
        return IR_INVALID_ID;
    }
    uint64_t h = clang_hash_entity_key(fid, start_byte, end_byte, type, name);
    size_t mask = map->capacity - 1;
    size_t idx = (size_t)h & mask;
    for (size_t probe = 0; probe < map->capacity; probe++) {
        const CommittedEntitySlot* slot = &map->slots[idx];
        if (!slot->occupied) {
            return IR_INVALID_ID;
        }
        if (slot->hash == h &&
            clang_entity_key_eq(slot, fid, start_byte, end_byte, type, name)) {
            return slot->global_id;
        }
        idx = (idx + 1) & mask;
    }
    return IR_INVALID_ID;
}

typedef struct {
    size_t file_index;          /* Index into caller's file_ids[] / file_paths[] */
    FileID main_file_id;
    const char* main_file_path;
    bool is_header;
    bool extract_project_headers;
    IR* local_ir;
    int parse_rc;
    ClangParseTimings timings;
} ClangTUStaging;

typedef struct {
    ClangTUStaging* tasks;
    size_t task_count;
    size_t next_index;
    pthread_mutex_t lock;
    const ClangProjectFileIndex* project_index;
    const char* const* effective_args;
    int effective_num_args;
} ClangWorkerPool;

static const char** clang_build_effective_args(
    const char* const* clang_args,
    int num_args,
    int* out_num_args
) {
    const char* default_resource_dir = NULL;
    const char* default_sysroot = NULL;

#ifdef IMUS_CLANG_RESOURCE_DIR
    if (IMUS_CLANG_RESOURCE_DIR[0] != '\0' &&
        !clang_args_contain_flag(clang_args, num_args, "-resource-dir") &&
        access(IMUS_CLANG_RESOURCE_DIR, R_OK) == 0) {
        default_resource_dir = IMUS_CLANG_RESOURCE_DIR;
    }
#endif
#ifdef IMUS_CLANG_SYSROOT
    if (IMUS_CLANG_SYSROOT[0] != '\0' &&
        !clang_args_contain_flag(clang_args, num_args, "-isysroot") &&
        !clang_args_contain_flag(clang_args, num_args, "--sysroot") &&
        access(IMUS_CLANG_SYSROOT, R_OK) == 0) {
        default_sysroot = IMUS_CLANG_SYSROOT;
    }
#endif

    int extra_args = (default_resource_dir != NULL ? 2 : 0) +
                     (default_sysroot != NULL ? 2 : 0);
    const char** effective = (const char**)malloc((size_t)(num_args + extra_args + 1) * sizeof(*effective));
    if (effective == NULL) {
        *out_num_args = 0;
        return NULL;
    }
    int idx = 0;
    if (default_resource_dir != NULL) {
        effective[idx++] = "-resource-dir";
        effective[idx++] = default_resource_dir;
    }
    if (default_sysroot != NULL) {
        effective[idx++] = "-isysroot";
        effective[idx++] = default_sysroot;
    }
    for (int i = 0; i < num_args; i++) {
        effective[idx++] = clang_args[i];
    }
    *out_num_args = idx;
    return effective;
}

static void clang_parse_staged_tu(
    CXIndex index,
    ClangTUStaging* task,
    const ClangProjectFileIndex* project_index,
    const char* const* effective_args,
    int effective_num_args
) {
    task->local_ir = NULL;
    task->parse_rc = -1;
    task->timings = (ClangParseTimings){0, 0, 0};

    uint64_t t0 = clang_monotonic_ns();
    unsigned options = CXTranslationUnit_DetailedPreprocessingRecord;
    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        task->main_file_path,
        effective_args,
        effective_num_args,
        NULL,
        0,
        options
    );
    if (tu == NULL) {
        task->timings.libclang_parse_ns = clang_monotonic_ns() - t0;
        return;
    }

    /* Check diagnostics and attribute errors to their exact FileID (so errors in a .c file
     * do not falsely taint valid included .h headers) */
    CXFile main_cx_file = clang_getFile(tu, task->main_file_path);
    bool* error_by_fid = (bool*)calloc((size_t)project_index->max_file_id + 1, sizeof(bool));
    IRStatus main_status = IR_STATUS_VALID;
    unsigned diag_count = clang_getNumDiagnostics(tu);
    bool printed_error = false;
    for (unsigned i = 0; i < diag_count; i++) {
        CXDiagnostic diag = clang_getDiagnostic(tu, i);
        enum CXDiagnosticSeverity severity = clang_getDiagnosticSeverity(diag);
        if (severity == CXDiagnostic_Error || severity == CXDiagnostic_Fatal) {
            if (!printed_error) {
                CXString diag_text = clang_formatDiagnostic(
                    diag,
                    clang_defaultDiagnosticDisplayOptions()
                );
                const char* diag_cstr = clang_getCString(diag_text);
                if (diag_cstr != NULL && diag_cstr[0] != '\0') {
                    fprintf(stderr, "  [clang] %s\n", diag_cstr);
                }
                clang_disposeString(diag_text);
                printed_error = true;
            }
            CXSourceLocation dloc = clang_getDiagnosticLocation(diag);
            CXFile dfile = NULL;
            clang_getExpansionLocation(dloc, &dfile, NULL, NULL, NULL);
            if (dfile == NULL || main_cx_file == NULL ||
                dfile == main_cx_file || clang_File_isEqual(dfile, main_cx_file)) {
                main_status = IR_STATUS_PARTIAL;
            } else {
                const ClangProjectFileEntry* match = clang_project_index_match_cxfile(project_index, dfile);
                if (match != NULL && error_by_fid != NULL && match->file_id <= project_index->max_file_id) {
                    error_by_fid[match->file_id] = true;
                } else {
                    main_status = IR_STATUS_PARTIAL;
                }
            }
        }
        clang_disposeDiagnostic(diag);
    }

    uint64_t t1 = clang_monotonic_ns();

    /* Create private staging IR pre-seeded with the identical 1..N FileID registry */
    IR* local_ir = ir_create();
    if (local_ir == NULL) {
        free(error_by_fid);
        uint64_t td0 = clang_monotonic_ns();
        clang_disposeTranslationUnit(tu);
        task->timings.libclang_parse_ns = t1 - t0;
        task->timings.libclang_dispose_ns = clang_monotonic_ns() - td0;
        return;
    }
    for (size_t i = 0; i < project_index->count; i++) {
        (void)ir_register_file(local_ir, project_index->entries[i].path);
    }

    CXCursor root_cursor = clang_getTranslationUnitCursor(tu);
    SourceRange tu_range = clang_loc_to_range(root_cursor, task->main_file_id);
    EntityID tu_id = ir_add_entity(
        local_ir,
        IR_TYPE_TRANSLATION_UNIT,
        task->main_file_path,
        IR_INVALID_ID,
        tu_range,
        IR_PROV_CLANG,
        main_status
    );
    clang_enrich_entity_semantics(local_ir, tu_id, root_cursor, IR_TYPE_TRANSLATION_UNIT, IR_ROLE_NONE);
    file_include_table_mark_scanned(ir_get_include_table(local_ir), task->main_file_id);

    size_t source_len = 0;
    char* source_buf = clang_read_file_bytes(task->main_file_path, &source_len);

    ClangTypeEntityCache type_cache = {0};
    (void)clang_type_cache_init(&type_cache, 256);

    ClangFileCache file_cache = {0};
    bool use_file_cache = task->extract_project_headers &&
        clang_file_cache_init(
            &file_cache,
            local_ir,
            tu,
            main_cx_file,
            task->main_file_id,
            tu_id,
            source_buf,
            source_len,
            project_index,
            error_by_fid
        ) == 0;

    ClangVisitorCtx ctx = {
        .ir = local_ir,
        .tu = tu,
        .file_id = task->main_file_id,
        .current_parent_id = tu_id,
        .target_file_path = task->main_file_path,
        .source_buf = source_buf,
        .source_len = source_len,
        .pending_role = IR_ROLE_NONE,
        .emit_stmt_expr = false,
        .is_tu_root = true,
        .type_cache = &type_cache,
        .file_cache = use_file_cache ? &file_cache : NULL
    };

    clang_visitChildren(root_cursor, clang_ast_visitor, &ctx);

    if (use_file_cache) {
        clang_file_cache_destroy(&file_cache);
    }
    clang_type_cache_destroy(&type_cache);
    free(source_buf);
    free(error_by_fid);

    uint64_t t2 = clang_monotonic_ns();
    clang_disposeTranslationUnit(tu);
    uint64_t t3 = clang_monotonic_ns();

    task->local_ir = local_ir;
    task->parse_rc = 0;
    task->timings.libclang_parse_ns = t1 - t0;
    task->timings.imus_extract_ns = t2 - t1;
    task->timings.libclang_dispose_ns = t3 - t2;
}

static void* clang_worker_thread_main(void* arg) {
    ClangWorkerPool* pool = (ClangWorkerPool*)arg;
    CXIndex index = clang_createIndex(0, 0);
    if (index == NULL) {
        return NULL;
    }

    while (1) {
        pthread_mutex_lock(&pool->lock);
        size_t idx = pool->next_index;
        if (idx < pool->task_count) {
            pool->next_index++;
        }
        pthread_mutex_unlock(&pool->lock);

        if (idx >= pool->task_count) {
            break;
        }

        clang_parse_staged_tu(
            index,
            &pool->tasks[idx],
            pool->project_index,
            pool->effective_args,
            pool->effective_num_args
        );
    }

    clang_disposeIndex(index);
    return NULL;
}

static void clang_execute_staged_pool(
    ClangTUStaging* tasks,
    size_t task_count,
    const ClangProjectFileIndex* project_index,
    const char* const* effective_args,
    int effective_num_args,
    size_t worker_count
) {
    if (task_count == 0) return;

    if (worker_count <= 1 || task_count <= 1) {
        CXIndex index = clang_createIndex(0, 0);
        if (index == NULL) return;
        for (size_t i = 0; i < task_count; i++) {
            clang_parse_staged_tu(index, &tasks[i], project_index, effective_args, effective_num_args);
        }
        clang_disposeIndex(index);
        return;
    }

    if (worker_count > task_count) {
        worker_count = task_count;
    }

    ClangWorkerPool pool = {
        .tasks = tasks,
        .task_count = task_count,
        .next_index = 0,
        .project_index = project_index,
        .effective_args = effective_args,
        .effective_num_args = effective_num_args
    };
    pthread_mutex_init(&pool.lock, NULL);

    pthread_t* threads = (pthread_t*)calloc(worker_count, sizeof(pthread_t));
    if (threads == NULL) {
        pthread_mutex_destroy(&pool.lock);
        clang_execute_staged_pool(tasks, task_count, project_index, effective_args, effective_num_args, 1);
        return;
    }

    size_t spawned = 0;
    for (size_t t = 0; t < worker_count; t++) {
        if (pthread_create(&threads[t], NULL, clang_worker_thread_main, &pool) == 0) {
            spawned++;
        } else {
            break;
        }
    }

    if (spawned == 0) {
        free(threads);
        pthread_mutex_destroy(&pool.lock);
        clang_execute_staged_pool(tasks, task_count, project_index, effective_args, effective_num_args, 1);
        return;
    }

    for (size_t t = 0; t < spawned; t++) {
        pthread_join(threads[t], NULL);
    }

    free(threads);
    pthread_mutex_destroy(&pool.lock);
}

static int clang_merge_staging_into_global(
    IR* global_ir,
    TUTable* tu_table,
    const ClangTUStaging* task,
    const ClangProjectFileIndex* project_index,
    const char* const* clang_args,
    int num_args,
    bool* file_committed,
    CommittedEntityMap* committed_map,
    ClangBatchFileReport* out_file_reports
) {
    if (task->parse_rc != 0 || task->local_ir == NULL) {
        return -1;
    }

    const IR* local_ir = task->local_ir;
    size_t local_ent_count = ir_entity_count(local_ir);
    size_t max_fid = (size_t)project_index->max_file_id;

    bool* commit_now = (bool*)calloc(max_fid + 1, sizeof(bool));
    bool* file_tu_valid = (bool*)calloc(max_fid + 1, sizeof(bool));
    size_t* file_ent_added = (size_t*)calloc(max_fid + 1, sizeof(size_t));
    EntityID* local_to_global_ent = (EntityID*)calloc(local_ent_count + 1, sizeof(EntityID));
    if (commit_now == NULL || file_tu_valid == NULL ||
        file_ent_added == NULL || local_to_global_ent == NULL) {
        free(commit_now);
        free(file_tu_valid);
        free(file_ent_added);
        free(local_to_global_ent);
        return -1;
    }

    /* Identify which FileIDs present in local_ir are being committed for the first time */
    for (EntityID lid = 1; lid <= local_ent_count; lid++) {
        const IREntity* lent = ir_get_entity_const(local_ir, lid);
        if (lent == NULL) continue;
        FileID fid = lent->source_range.file_id;
        if (fid == IR_INVALID_FILE_ID || (size_t)fid > max_fid) continue;
        if (!file_committed[fid]) {
            commit_now[fid] = true;
        }
        if (lent->type == IR_TYPE_TRANSLATION_UNIT && lent->status == IR_STATUS_VALID) {
            file_tu_valid[fid] = true;
        }
    }

    /* Pass 1: Commit new entities in deterministic local ID order; map already-committed header entities */
    for (EntityID lid = 1; lid <= local_ent_count; lid++) {
        const IREntity* lent = ir_get_entity_const(local_ir, lid);
        if (lent == NULL) continue;
        FileID fid = lent->source_range.file_id;
        if (fid == IR_INVALID_FILE_ID || (size_t)fid > max_fid) continue;

        if (commit_now[fid]) {
            EntityID g_parent = (lent->parent_id != IR_INVALID_ID && lent->parent_id <= local_ent_count)
                ? local_to_global_ent[lent->parent_id]
                : IR_INVALID_ID;
            EntityID gid = ir_add_entity(
                global_ir,
                lent->type,
                lent->name,
                g_parent,
                lent->source_range,
                lent->provenance,
                lent->status
            );
            if (gid == IR_INVALID_ID) {
                continue;
            }
            if (lent->linkage != IR_LINKAGE_INVALID) {
                ir_set_entity_linkage(global_ir, gid, lent->linkage);
            }
            if (lent->storage_class != IR_STORAGE_INVALID) {
                ir_set_entity_storage_class(global_ir, gid, lent->storage_class);
            }
            if (lent->storage_duration != IR_DURATION_INVALID) {
                ir_set_entity_storage_duration(global_ir, gid, lent->storage_duration);
            }
            if (lent->role != IR_ROLE_INVALID) {
                ir_set_entity_role(global_ir, gid, lent->role);
            }
            local_to_global_ent[lid] = gid;
            file_ent_added[fid]++;

            size_t fidx = project_index->index_by_fid[fid];
            if (fidx != SIZE_MAX && project_index->entries[fidx].is_header) {
                const IREntity* gent = ir_get_entity_const(global_ir, gid);
                committed_map_put(
                    committed_map,
                    fid,
                    lent->source_range.start_byte,
                    lent->source_range.end_byte,
                    lent->type,
                    gent != NULL ? gent->name : NULL,
                    gid
                );
            }
        } else {
            EntityID existing = committed_map_find(
                committed_map,
                fid,
                lent->source_range.start_byte,
                lent->source_range.end_byte,
                lent->type,
                lent->name
            );
            local_to_global_ent[lid] = existing;
        }
    }

    /* Pass 2: Remap local TypeTable -> global TypeTable in topological ID order */
    const TypeTable* local_types = ir_get_type_table_const(local_ir);
    TypeTable* global_types = ir_get_type_table(global_ir);
    size_t local_type_count = type_table_count(local_types);
    TypeID* local_to_global_type = (TypeID*)calloc(local_type_count + 1, sizeof(TypeID));
    if (local_to_global_type != NULL) {
        for (TypeID ltid = 1; ltid <= (TypeID)local_type_count; ltid++) {
            const TypeNode* node = type_table_get(local_types, ltid);
            if (node == NULL) continue;

            TypeID gtid = TYPE_INVALID_ID;
            switch (node->kind) {
                case TYPE_BUILTIN:
                    gtid = type_table_intern_builtin(global_types, node->as.builtin);
                    break;
                case TYPE_POINTER:
                    if (node->as.inner_type <= local_type_count) {
                        gtid = type_table_intern_pointer(
                            global_types,
                            local_to_global_type[node->as.inner_type]
                        );
                    }
                    break;
                case TYPE_CONST:
                    if (node->as.inner_type <= local_type_count) {
                        gtid = type_table_intern_const(
                            global_types,
                            local_to_global_type[node->as.inner_type]
                        );
                    }
                    break;
                case TYPE_ARRAY:
                    if (node->as.array.elem <= local_type_count) {
                        gtid = type_table_intern_array(
                            global_types,
                            local_to_global_type[node->as.array.elem],
                            node->as.array.size
                        );
                    }
                    break;
                case TYPE_RECORD:
                    if (node->as.symbol_id <= local_ent_count) {
                        EntityID gsym = local_to_global_ent[node->as.symbol_id];
                        if (gsym != IR_INVALID_ID) {
                            gtid = type_table_intern_record(global_types, (SymbolID)gsym);
                        }
                    }
                    break;
                case TYPE_TYPEDEF:
                    if (node->as.typedef_info.symbol_id <= local_ent_count &&
                        node->as.typedef_info.aliased_type <= local_type_count) {
                        EntityID gsym = local_to_global_ent[node->as.typedef_info.symbol_id];
                        TypeID gunder = local_to_global_type[node->as.typedef_info.aliased_type];
                        if (gsym != IR_INVALID_ID && gunder != TYPE_INVALID_ID) {
                            gtid = type_table_intern_typedef(global_types, (SymbolID)gsym, gunder);
                        } else if (gunder != TYPE_INVALID_ID) {
                            gtid = gunder;
                        }
                    }
                    break;
                case TYPE_FUNCTION: {
                    TypeID gret = node->as.function_info.return_type <= local_type_count
                        ? local_to_global_type[node->as.function_info.return_type]
                        : TYPE_INVALID_ID;
                    uint32_t pc = node->as.function_info.param_count;
                    TypeID* gparams = pc > 0 ? (TypeID*)malloc((size_t)pc * sizeof(TypeID)) : NULL;
                    bool params_ok = (pc == 0 || gparams != NULL);
                    for (uint32_t p = 0; params_ok && p < pc; p++) {
                        TypeID lpt = node->as.function_info.params[p];
                        gparams[p] = (lpt <= local_type_count)
                            ? local_to_global_type[lpt]
                            : TYPE_INVALID_ID;
                        if (gparams[p] == TYPE_INVALID_ID) {
                            params_ok = false;
                        }
                    }
                    if (params_ok && gret != TYPE_INVALID_ID) {
                        gtid = type_table_intern_function(global_types, gret, gparams, pc);
                    }
                    free(gparams);
                    break;
                }
            }
            local_to_global_type[ltid] = gtid;
        }

        /* Pass 3: Assign remapped TypeIDs onto newly-committed entities */
        for (EntityID lid = 1; lid <= local_ent_count; lid++) {
            const IREntity* lent = ir_get_entity_const(local_ir, lid);
            if (lent == NULL) continue;
            FileID fid = lent->source_range.file_id;
            if (fid == IR_INVALID_FILE_ID || (size_t)fid > max_fid || !commit_now[fid]) continue;
            if (lent->type_id != TYPE_INVALID_ID && lent->type_id <= local_type_count) {
                TypeID gtid = local_to_global_type[lent->type_id];
                if (gtid != TYPE_INVALID_ID && local_to_global_ent[lid] != IR_INVALID_ID) {
                    ir_set_entity_type_id(global_ir, local_to_global_ent[lid], gtid);
                }
            }
        }
        free(local_to_global_type);
    }

    /* Pass 4: Copy FileIncludeTable scanned markers and #include entries for newly-committed files */
    const FileIncludeTable* local_inc = ir_get_include_table_const(local_ir);
    FileIncludeTable* global_inc = ir_get_include_table(global_ir);
    for (size_t fid = 1; fid <= max_fid; fid++) {
        if (commit_now[fid] && file_include_table_is_scanned(local_inc, (FileID)fid)) {
            file_include_table_mark_scanned(global_inc, (FileID)fid);
        }
    }
    size_t inc_count = file_include_table_count(local_inc);
    for (IncludeID iid = 1; iid <= (IncludeID)inc_count; iid++) {
        const FileIncludeEntry* ie = file_include_table_get(local_inc, iid);
        if (ie == NULL) continue;
        if (ie->source_file_id != IR_INVALID_FILE_ID &&
            (size_t)ie->source_file_id <= max_fid &&
            commit_now[ie->source_file_id]) {
            file_include_table_add(
                global_inc,
                ie->source_file_id,
                ie->kind,
                ie->raw_path,
                ie->resolved_path,
                ie->target_file_id,
                ie->resolution,
                ie->source_range
            );
        }
    }

    /* Pass 5: Register .c TU membership in TUTable if valid */
    if (tu_table != NULL &&
        !task->is_header &&
        task->main_file_id <= max_fid &&
        file_tu_valid[task->main_file_id]) {
        TranslationUnitID tuid = tu_table_register(
            tu_table,
            task->main_file_id,
            IR_PROV_CLANG,
            clang_args,
            num_args > 0 ? (size_t)num_args : 0
        );
        if (tuid != TU_INVALID_ID) {
            for (EntityID lid = 1; lid <= local_ent_count; lid++) {
                const IREntity* lent = ir_get_entity_const(local_ir, lid);
                if (lent != NULL &&
                    lent->source_range.file_id == task->main_file_id &&
                    local_to_global_ent[lid] != IR_INVALID_ID) {
                    (void)tu_table_add_entity(tu_table, tuid, local_to_global_ent[lid]);
                }
            }
        }
    }

    /* Finalize commit flags & per-file reports */
    for (size_t fid = 1; fid <= max_fid; fid++) {
        if (!commit_now[fid]) continue;
        file_committed[fid] = true;
        size_t fidx = project_index->index_by_fid[fid];
        if (out_file_reports != NULL && fidx != SIZE_MAX) {
            out_file_reports[fidx].ok = file_tu_valid[fid];
            out_file_reports[fidx].entities_added = file_ent_added[fid];
            if ((FileID)fid == task->main_file_id) {
                out_file_reports[fidx].parsed_as_tu = true;
                out_file_reports[fidx].timings = task->timings;
            }
        }
    }

    free(local_to_global_ent);
    free(file_ent_added);
    free(file_tu_valid);
    free(commit_now);
    return 0;
}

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
) {
    if (out_timings != NULL) {
        memset(out_timings, 0, sizeof(*out_timings));
    }
    if (ir == NULL || file_ids == NULL || file_paths == NULL ||
        num_args < 0 || (num_args > 0 && clang_args == NULL)) {
        return -1;
    }
    if (file_count == 0) {
        return 0;
    }

    uint64_t t_wall0 = clang_monotonic_ns();

    ClangProjectFileIndex project_index;
    if (clang_project_index_init(&project_index, file_ids, file_paths, file_count) != 0) {
        return -1;
    }

    if (out_file_reports != NULL) {
        for (size_t i = 0; i < file_count; i++) {
            out_file_reports[i] = (ClangBatchFileReport){
                .path = file_paths[i],
                .file_id = file_ids[i],
                .is_header = project_index.entries[i].is_header,
                .ok = false,
                .parsed_as_tu = false,
                .entities_added = 0,
                .timings = {0, 0, 0}
            };
        }
    }

    int effective_num_args = 0;
    const char** effective_args = clang_build_effective_args(clang_args, num_args, &effective_num_args);
    if (effective_args == NULL) {
        clang_project_index_destroy(&project_index);
        return -1;
    }

    /* Resolve worker thread count */
    size_t workers = num_threads;
    if (workers == 0) {
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        workers = ncpu > 0 ? (size_t)ncpu : 1;
        if (workers > 8) workers = 8;
    }

    bool* file_committed = (bool*)calloc((size_t)project_index.max_file_id + 1, sizeof(bool));
    CommittedEntityMap committed_map = {0};
    if (file_committed == NULL || committed_map_init(&committed_map, 512) != 0) {
        free(file_committed);
        committed_map_destroy(&committed_map);
        free((void*)effective_args);
        clang_project_index_destroy(&project_index);
        return -1;
    }

    /* Stage 1: Collect all .c translation units in deterministic sorted order */
    size_t c_count = 0;
    for (size_t i = 0; i < file_count; i++) {
        if (!project_index.entries[i].is_header) c_count++;
    }

    uint64_t sum_lc_parse_ns = 0;
    uint64_t sum_imus_extract_ns = 0;
    uint64_t sum_lc_dispose_ns = 0;
    uint64_t total_merge_ns = 0;
    size_t tus_parsed = 0;
    size_t orphan_headers = 0;

    if (c_count > 0) {
        ClangTUStaging* c_tasks = (ClangTUStaging*)calloc(c_count, sizeof(ClangTUStaging));
        if (c_tasks != NULL) {
            size_t k = 0;
            for (size_t i = 0; i < file_count; i++) {
                if (project_index.entries[i].is_header) continue;
                c_tasks[k++] = (ClangTUStaging){
                    .file_index = i,
                    .main_file_id = file_ids[i],
                    .main_file_path = file_paths[i],
                    .is_header = false,
                    .extract_project_headers = true,
                    .local_ir = NULL,
                    .parse_rc = -1,
                    .timings = {0, 0, 0}
                };
            }

            clang_execute_staged_pool(
                c_tasks,
                c_count,
                &project_index,
                effective_args,
                effective_num_args,
                workers
            );

            uint64_t t_merge0 = clang_monotonic_ns();
            for (size_t i = 0; i < c_count; i++) {
                tus_parsed++;
                sum_lc_parse_ns += c_tasks[i].timings.libclang_parse_ns;
                sum_imus_extract_ns += c_tasks[i].timings.imus_extract_ns;
                sum_lc_dispose_ns += c_tasks[i].timings.libclang_dispose_ns;
                (void)clang_merge_staging_into_global(
                    ir,
                    tu_table,
                    &c_tasks[i],
                    &project_index,
                    clang_args,
                    num_args,
                    file_committed,
                    &committed_map,
                    out_file_reports
                );
                ir_destroy(c_tasks[i].local_ir);
            }
            total_merge_ns += clang_monotonic_ns() - t_merge0;
            free(c_tasks);
        }
    }

    /* Stage 2: Orphan .h fallback for any headers not included by any .c TU */
    size_t orphan_count = 0;
    for (size_t i = 0; i < file_count; i++) {
        FileID fid = file_ids[i];
        if (project_index.entries[i].is_header &&
            fid <= project_index.max_file_id &&
            !file_committed[fid]) {
            orphan_count++;
        }
    }

    if (orphan_count > 0) {
        ClangTUStaging* h_tasks = (ClangTUStaging*)calloc(orphan_count, sizeof(ClangTUStaging));
        if (h_tasks != NULL) {
            size_t k = 0;
            for (size_t i = 0; i < file_count; i++) {
                FileID fid = file_ids[i];
                if (project_index.entries[i].is_header &&
                    fid <= project_index.max_file_id &&
                    !file_committed[fid]) {
                    h_tasks[k++] = (ClangTUStaging){
                        .file_index = i,
                        .main_file_id = fid,
                        .main_file_path = file_paths[i],
                        .is_header = true,
                        .extract_project_headers = false,
                        .local_ir = NULL,
                        .parse_rc = -1,
                        .timings = {0, 0, 0}
                    };
                }
            }

            clang_execute_staged_pool(
                h_tasks,
                orphan_count,
                &project_index,
                effective_args,
                effective_num_args,
                workers
            );

            uint64_t t_merge0 = clang_monotonic_ns();
            for (size_t i = 0; i < orphan_count; i++) {
                tus_parsed++;
                orphan_headers++;
                sum_lc_parse_ns += h_tasks[i].timings.libclang_parse_ns;
                sum_imus_extract_ns += h_tasks[i].timings.imus_extract_ns;
                sum_lc_dispose_ns += h_tasks[i].timings.libclang_dispose_ns;
                (void)clang_merge_staging_into_global(
                    ir,
                    tu_table,
                    &h_tasks[i],
                    &project_index,
                    clang_args,
                    num_args,
                    file_committed,
                    &committed_map,
                    out_file_reports
                );
                ir_destroy(h_tasks[i].local_ir);
            }
            total_merge_ns += clang_monotonic_ns() - t_merge0;
            free(h_tasks);
        }
    }

    /* Tally valid vs failed files */
    size_t files_ingested = 0;
    size_t files_failed = 0;
    for (size_t i = 0; i < file_count; i++) {
        FileID fid = file_ids[i];
        bool ok = false;
        if (out_file_reports != NULL) {
            ok = out_file_reports[i].ok;
        } else if (fid <= project_index.max_file_id && file_committed[fid]) {
            for (EntityID eid = 1; eid <= ir_entity_count(ir); eid++) {
                const IREntity* ent = ir_get_entity_const(ir, eid);
                if (ent != NULL &&
                    ent->type == IR_TYPE_TRANSLATION_UNIT &&
                    ent->source_range.file_id == fid) {
                    ok = (ent->status == IR_STATUS_VALID);
                    break;
                }
            }
        }
        if (ok) files_ingested++;
        else files_failed++;
    }

    if (out_timings != NULL) {
        out_timings->wall_ns = clang_monotonic_ns() - t_wall0;
        out_timings->libclang_parse_ns = sum_lc_parse_ns;
        out_timings->imus_extract_ns = sum_imus_extract_ns;
        out_timings->libclang_dispose_ns = sum_lc_dispose_ns;
        out_timings->merge_ns = total_merge_ns;
        out_timings->worker_threads = workers;
        out_timings->tus_parsed = tus_parsed;
        out_timings->orphan_headers = orphan_headers;
        out_timings->files_ingested = files_ingested;
        out_timings->files_failed = files_failed;
    }

    committed_map_destroy(&committed_map);
    free(file_committed);
    free((void*)effective_args);
    clang_project_index_destroy(&project_index);
    return 0;
}
