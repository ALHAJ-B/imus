#include "../../include/export/analysis_json.h"
#include "../../experiments/pdg_proto/pdg.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define EXPORT_PATH_MAX 2048
#define EXPORT_IO_BUF_SIZE (64U * 1024U)
#define EXPORT_SNIPPET_MAX_BYTES 2047U

AnalysisExportOptions analysis_export_default_options(void) {
    AnalysisExportOptions opts = {
        .project_root = NULL,
        .analysis_level = "L3",
        .symbols_reconciled = true,
        .calls_resolved = true
    };
    return opts;
}

/* ============================================================================
 * JSON & Enum String Helpers
 * ============================================================================ */

static void write_json_string_n(FILE* out, const char* value, size_t len) {
    if (value == NULL) {
        fputs("null", out);
        return;
    }
    fputc('"', out);
    const unsigned char* p = (const unsigned char*)value;
    const unsigned char* end = p + len;
    const unsigned char* run_start = p;

    while (p < end) {
        unsigned char c = *p;
        if (c >= 0x20 && c != '"' && c != '\\') {
            p++;
            continue;
        }
        if (p > run_start) {
            fwrite(run_start, 1, (size_t)(p - run_start), out);
        }
        switch (c) {
            case '"':  fwrite("\\\"", 1, 2, out); break;
            case '\\': fwrite("\\\\", 1, 2, out); break;
            case '\b': fwrite("\\b", 1, 2, out); break;
            case '\f': fwrite("\\f", 1, 2, out); break;
            case '\n': fwrite("\\n", 1, 2, out); break;
            case '\r': fwrite("\\r", 1, 2, out); break;
            case '\t': fwrite("\\t", 1, 2, out); break;
            default:
                fprintf(out, "\\u%04x", (unsigned)c);
                break;
        }
        p++;
        run_start = p;
    }
    if (p > run_start) {
        fwrite(run_start, 1, (size_t)(p - run_start), out);
    }
    fputc('"', out);
}

static void write_json_string(FILE* out, const char* value) {
    if (value == NULL) {
        fputs("null", out);
        return;
    }
    write_json_string_n(out, value, strlen(value));
}

static const char* provenance_name(IRProvenance prov) {
    switch (prov) {
        case IR_PROV_CLANG: return "CLANG";
        case IR_PROV_TREE_SITTER: return "TREE_SITTER";
        default: return "UNKNOWN";
    }
}

static const char* ir_status_name(IRStatus st) {
    switch (st) {
        case IR_STATUS_VALID: return "VALID";
        case IR_STATUS_PARTIAL: return "PARTIAL";
        case IR_STATUS_ERROR_NODE: return "ERROR_NODE";
        default: return "UNKNOWN";
    }
}

static const char* ir_type_name(IRType type) {
    switch (type) {
        case IR_TYPE_TRANSLATION_UNIT: return "TRANSLATION_UNIT";
        case IR_TYPE_FUNCTION: return "FUNCTION";
        case IR_TYPE_FUNCTION_DECL: return "FUNCTION_DECL";
        case IR_TYPE_FUNCTION_DEF: return "FUNCTION_DEF";
        case IR_TYPE_GLOBAL_VARIABLE: return "GLOBAL_VARIABLE";
        case IR_TYPE_STRUCT_DEF: return "STRUCT_DEF";
        case IR_TYPE_UNION_DEF: return "UNION_DEF";
        case IR_TYPE_ENUM_DEF: return "ENUM_DEF";
        case IR_TYPE_ENUM_MEMBER: return "ENUM_MEMBER";
        case IR_TYPE_FIELD: return "FIELD";
        case IR_TYPE_TYPEDEF: return "TYPEDEF";
        case IR_TYPE_PARAMETER: return "PARAMETER";
        case IR_TYPE_VARIABLE: return "VARIABLE";
        default: return "ENTITY";
    }
}

static const char* linkage_name(IRLinkage linkage) {
    switch (linkage) {
        case IR_LINKAGE_NONE: return "NONE";
        case IR_LINKAGE_INTERNAL: return "INTERNAL";
        case IR_LINKAGE_EXTERNAL: return "EXTERNAL";
        case IR_LINKAGE_UNKNOWN: return "UNKNOWN";
        default: return "INVALID";
    }
}

static const char* storage_class_name(IRStorageClass sc) {
    switch (sc) {
        case IR_STORAGE_NONE: return "NONE";
        case IR_STORAGE_AUTO: return "AUTO";
        case IR_STORAGE_REGISTER: return "REGISTER";
        case IR_STORAGE_STATIC: return "STATIC";
        case IR_STORAGE_EXTERN: return "EXTERN";
        case IR_STORAGE_TYPEDEF: return "TYPEDEF";
        case IR_STORAGE_THREAD_LOCAL: return "THREAD_LOCAL";
        case IR_STORAGE_UNKNOWN: return "UNKNOWN";
        default: return "INVALID";
    }
}

static const char* include_kind_name(IRIncludeKind kind) {
    switch (kind) {
        case IR_INCLUDE_KIND_LOCAL: return "LOCAL";
        case IR_INCLUDE_KIND_SYSTEM: return "SYSTEM";
        default: return "UNKNOWN";
    }
}

static const char* include_res_name(IRIncludeResolution res) {
    switch (res) {
        case IR_INCLUDE_RES_RESOLVED: return "RESOLVED";
        case IR_INCLUDE_RES_EXTERNAL_SYSTEM: return "EXTERNAL_SYSTEM";
        default: return "UNRESOLVED";
    }
}

static const char* cfg_status_name(CFGAnalysisStatus st) {
    switch (st) {
        case CFG_STATUS_UNANALYZED: return "UNANALYZED";
        case CFG_STATUS_COMPLETE: return "COMPLETE";
        case CFG_STATUS_PARTIAL: return "PARTIAL";
        default: return "UNKNOWN";
    }
}

static const char* dfg_status_name(DFGAnalysisStatus st) {
    switch (st) {
        case DFG_STATUS_UNANALYZED: return "UNANALYZED";
        case DFG_STATUS_COMPLETE: return "COMPLETE";
        case DFG_STATUS_PARTIAL: return "PARTIAL";
        default: return "UNKNOWN";
    }
}

static const char* pdg_status_name(PDGAnalysisStatus st) {
    switch (st) {
        case PDG_STATUS_COMPLETE: return "COMPLETE";
        case PDG_STATUS_PARTIAL: return "PARTIAL";
        default: return "UNKNOWN";
    }
}

static const char* cfg_block_kind_name(BasicBlockKind kind) {
    switch (kind) {
        case BB_KIND_ENTRY: return "ENTRY";
        case BB_KIND_NORMAL: return "NORMAL";
        case BB_KIND_EXIT: return "EXIT";
        default: return "UNKNOWN";
    }
}

static const char* cfg_edge_type_name(EdgeType type) {
    switch (type) {
        case EDGE_TRUE: return "TRUE";
        case EDGE_FALSE: return "FALSE";
        case EDGE_UNCONDITIONAL: return "UNCONDITIONAL";
        case EDGE_SWITCH_CASE: return "SWITCH_CASE";
        case EDGE_SWITCH_DEFAULT: return "SWITCH_DEFAULT";
        case EDGE_BACK_EDGE: return "BACK_EDGE";
        case EDGE_EXCEPTION: return "EXCEPTION";
        case EDGE_INDIRECT_BRANCH: return "INDIRECT_BRANCH";
        case EDGE_CALL: return "CALL";
        case EDGE_RETURN: return "RETURN";
        default: return "UNKNOWN";
    }
}

static const char* cfg_certainty_name(CFGEdgeCertainty cert) {
    switch (cert) {
        case CFG_CERTAINTY_CONFIRMED: return "CONFIRMED";
        case CFG_CERTAINTY_POSSIBLE: return "POSSIBLE";
        case CFG_CERTAINTY_UNRESOLVED: return "UNRESOLVED";
        default: return "UNKNOWN";
    }
}

static const char* dfg_certainty_name(DFGCertainty cert) {
    switch (cert) {
        case DFG_CERTAINTY_CONFIRMED: return "CONFIRMED";
        case DFG_CERTAINTY_POSSIBLE: return "POSSIBLE";
        default: return "UNKNOWN";
    }
}

static const char* dfg_alias_name(DFGAliasKind alias) {
    switch (alias) {
        case DFG_ALIAS_NONE: return "NONE";
        case DFG_ALIAS_MUST: return "MUST";
        case DFG_ALIAS_MAY: return "MAY";
        default: return "UNKNOWN";
    }
}

static const char* mem_loc_kind_name(MemoryLocKind kind) {
    switch (kind) {
        case MEM_LOC_STACK: return "STACK";
        case MEM_LOC_GLOBAL: return "GLOBAL";
        case MEM_LOC_HEAP: return "HEAP";
        case MEM_LOC_PARAM_POINTED: return "PARAM_POINTED";
        case MEM_LOC_FIELD: return "FIELD";
        case MEM_LOC_ELEMENT: return "ELEMENT";
        default: return "UNKNOWN";
    }
}

static const char* operation_name(DFGOperation op) {
    switch (op) {
        case DFG_OP_PARAM_DEF: return "PARAM_DEF";
        case DFG_OP_INIT: return "INIT";
        case DFG_OP_ASSIGN: return "ASSIGN";
        case DFG_OP_UNINIT_DEF: return "UNINIT_DEF";
        case DFG_OP_LITERAL: return "LITERAL";
        case DFG_OP_SIZEOF: return "SIZEOF";
        case DFG_OP_UNARY: return "UNARY";
        case DFG_OP_BINARY: return "BINARY";
        case DFG_OP_CAST: return "CAST";
        case DFG_OP_CONDITIONAL: return "CONDITIONAL";
        case DFG_OP_INIT_LIST: return "INIT_LIST";
        case DFG_OP_ADDRESS_OF: return "ADDRESS_OF";
        case DFG_OP_PHI: return "PHI";
        case DFG_OP_MEM_ENTRY: return "MEM_ENTRY";
        case DFG_OP_LOAD: return "LOAD";
        case DFG_OP_STORE: return "STORE";
        case DFG_OP_CALL: return "CALL";
        case DFG_OP_FUNC_REF: return "FUNC_REF";
        case DFG_OP_RETURN: return "RETURN";
        case DFG_OP_UNKNOWN: return "UNKNOWN";
        case DFG_OP_CONDITION: return "CONDITION";
        default: return "INVALID";
    }
}

static const char* pdg_node_kind_name(PDGNodeKind kind) {
    switch (kind) {
        case PDG_NODE_OPERATION: return "OPERATION";
        case PDG_NODE_ENTRY: return "ENTRY";
        case PDG_NODE_CONTROL_PREDICATE: return "CONTROL_PREDICATE";
        case PDG_NODE_CONTROL_JUMP: return "CONTROL_JUMP";
        default: return "UNKNOWN";
    }
}

static const char* pdg_edge_kind_name(PDGEdgeKind kind) {
    switch (kind) {
        case PDG_EDGE_DATA_FLOW: return "DATA_DEPENDENCY";
        case PDG_EDGE_MEMORY_DEP: return "MEMORY_DEPENDENCY";
        case PDG_EDGE_CONTROL_DEP: return "CONTROL_DEPENDENCY";
        default: return "UNKNOWN";
    }
}

static void write_source_range_val(FILE* out, SourceRange range) {
    if (range.file_id == IR_INVALID_FILE_ID) {
        fputs("null", out);
        return;
    }
    fprintf(
        out,
        "{\"file_id\":%u,\"start_line\":%u,\"start_col\":%u,\"end_line\":%u,\"end_col\":%u}",
        range.file_id,
        range.start_line,
        range.start_col,
        range.end_line,
        range.end_col
    );
}

/* ============================================================================
 * Read-Once Source File Cache with O(1) Line-Offset Table of Contents
 * ============================================================================ */

typedef struct {
    char* data;
    size_t len;
    size_t* line_offsets; /* line_count + 1 entries: line L (1-based) spans [line_offsets[L-1], line_offsets[L]) */
    size_t line_count;
    bool loaded;
    bool open_failed;
} SourceFileEntry;

typedef struct {
    SourceFileEntry* entries; /* Indexed by FileID (1 .. capacity - 1) */
    size_t capacity;
} SourceFileCache;

static int source_file_cache_init(SourceFileCache* cache, size_t max_file_id) {
    cache->entries = NULL;
    cache->capacity = 0;
    size_t cap = max_file_id + 1;
    cache->entries = (SourceFileEntry*)calloc(cap, sizeof(SourceFileEntry));
    if (cache->entries == NULL) {
        return -1;
    }
    cache->capacity = cap;
    return 0;
}

static void source_file_cache_destroy(SourceFileCache* cache) {
    if (cache == NULL) return;
    if (cache->entries != NULL) {
        for (size_t i = 0; i < cache->capacity; i++) {
            free(cache->entries[i].data);
            free(cache->entries[i].line_offsets);
        }
        free(cache->entries);
    }
    cache->entries = NULL;
    cache->capacity = 0;
}

static const SourceFileEntry* source_file_cache_get(
    SourceFileCache* cache,
    const IR* ir,
    FileID fid
) {
    if (cache == NULL || cache->entries == NULL ||
        fid == IR_INVALID_FILE_ID || (size_t)fid >= cache->capacity) {
        return NULL;
    }

    SourceFileEntry* entry = &cache->entries[fid];
    if (entry->loaded) {
        return entry->open_failed ? NULL : entry;
    }
    entry->loaded = true;

    const char* path = ir_get_file_path(ir, fid);
    FILE* fp = path != NULL ? fopen(path, "rb") : NULL;
    if (fp == NULL) {
        entry->open_failed = true;
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        entry->open_failed = true;
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        entry->open_failed = true;
        return NULL;
    }

    size_t file_len = (size_t)sz;
    char* buf = (char*)malloc(file_len + 1);
    if (buf == NULL) {
        fclose(fp);
        entry->open_failed = true;
        return NULL;
    }
    size_t nread = file_len > 0 ? fread(buf, 1, file_len, fp) : 0;
    fclose(fp);
    buf[nread] = '\0';

    /* Build line_offsets[] table of contents in one single linear pass */
    size_t nl_count = 0;
    for (size_t i = 0; i < nread; i++) {
        if (buf[i] == '\n') nl_count++;
    }
    size_t line_count = (nread == 0)
        ? 0
        : (buf[nread - 1] == '\n' ? nl_count : nl_count + 1);

    size_t* offsets = (size_t*)malloc((line_count + 1) * sizeof(size_t));
    if (offsets == NULL) {
        free(buf);
        entry->open_failed = true;
        return NULL;
    }

    size_t cur_line = 0;
    offsets[0] = 0;
    for (size_t i = 0; i < nread; i++) {
        if (buf[i] == '\n') {
            cur_line++;
            offsets[cur_line] = i + 1;
        }
    }
    offsets[line_count] = nread;

    entry->data = buf;
    entry->len = nread;
    entry->line_offsets = offsets;
    entry->line_count = line_count;
    return entry;
}

static void write_source_text_for_range(
    FILE* out,
    const IR* ir,
    SourceFileCache* cache,
    SourceRange range
) {
    if (range.file_id == IR_INVALID_FILE_ID || range.start_line == 0 || range.end_line < range.start_line) {
        fputs("null", out);
        return;
    }

    if (cache != NULL) {
        const SourceFileEntry* entry = source_file_cache_get(cache, ir, range.file_id);
        if (entry == NULL || entry->line_count == 0 || (size_t)range.start_line > entry->line_count) {
            fputs("null", out);
            return;
        }
        size_t start_off = entry->line_offsets[range.start_line - 1];
        size_t clamped_end_line = (size_t)range.end_line <= entry->line_count
            ? (size_t)range.end_line
            : entry->line_count;
        size_t end_off = entry->line_offsets[clamped_end_line];
        if (end_off <= start_off) {
            fputs("null", out);
            return;
        }
        size_t slice_len = end_off - start_off;
        if (slice_len > EXPORT_SNIPPET_MAX_BYTES) {
            slice_len = EXPORT_SNIPPET_MAX_BYTES;
        }
        write_json_string_n(out, entry->data + start_off, slice_len);
        return;
    }

    /* Fallback for standalone analysis_write_function_bundle_json() calls without a shared cache */
    const char* path = ir_get_file_path(ir, range.file_id);
    FILE* source = path != NULL ? fopen(path, "r") : NULL;
    if (source == NULL) {
        fputs("null", out);
        return;
    }

    char snippet[2048] = {0};
    char line[1024];
    uint32_t line_number = 0;
    while (fgets(line, sizeof(line), source) != NULL) {
        line_number++;
        if (line_number >= range.start_line && line_number <= range.end_line) {
            size_t used = strlen(snippet);
            if (used < sizeof(snippet) - 1) {
                strncat(snippet, line, sizeof(snippet) - used - 1);
            }
        }
        if (line_number >= range.end_line) {
            break;
        }
    }
    fclose(source);
    if (snippet[0] == '\0') {
        fputs("null", out);
    } else {
        write_json_string(out, snippet);
    }
}

/* ============================================================================
 * Path & Directory Module Derivation Helpers
 * ============================================================================ */

static void compute_relative_path(
    const char* full_path,
    const char* project_root,
    char* out_rel,
    size_t out_size
) {
    if (out_size == 0) {
        return;
    }
    if (full_path == NULL) {
        out_rel[0] = '\0';
        return;
    }
    const char* rel = full_path;
    if (project_root != NULL && project_root[0] != '\0') {
        size_t rlen = strlen(project_root);
        while (rlen > 1 && project_root[rlen - 1] == '/') {
            rlen--;
        }
        if (strncmp(full_path, project_root, rlen) == 0 &&
            (full_path[rlen] == '/' || full_path[rlen] == '\0')) {
            rel = full_path + rlen;
            while (*rel == '/') {
                rel++;
            }
        }
    }
    while (rel[0] == '.' && rel[1] == '/') {
        rel += 2;
    }
    if (rel[0] == '\0') {
        rel = full_path;
    }
    size_t len = strlen(rel);
    if (len >= out_size) {
        len = out_size - 1;
    }
    memcpy(out_rel, rel, len);
    out_rel[len] = '\0';
}

static void split_dir_and_base(
    const char* rel_path,
    char* out_dir,
    size_t dir_size
) {
    const char* slash = strrchr(rel_path, '/');
    if (slash == NULL) {
        snprintf(out_dir, dir_size, ".");
        return;
    }
    size_t dlen = (size_t)(slash - rel_path);
    if (dlen == 0) {
        snprintf(out_dir, dir_size, ".");
        return;
    }
    if (dlen >= dir_size) {
        dlen = dir_size - 1;
    }
    memcpy(out_dir, rel_path, dlen);
    out_dir[dlen] = '\0';
}

static const char* classify_file_role(const char* path) {
    if (path == NULL) {
        return "OTHER";
    }
    size_t len = strlen(path);
    if (len >= 2 && strcmp(path + len - 2, ".h") == 0) {
        return "HEADER";
    }
    if (len >= 2 && strcmp(path + len - 2, ".c") == 0) {
        return "SOURCE";
    }
    return "OTHER";
}

typedef struct {
    uint32_t id;
    uint32_t parent_id;     /* 0 for root "." */
    char path[512];
    char name[128];
    FileID* direct_files;
    size_t direct_file_count;
    size_t direct_file_cap;
    size_t total_file_count;
    size_t function_count;
} ExportDirNode;

typedef struct {
    ExportDirNode* items;
    size_t count;
    size_t cap;
} ExportDirTree;

static void dir_tree_destroy(ExportDirTree* tree) {
    if (tree == NULL) {
        return;
    }
    for (size_t i = 0; i < tree->count; i++) {
        free(tree->items[i].direct_files);
    }
    free(tree->items);
}

static uint32_t dir_tree_ensure(ExportDirTree* tree, const char* dir_path) {
    const char* norm = (dir_path == NULL || dir_path[0] == '\0') ? "." : dir_path;
    for (size_t i = 0; i < tree->count; i++) {
        if (strcmp(tree->items[i].path, norm) == 0) {
            return tree->items[i].id;
        }
    }

    uint32_t parent_id = 0;
    const char* base_name = "root";
    if (strcmp(norm, ".") != 0) {
        char parent_path[512];
        const char* slash = strrchr(norm, '/');
        if (slash == NULL) {
            snprintf(parent_path, sizeof(parent_path), ".");
            base_name = norm;
        } else {
            size_t plen = (size_t)(slash - norm);
            if (plen >= sizeof(parent_path)) plen = sizeof(parent_path) - 1;
            memcpy(parent_path, norm, plen);
            parent_path[plen] = '\0';
            base_name = slash + 1;
        }
        parent_id = dir_tree_ensure(tree, parent_path);
        if (parent_id == 0) {
            return 0;
        }
    }

    if (tree->count == tree->cap) {
        size_t next_cap = tree->cap == 0 ? 16 : tree->cap * 2;
        ExportDirNode* grown = (ExportDirNode*)realloc(tree->items, next_cap * sizeof(*grown));
        if (grown == NULL) {
            return 0;
        }
        tree->items = grown;
        tree->cap = next_cap;
    }

    uint32_t new_id = (uint32_t)(tree->count + 1);
    ExportDirNode* node = &tree->items[tree->count++];
    memset(node, 0, sizeof(*node));
    node->id = new_id;
    node->parent_id = parent_id;
    snprintf(node->path, sizeof(node->path), "%s", norm);
    snprintf(node->name, sizeof(node->name), "%s", base_name);
    return new_id;
}

static int dir_tree_add_file(
    ExportDirTree* tree,
    const char* dir_path,
    FileID fid,
    size_t fn_count
) {
    uint32_t dir_id = dir_tree_ensure(tree, dir_path);
    if (dir_id == 0) {
        return -1;
    }
    ExportDirNode* leaf = &tree->items[dir_id - 1];
    if (leaf->direct_file_count == leaf->direct_file_cap) {
        size_t next_cap = leaf->direct_file_cap == 0 ? 8 : leaf->direct_file_cap * 2;
        FileID* grown = (FileID*)realloc(leaf->direct_files, next_cap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        leaf->direct_files = grown;
        leaf->direct_file_cap = next_cap;
    }
    leaf->direct_files[leaf->direct_file_count++] = fid;

    uint32_t cur = dir_id;
    while (cur != 0) {
        ExportDirNode* ancestor = &tree->items[cur - 1];
        ancestor->total_file_count++;
        ancestor->function_count += fn_count;
        cur = ancestor->parent_id;
    }
    return 0;
}

/* ============================================================================
 * Symbol & Edge Collection for Project Index
 * ============================================================================ */

static bool is_project_symbol_entity(const IR* ir, const IREntity* entity) {
    if (entity == NULL) {
        return false;
    }
    switch (entity->type) {
        case IR_TYPE_FUNCTION:
        case IR_TYPE_FUNCTION_DECL:
        case IR_TYPE_FUNCTION_DEF:
        case IR_TYPE_GLOBAL_VARIABLE:
        case IR_TYPE_TYPEDEF:
            return entity->name != NULL && entity->name[0] != '\0';
        case IR_TYPE_STRUCT_DEF:
        case IR_TYPE_UNION_DEF:
        case IR_TYPE_ENUM_DEF:
            return true; /* Include anonymous record/enum defs referenced by typedefs */
        case IR_TYPE_FIELD:
        case IR_TYPE_ENUM_MEMBER: {
            if (entity->name == NULL || entity->name[0] == '\0') {
                return false;
            }
            const IREntity* parent = ir_get_entity_const(ir, entity->parent_id);
            return parent != NULL &&
                   (parent->type == IR_TYPE_STRUCT_DEF ||
                    parent->type == IR_TYPE_UNION_DEF ||
                    parent->type == IR_TYPE_ENUM_DEF);
        }
        default:
            return false;
    }
}

static EntityID find_top_level_symbol_owner(const IR* ir, const IREntity* entity) {
    if (ir == NULL || entity == NULL) {
        return IR_INVALID_ID;
    }
    size_t max_steps = ir_entity_count(ir);
    EntityID cur = entity->id;
    size_t steps = 0;
    while (cur != IR_INVALID_ID && steps <= max_steps) {
        const IREntity* e = ir_get_entity_const(ir, cur);
        if (e == NULL) {
            return IR_INVALID_ID;
        }
        if (e->type == IR_TYPE_FUNCTION_DEF ||
            e->type == IR_TYPE_FUNCTION_DECL ||
            e->type == IR_TYPE_GLOBAL_VARIABLE ||
            e->type == IR_TYPE_STRUCT_DEF ||
            e->type == IR_TYPE_UNION_DEF ||
            e->type == IR_TYPE_ENUM_DEF ||
            e->type == IR_TYPE_TYPEDEF) {
            return e->id;
        }
        cur = e->parent_id;
        steps++;
    }
    return IR_INVALID_ID;
}

static bool is_call_shadowed_by_local(const IR* ir, const IREntity* call_ent, EntityID caller_fn_id) {
    if (call_ent->name == NULL || call_ent->name[0] == '\0') {
        return true;
    }
    size_t max_steps = ir_entity_count(ir);
    EntityID scope_id = call_ent->parent_id;
    size_t steps = 0;
    while (scope_id != IR_INVALID_ID && steps <= max_steps) {
        const IREntity* scope = ir_get_entity_const(ir, scope_id);
        if (scope == NULL) {
            break;
        }
        EntityID child_id = ir_get_first_child(ir, scope_id);
        while (child_id != IR_INVALID_ID) {
            const IREntity* child = ir_get_entity_const(ir, child_id);
            if (child == NULL) {
                break;
            }
            if ((child->type == IR_TYPE_PARAMETER ||
                 (child->type == IR_TYPE_VARIABLE && child->storage_class != IR_STORAGE_EXTERN)) &&
                child->name != NULL &&
                strcmp(child->name, call_ent->name) == 0 &&
                child->source_range.start_byte <= call_ent->source_range.start_byte) {
                return true;
            }
            child_id = ir_get_next_sibling(ir, child_id);
        }
        if (scope_id == caller_fn_id) {
            break;
        }
        scope_id = scope->parent_id;
        steps++;
    }
    return false;
}

typedef struct {
    const char* name;
    uint64_t hash;
    EntityID* ids;
    size_t count;
    size_t cap;
} ExportDeclBucket;

typedef struct {
    ExportDeclBucket* buckets;
    size_t cap;
    size_t used;
} ExportFuncDeclIndex;

static uint64_t export_fnv1a(const char* s) {
    uint64_t h = 14695981039346656037ULL;
    for (const unsigned char* p = (const unsigned char*)s; *p != '\0'; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

static void export_func_decl_index_destroy(ExportFuncDeclIndex* idx) {
    if (idx == NULL) return;
    if (idx->buckets != NULL) {
        for (size_t i = 0; i < idx->cap; i++) {
            free(idx->buckets[i].ids);
        }
        free(idx->buckets);
    }
    idx->buckets = NULL;
    idx->cap = 0;
    idx->used = 0;
}

static int export_func_decl_index_insert(ExportFuncDeclIndex* idx, const char* name, EntityID id) {
    if (name == NULL || name[0] == '\0') return 0;
    if (idx->cap == 0 || (idx->used + 1) * 10 >= idx->cap * 7) {
        size_t new_cap = (idx->cap == 0) ? 256 : (idx->cap * 2);
        ExportDeclBucket* nb = (ExportDeclBucket*)calloc(new_cap, sizeof(ExportDeclBucket));
        if (nb == NULL) return -1;
        size_t mask = new_cap - 1;
        for (size_t i = 0; i < idx->cap; i++) {
            if (idx->buckets[i].name == NULL) continue;
            size_t pos = (size_t)(idx->buckets[i].hash & mask);
            while (nb[pos].name != NULL) pos = (pos + 1) & mask;
            nb[pos] = idx->buckets[i];
        }
        free(idx->buckets);
        idx->buckets = nb;
        idx->cap = new_cap;
    }
    uint64_t h = export_fnv1a(name);
    size_t mask = idx->cap - 1;
    size_t pos = (size_t)(h & mask);
    while (idx->buckets[pos].name != NULL) {
        if (idx->buckets[pos].hash == h && strcmp(idx->buckets[pos].name, name) == 0) break;
        pos = (pos + 1) & mask;
    }
    ExportDeclBucket* b = &idx->buckets[pos];
    if (b->name == NULL) {
        b->name = name;
        b->hash = h;
        idx->used++;
    }
    if (b->count == b->cap) {
        size_t ncap = (b->cap == 0) ? 4 : (b->cap * 2);
        EntityID* grown = (EntityID*)realloc(b->ids, ncap * sizeof(EntityID));
        if (grown == NULL) return -1;
        b->ids = grown;
        b->cap = ncap;
    }
    b->ids[b->count++] = id;
    return 0;
}

static bool export_entities_share_tu(
    const TUTable* tus,
    const IREntity* a,
    const IREntity* b
) {
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->source_range.file_id != IR_INVALID_FILE_ID &&
        a->source_range.file_id == b->source_range.file_id) {
        return true;
    }
    if (tus == NULL) {
        return false;
    }
    size_t count_a = 0;
    size_t count_b = 0;
    const TranslationUnitID* tus_a = tu_table_get_entity_units(tus, a->id, &count_a);
    const TranslationUnitID* tus_b = tu_table_get_entity_units(tus, b->id, &count_b);
    if (count_a == 0 || count_b == 0 || tus_a == NULL || tus_b == NULL) {
        return false;
    }
    for (size_t i = 0; i < count_a; i++) {
        if (tus_a[i] == TU_INVALID_ID) continue;
        for (size_t j = 0; j < count_b; j++) {
            if (tus_a[i] == tus_b[j]) {
                return true;
            }
        }
    }
    return false;
}

/*
 * Tier-2 scoped unresolved-call prototype lookup:
 * Only links an UNRESOLVED_CALL to a FUNCTION_DECL in the caller's own file or
 * Translation Unit (included header). Never guesses across unrelated files/repos.
 */
static EntityID find_matching_unresolved_decl_indexed(
    const IR* ir,
    const TUTable* tus,
    const ExportFuncDeclIndex* decl_idx,
    const IREntity* caller,
    const char* callee_name
) {
    if (decl_idx == NULL || decl_idx->cap == 0 || caller == NULL ||
        callee_name == NULL || callee_name[0] == '\0') {
        return IR_INVALID_ID;
    }
    uint64_t h = export_fnv1a(callee_name);
    size_t mask = decl_idx->cap - 1;
    size_t pos = (size_t)(h & mask);
    const ExportDeclBucket* bucket = NULL;
    while (decl_idx->buckets[pos].name != NULL) {
        if (decl_idx->buckets[pos].hash == h &&
            strcmp(decl_idx->buckets[pos].name, callee_name) == 0) {
            bucket = &decl_idx->buckets[pos];
            break;
        }
        pos = (pos + 1) & mask;
    }
    if (bucket == NULL) {
        return IR_INVALID_ID;
    }

    FileID caller_file_id = caller->source_range.file_id;
    EntityID same_file_match = IR_INVALID_ID;
    EntityID same_tu_match = IR_INVALID_ID;
    size_t same_tu_matches = 0;

    for (size_t bi = 0; bi < bucket->count; bi++) {
        const IREntity* e = ir_get_entity_const(ir, bucket->ids[bi]);
        if (e == NULL) continue;
        if (caller_file_id != IR_INVALID_FILE_ID &&
            e->source_range.file_id == caller_file_id) {
            same_file_match = e->id;
            break;
        }
        if (export_entities_share_tu(tus, caller, e)) {
            if (same_tu_match != e->id) {
                same_tu_match = e->id;
                same_tu_matches++;
            }
        }
    }
    if (same_file_match != IR_INVALID_ID) {
        return same_file_match;
    }
    return same_tu_matches == 1 ? same_tu_match : IR_INVALID_ID;
}

typedef struct {
    uint32_t id;
    EntityID source_id;
    EntityID target_id;         /* 0 if external/indirect with no target EntityID */
    const char* target_name;    /* Non-NULL for unresolved/indirect calls */
    const char* kind;           /* "CALL","UNRESOLVED_CALL","INDIRECT_CALL","DECLARES","GLOBAL_REF","FUNC_REF","TYPE_REF" */
    const char* certainty;      /* "CONFIRMED" | "POSSIBLE" | "UNRESOLVED" */
    SourceRange source_range;
} ExportSymbolEdge;

typedef struct {
    ExportSymbolEdge* items;
    size_t count;
    size_t cap;
} ExportSymbolEdgeList;

static int symbol_edge_list_add(
    ExportSymbolEdgeList* list,
    EntityID source_id,
    EntityID target_id,
    const char* target_name,
    const char* kind,
    const char* certainty,
    SourceRange range,
    bool deduplicate_pair
) {
    if (source_id == IR_INVALID_ID || (target_id == source_id && strcmp(kind, "CALL") != 0)) {
        return 0;
    }
    if (deduplicate_pair) {
        for (size_t i = 0; i < list->count; i++) {
            if (list->items[i].source_id == source_id &&
                list->items[i].target_id == target_id &&
                strcmp(list->items[i].kind, kind) == 0) {
                return 0;
            }
        }
    }
    if (list->count == list->cap) {
        size_t next_cap = list->cap == 0 ? 64 : list->cap * 2;
        ExportSymbolEdge* grown = (ExportSymbolEdge*)realloc(list->items, next_cap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        list->items = grown;
        list->cap = next_cap;
    }
    uint32_t id = (uint32_t)(list->count + 1);
    list->items[list->count++] = (ExportSymbolEdge){
        .id = id,
        .source_id = source_id,
        .target_id = target_id,
        .target_name = target_name,
        .kind = kind,
        .certainty = certainty,
        .source_range = range
    };
    return 0;
}

static int collect_type_ref_edges_recursive(
    const IR* ir,
    const TypeTable* types,
    EntityID owner_id,
    SourceRange owner_range,
    TypeID type_id,
    ExportSymbolEdgeList* edges,
    unsigned depth
) {
    if (types == NULL || type_id == TYPE_INVALID_ID || depth > 16) {
        return 0;
    }
    const TypeNode* node = type_table_get(types, type_id);
    if (node == NULL) {
        return 0;
    }
    switch (node->kind) {
        case TYPE_BUILTIN:
            return 0;
        case TYPE_POINTER:
        case TYPE_CONST:
            return collect_type_ref_edges_recursive(
                ir, types, owner_id, owner_range, node->as.inner_type, edges, depth + 1
            );
        case TYPE_ARRAY:
            return collect_type_ref_edges_recursive(
                ir, types, owner_id, owner_range, node->as.array.elem, edges, depth + 1
            );
        case TYPE_RECORD: {
            EntityID target = (EntityID)node->as.symbol_id;
            if (target != IR_INVALID_ID && target != owner_id && ir_get_entity_const(ir, target) != NULL) {
                return symbol_edge_list_add(
                    edges, owner_id, target, NULL, "TYPE_REF", "CONFIRMED", owner_range, true
                );
            }
            return 0;
        }
        case TYPE_TYPEDEF: {
            EntityID target = (EntityID)node->as.typedef_info.symbol_id;
            if (target != IR_INVALID_ID && target != owner_id && ir_get_entity_const(ir, target) != NULL) {
                return symbol_edge_list_add(
                    edges, owner_id, target, NULL, "TYPE_REF", "CONFIRMED", owner_range, true
                );
            }
            return collect_type_ref_edges_recursive(
                ir, types, owner_id, owner_range, node->as.typedef_info.aliased_type, edges, depth + 1
            );
        }
        case TYPE_FUNCTION: {
            if (collect_type_ref_edges_recursive(
                    ir, types, owner_id, owner_range, node->as.function_info.return_type, edges, depth + 1) != 0) {
                return -1;
            }
            for (uint32_t i = 0; i < node->as.function_info.param_count; i++) {
                if (collect_type_ref_edges_recursive(
                        ir, types, owner_id, owner_range, node->as.function_info.params[i], edges, depth + 1) != 0) {
                    return -1;
                }
            }
            return 0;
        }
    }
    return 0;
}

typedef struct {
    uint32_t id;
    FileID source_file_id;
    FileID target_file_id;
    const char* kind;
    size_t weight;
} ExportFileEdge;

typedef struct {
    ExportFileEdge* items;
    size_t count;
    size_t cap;
} ExportFileEdgeList;

static int file_edge_list_bump(
    ExportFileEdgeList* list,
    FileID source_file_id,
    FileID target_file_id,
    const char* kind
) {
    if (source_file_id == IR_INVALID_FILE_ID ||
        target_file_id == IR_INVALID_FILE_ID ||
        source_file_id == target_file_id) {
        return 0;
    }
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i].source_file_id == source_file_id &&
            list->items[i].target_file_id == target_file_id &&
            strcmp(list->items[i].kind, kind) == 0) {
            list->items[i].weight++;
            return 0;
        }
    }
    if (list->count == list->cap) {
        size_t next_cap = list->cap == 0 ? 32 : list->cap * 2;
        ExportFileEdge* grown = (ExportFileEdge*)realloc(list->items, next_cap * sizeof(*grown));
        if (grown == NULL) {
            return -1;
        }
        list->items = grown;
        list->cap = next_cap;
    }
    uint32_t id = (uint32_t)(list->count + 1);
    list->items[list->count++] = (ExportFileEdge){
        .id = id,
        .source_file_id = source_file_id,
        .target_file_id = target_file_id,
        .kind = kind,
        .weight = 1
    };
    return 0;
}

static const PDG* find_pdg_for_function(
    const PDG* const* pdgs,
    size_t pdg_count,
    EntityID function_id
) {
    if (pdgs == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < pdg_count; i++) {
        if (pdgs[i] != NULL && pdgs[i]->function_id == function_id) {
            return pdgs[i];
        }
    }
    return NULL;
}

/* ============================================================================
 * 1. Repository Project Index Serializer (`project.analysis.json`)
 * ============================================================================ */

int analysis_write_project_index_json(
    FILE* output,
    const IR* ir,
    const TUTable* tus,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const PDG* const* pdgs,
    size_t pdg_count,
    const AnalysisExportOptions* options
) {
    if (output == NULL || ir == NULL) {
        return -1;
    }
    if (pdg_count > 0 && pdgs == NULL) {
        return -1;
    }

    AnalysisExportOptions opts = options != NULL ? *options : analysis_export_default_options();
    const char* level = (opts.analysis_level != NULL && opts.analysis_level[0] != '\0')
        ? opts.analysis_level
        : "L3";

    const FileIncludeTable* inc_table = ir_get_include_table_const(ir);
    const TypeTable* types = ir_get_type_table_const(ir);
    size_t file_count = ir_file_count(ir);
    size_t entity_count = ir_entity_count(ir);

    bool saw_clang = false;
    bool saw_ts = false;
    for (EntityID id = 1; id <= (EntityID)entity_count; id++) {
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e != NULL && e->type == IR_TYPE_TRANSLATION_UNIT) {
            if (e->provenance == IR_PROV_CLANG) saw_clang = true;
            if (e->provenance == IR_PROV_TREE_SITTER) saw_ts = true;
        }
    }
    const char* prov_str = (saw_clang && saw_ts) ? "MIXED"
        : saw_clang ? "CLANG"
        : saw_ts ? "TREE_SITTER"
        : "UNKNOWN";

    bool includes_extracted = file_include_table_scanned_file_count(inc_table) > 0;
    bool cfg_avail = cfgs != NULL && cfg_table_count(cfgs) > 0;
    bool dfg_avail = dfgs != NULL && dfg_table_count(dfgs) > 0;
    bool pdg_avail = pdg_count > 0;

    ExportDirTree dir_tree = {0};
    if (dir_tree_ensure(&dir_tree, ".") == 0) {
        dir_tree_destroy(&dir_tree);
        return -1;
    }

    /* Write header & analysis_state */
    fputs("{\"version\":\"0.2\",\"graph_kind\":\"PROJECT_INDEX\",\"analysis_state\":{", output);
    fputs("\"provenance\":", output);
    write_json_string(output, prov_str);
    fputs(",\"analysis_level\":", output);
    write_json_string(output, level);
    fprintf(
        output,
        ",\"includes_extracted\":%s,\"symbols_reconciled\":%s,\"calls_resolved\":%s,"
        "\"cfg_available\":%s,\"dfg_available\":%s,\"pdg_available\":%s",
        includes_extracted ? "true" : "false",
        opts.symbols_reconciled ? "true" : "false",
        opts.calls_resolved ? "true" : "false",
        cfg_avail ? "true" : "false",
        dfg_avail ? "true" : "false",
        pdg_avail ? "true" : "false"
    );

    /* Pre-tally per-file TU status, symbol counts, and function counts in a single O(N) pass */
    const char** file_status = NULL;
    size_t* file_sym_counts = NULL;
    size_t* file_fn_counts = NULL;
    if (file_count > 0) {
        file_status = (const char**)malloc((file_count + 1) * sizeof(const char*));
        file_sym_counts = (size_t*)calloc(file_count + 1, sizeof(size_t));
        file_fn_counts = (size_t*)calloc(file_count + 1, sizeof(size_t));
        if (file_status == NULL || file_sym_counts == NULL || file_fn_counts == NULL) {
            free((void*)file_status);
            free(file_sym_counts);
            free(file_fn_counts);
            dir_tree_destroy(&dir_tree);
            return -1;
        }
        for (FileID fid = 0; fid <= (FileID)file_count; fid++) {
            file_status[fid] = "FAILED";
        }
        for (EntityID eid = 1; eid <= (EntityID)entity_count; eid++) {
            const IREntity* e = ir_get_entity_const(ir, eid);
            if (e == NULL) {
                continue;
            }
            FileID fid = e->source_range.file_id;
            if (fid == IR_INVALID_FILE_ID || fid > (FileID)file_count) {
                continue;
            }
            if (e->type == IR_TYPE_TRANSLATION_UNIT) {
                file_status[fid] = e->status == IR_STATUS_VALID ? "VALID"
                    : e->status == IR_STATUS_PARTIAL ? "PARTIAL"
                    : "FAILED";
            } else if (is_project_symbol_entity(ir, e)) {
                file_sym_counts[fid]++;
                if (e->type == IR_TYPE_FUNCTION_DEF) {
                    file_fn_counts[fid]++;
                }
            }
        }
    }

    /* Write files[] and populate directory tree */
    fputs("},\"files\":[", output);
    for (FileID fid = 1; fid <= (FileID)file_count; fid++) {
        const char* raw_path = ir_get_file_path(ir, fid);
        char rel_path[EXPORT_PATH_MAX];
        char dir_path[512];
        compute_relative_path(raw_path, opts.project_root, rel_path, sizeof(rel_path));
        split_dir_and_base(rel_path, dir_path, sizeof(dir_path));

        const char* status_str = file_status[fid];
        size_t sym_count = file_sym_counts[fid];
        size_t fn_count = file_fn_counts[fid];

        if (dir_tree_add_file(&dir_tree, dir_path, fid, fn_count) != 0) {
            free((void*)file_status);
            free(file_sym_counts);
            free(file_fn_counts);
            dir_tree_destroy(&dir_tree);
            return -1;
        }

        if (fid != 1) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"path\":", fid);
        write_json_string(output, raw_path);
        fputs(",\"rel_path\":", output);
        write_json_string(output, rel_path);
        fputs(",\"dir_path\":", output);
        write_json_string(output, dir_path);
        fprintf(
            output,
            ",\"role\":\"%s\",\"status\":\"%s\",\"includes_scanned\":%s,"
            "\"symbol_count\":%zu,\"function_count\":%zu,\"tu_ids\":[",
            classify_file_role(rel_path),
            status_str,
            file_include_table_is_scanned(inc_table, fid) ? "true" : "false",
            sym_count,
            fn_count
        );
        if (tus != NULL) {
            bool first_tu = true;
            for (TranslationUnitID tid = 1; tid <= (TranslationUnitID)tu_table_count(tus); tid++) {
                const TranslationUnit* tu = tu_table_get(tus, tid);
                if (tu != NULL && tu->primary_file_id == fid) {
                    if (!first_tu) fputc(',', output);
                    fprintf(output, "%u", tid);
                    first_tu = false;
                }
            }
        }
        fputs("]}", output);
    }
    free((void*)file_status);
    free(file_sym_counts);
    free(file_fn_counts);

    /* Write directories[] (Level-2 derived modules) */
    fputs("],\"directories\":[", output);
    for (size_t i = 0; i < dir_tree.count; i++) {
        const ExportDirNode* d = &dir_tree.items[i];
        if (i != 0) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"parent_id\":", d->id);
        if (d->parent_id == 0) fputs("null", output);
        else fprintf(output, "%u", d->parent_id);
        fputs(",\"path\":", output);
        write_json_string(output, d->path);
        fputs(",\"name\":", output);
        write_json_string(output, d->name);
        fprintf(
            output,
            ",\"total_file_count\":%zu,\"function_count\":%zu,\"file_ids\":[",
            d->total_file_count,
            d->function_count
        );
        for (size_t j = 0; j < d->direct_file_count; j++) {
            if (j != 0) fputc(',', output);
            fprintf(output, "%u", d->direct_files[j]);
        }
        fputs("]}", output);
    }
    dir_tree_destroy(&dir_tree);

    /* Write file_includes[] and start file_edges[] rollup */
    ExportFileEdgeList file_edges = {0};
    fputs("],\"file_includes\":[", output);
    size_t inc_count = file_include_table_count(inc_table);
    for (IncludeID iid = 1; iid <= (IncludeID)inc_count; iid++) {
        const FileIncludeEntry* inc = file_include_table_get(inc_table, iid);
        if (inc == NULL) continue;
        if (iid != 1) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"source_file_id\":%u,\"target_file_id\":", inc->id, inc->source_file_id);
        if (inc->target_file_id == IR_INVALID_FILE_ID) fputs("null", output);
        else fprintf(output, "%u", inc->target_file_id);
        fputs(",\"raw_path\":", output);
        write_json_string(output, inc->raw_path);
        fprintf(
            output,
            ",\"include_kind\":\"%s\",\"resolution\":\"%s\",\"line\":%u}",
            include_kind_name(inc->kind),
            include_res_name(inc->resolution),
            inc->source_range.start_line
        );

        if (inc->resolution == IR_INCLUDE_RES_RESOLVED &&
            inc->target_file_id != IR_INVALID_FILE_ID) {
            if (file_edge_list_bump(&file_edges, inc->source_file_id, inc->target_file_id, "INCLUDE") != 0) {
                free(file_edges.items);
                return -1;
            }
        }
    }

    /* Write symbols[] and collect symbol_edges[] */
    ExportSymbolEdgeList sym_edges = {0};
    fputs("],\"symbols\":[", output);
    bool first_sym = true;
    for (EntityID eid = 1; eid <= (EntityID)entity_count; eid++) {
        const IREntity* e = ir_get_entity_const(ir, eid);
        if (!is_project_symbol_entity(ir, e)) {
            continue;
        }
        if (!first_sym) fputc(',', output);
        first_sym = false;

        const IREntity* parent = ir_get_entity_const(ir, e->parent_id);
        bool has_symbol_parent = parent != NULL && parent->type != IR_TYPE_TRANSLATION_UNIT;

        char type_buf[256] = {0};
        char canon_buf[256] = {0};
        if (e->type_id != TYPE_INVALID_ID) {
            ir_format_type(ir, e->type_id, type_buf, sizeof(type_buf));
            TypeID canon_id = type_table_get_canonical(types, e->type_id);
            ir_format_type(ir, canon_id, canon_buf, sizeof(canon_buf));
        }

        const char* res_status = "SELF_DEFINED";
        if (!opts.symbols_reconciled) {
            if (e->type == IR_TYPE_FUNCTION_DECL ||
                (e->type == IR_TYPE_GLOBAL_VARIABLE && e->storage_class == IR_STORAGE_EXTERN)) {
                res_status = "UNANALYZED";
            }
        } else if (e->definition_id == e->id) {
            res_status = "SELF_DEFINED";
        } else if (e->definition_id != IR_INVALID_ID) {
            res_status = "RESOLVED";
        } else if (e->resolution_state == RES_AMBIGUOUS) {
            res_status = "AMBIGUOUS";
        } else if (e->type == IR_TYPE_FUNCTION_DECL ||
                   (e->type == IR_TYPE_GLOBAL_VARIABLE && e->storage_class == IR_STORAGE_EXTERN)) {
            res_status = "UNRESOLVED";
        }

        fprintf(output, "{\"id\":%" PRIu64 ",\"parent_id\":", e->id);
        if (has_symbol_parent) fprintf(output, "%" PRIu64, e->parent_id);
        else fputs("null", output);
        fprintf(output, ",\"file_id\":%u,\"name\":", e->source_range.file_id);
        write_json_string(
            output,
            (e->name != NULL && e->name[0] != '\0') ? e->name : "<anonymous>"
        );
        fprintf(output, ",\"type\":\"%s\",\"type_id\":%u,\"type_repr\":", ir_type_name(e->type), e->type_id);
        write_json_string(output, type_buf[0] != '\0' ? type_buf : NULL);
        fputs(",\"canon_type_repr\":", output);
        write_json_string(output, canon_buf[0] != '\0' ? canon_buf : NULL);
        fprintf(
            output,
            ",\"linkage\":\"%s\",\"storage_class\":\"%s\",\"provenance\":\"%s\",\"status\":\"%s\",\"definition_id\":",
            linkage_name(e->linkage),
            storage_class_name(e->storage_class),
            provenance_name(e->provenance),
            ir_status_name(e->status)
        );
        if (e->definition_id == IR_INVALID_ID) fputs("null", output);
        else fprintf(output, "%" PRIu64, e->definition_id);
        fprintf(output, ",\"resolution_status\":\"%s\",\"source_range\":", res_status);
        write_source_range_val(output, e->source_range);

        if (e->type == IR_TYPE_FUNCTION_DEF) {
            bool has_cfg = cfgs != NULL && cfg_table_get_for_function(cfgs, e->id) != NULL;
            bool has_dfg = dfgs != NULL && dfg_table_get_for_function(dfgs, e->id) != NULL;
            bool has_pdg = find_pdg_for_function(pdgs, pdg_count, e->id) != NULL;
            fputs(",\"available_graphs\":[", output);
            bool first_g = true;
            if (has_cfg) { fputs("\"CFG\"", output); first_g = false; }
            if (has_dfg) { if (!first_g) fputc(',', output); fputs("\"DFG\"", output); first_g = false; }
            if (has_pdg) { if (!first_g) fputc(',', output); fputs("\"PDG\"", output); first_g = false; }
            fputs("],\"bundle_path\":", output);
            if (!first_g) {
                char bpath[64];
                snprintf(bpath, sizeof(bpath), "functions/fn_%" PRIu64 ".json", e->id);
                write_json_string(output, bpath);
            } else {
                fputs("null", output);
            }
        } else {
            fputs(",\"available_graphs\":[],\"bundle_path\":null", output);
        }
        fputc('}', output);

        /* Collect DECLARES edges */
        if (opts.symbols_reconciled &&
            e->definition_id != IR_INVALID_ID &&
            e->definition_id != e->id) {
            if (symbol_edge_list_add(
                    &sym_edges, e->id, e->definition_id, NULL, "DECLARES", "CONFIRMED", e->source_range, true) != 0) {
                free(sym_edges.items);
                free(file_edges.items);
                return -1;
            }
        }

        /* Collect resolved CALL edges from FUNCTION_DEF relations */
        if (opts.calls_resolved && e->type == IR_TYPE_FUNCTION_DEF) {
            for (size_t r = 0; r < e->relations.count; r++) {
                const IREdge* rel = &e->relations.data[r];
                if (rel->kind == IR_EDGE_CALL && rel->target_id != IR_INVALID_ID) {
                    if (symbol_edge_list_add(
                            &sym_edges, e->id, rel->target_id, NULL, "CALL", "CONFIRMED", rel->source_range, false) != 0) {
                        free(sym_edges.items);
                        free(file_edges.items);
                        return -1;
                    }
                }
            }
        }

        /* Collect TYPE_REF edges on top-level symbols (rolling up FIELD/PARAMETER types to their owner) */
        EntityID type_owner = has_symbol_parent ? e->parent_id : e->id;
        if (e->type_id != TYPE_INVALID_ID) {
            if (collect_type_ref_edges_recursive(
                    ir, types, type_owner, e->source_range, e->type_id, &sym_edges, 0) != 0) {
                free(sym_edges.items);
                free(file_edges.items);
                return -1;
            }
        }
    }

    /* Pre-index IR_TYPE_FUNCTION_DECL by name for O(1) unresolved call matching */
    ExportFuncDeclIndex func_decl_idx = {0};
    if (opts.calls_resolved) {
        for (EntityID eid = 1; eid <= (EntityID)entity_count; eid++) {
            const IREntity* e = ir_get_entity_const(ir, eid);
            if (e != NULL && e->type == IR_TYPE_FUNCTION_DECL &&
                e->name != NULL && e->name[0] != '\0') {
                if (export_func_decl_index_insert(&func_decl_idx, e->name, eid) != 0) {
                    export_func_decl_index_destroy(&func_decl_idx);
                    free(sym_edges.items);
                    free(file_edges.items);
                    return -1;
                }
            }
        }
    }

    /* Second pass over statements/expressions for UNRESOLVED/INDIRECT calls and GLOBAL/FUNC references */
    for (EntityID eid = 1; eid <= (EntityID)entity_count; eid++) {
        const IREntity* e = ir_get_entity_const(ir, eid);
        if (e == NULL) continue;

        if (opts.calls_resolved &&
            e->type == IR_TYPE_CALL_EXPR &&
            e->definition_id == IR_INVALID_ID) {
            EntityID caller_id = find_top_level_symbol_owner(ir, e);
            const IREntity* caller = ir_get_entity_const(ir, caller_id);
            if (caller != NULL && caller->type == IR_TYPE_FUNCTION_DEF) {
                if (is_call_shadowed_by_local(ir, e, caller_id)) {
                    const char* tname = (e->name != NULL && e->name[0] != '\0') ? e->name : "<indirect>";
                    if (symbol_edge_list_add(
                            &sym_edges, caller_id, IR_INVALID_ID, tname, "INDIRECT_CALL", "UNRESOLVED", e->source_range, false) != 0) {
                        export_func_decl_index_destroy(&func_decl_idx);
                        free(sym_edges.items);
                        free(file_edges.items);
                        return -1;
                    }
                } else {
                    EntityID decl_target = find_matching_unresolved_decl_indexed(
                        ir, tus, &func_decl_idx, caller, e->name
                    );
                    const char* unres_certainty = (e->resolution_state == RES_AMBIGUOUS)
                        ? "AMBIGUOUS"
                        : "UNRESOLVED";
                    if (symbol_edge_list_add(
                            &sym_edges, caller_id, decl_target, e->name, "UNRESOLVED_CALL", unres_certainty, e->source_range, false) != 0) {
                        export_func_decl_index_destroy(&func_decl_idx);
                        free(sym_edges.items);
                        free(file_edges.items);
                        return -1;
                    }
                }
            }
        } else if (opts.symbols_reconciled &&
                   e->type == IR_TYPE_REFERENCE_EXPR &&
                   e->role != IR_ROLE_CALLEE &&
                   e->definition_id != IR_INVALID_ID) {
            const IREntity* target = ir_get_entity_const(ir, e->definition_id);
            EntityID owner_id = find_top_level_symbol_owner(ir, e);
            if (target != NULL && owner_id != IR_INVALID_ID && owner_id != target->id) {
                const char* rkind = NULL;
                if (target->type == IR_TYPE_GLOBAL_VARIABLE) {
                    rkind = "GLOBAL_REF";
                } else if (target->type == IR_TYPE_FUNCTION_DEF || target->type == IR_TYPE_FUNCTION_DECL) {
                    rkind = "FUNC_REF";
                }
                if (rkind != NULL) {
                    if (symbol_edge_list_add(
                            &sym_edges, owner_id, target->id, NULL, rkind, "CONFIRMED", e->source_range, true) != 0) {
                        export_func_decl_index_destroy(&func_decl_idx);
                        free(sym_edges.items);
                        free(file_edges.items);
                        return -1;
                    }
                }
            }
        }
    }
    export_func_decl_index_destroy(&func_decl_idx);

    /* Serialize symbol_edges[] and roll up cross-file edges into file_edges[] */
    fputs("],\"symbol_edges\":[", output);
    for (size_t i = 0; i < sym_edges.count; i++) {
        const ExportSymbolEdge* se = &sym_edges.items[i];
        if (i != 0) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"source_id\":%" PRIu64 ",\"target_id\":", se->id, se->source_id);
        if (se->target_id == IR_INVALID_ID) fputs("null", output);
        else fprintf(output, "%" PRIu64, se->target_id);
        fputs(",\"target_name\":", output);
        write_json_string(output, se->target_name);
        fprintf(output, ",\"kind\":\"%s\",\"certainty\":\"%s\",\"source_range\":", se->kind, se->certainty);
        write_source_range_val(output, se->source_range);
        fputc('}', output);

        if (se->target_id != IR_INVALID_ID) {
            const IREntity* src_ent = ir_get_entity_const(ir, se->source_id);
            const IREntity* dst_ent = ir_get_entity_const(ir, se->target_id);
            if (src_ent != NULL && dst_ent != NULL) {
                if (file_edge_list_bump(
                        &file_edges,
                        src_ent->source_range.file_id,
                        dst_ent->source_range.file_id,
                        se->kind) != 0) {
                    free(sym_edges.items);
                    free(file_edges.items);
                    return -1;
                }
            }
        }
    }
    free(sym_edges.items);

    /* Serialize file_edges[] */
    fputs("],\"file_edges\":[", output);
    for (size_t i = 0; i < file_edges.count; i++) {
        const ExportFileEdge* fe = &file_edges.items[i];
        if (i != 0) fputc(',', output);
        fprintf(
            output,
            "{\"id\":%u,\"source_file_id\":%u,\"target_file_id\":%u,\"kind\":\"%s\",\"weight\":%zu}",
            fe->id,
            fe->source_file_id,
            fe->target_file_id,
            fe->kind,
            fe->weight
        );
    }
    free(file_edges.items);

    fputs("]}\n", output);
    return ferror(output) ? -1 : 0;
}

/* ============================================================================
 * 2. Function Bundle Serializer (`functions/fn_<EntityID>.json`)
 * ============================================================================ */

static int cmp_entity_id_asc(const void* a, const void* b) {
    EntityID ea = *(const EntityID*)a;
    EntityID eb = *(const EntityID*)b;
    if (ea < eb) return -1;
    if (ea > eb) return 1;
    return 0;
}

static bool entity_id_list_push(EntityID** list, size_t* count, size_t* cap, EntityID id) {
    if (id == IR_INVALID_ID) {
        return true;
    }
    if (*count == *cap) {
        size_t next_cap = (*cap == 0) ? 32 : (*cap * 2);
        EntityID* next = (EntityID*)realloc(*list, next_cap * sizeof(EntityID));
        if (next == NULL) {
            return false;
        }
        *list = next;
        *cap = next_cap;
    }
    (*list)[(*count)++] = id;
    return true;
}

static bool is_graph_ref_bundle_symbol(const IR* ir, EntityID id) {
    const IREntity* e = ir_get_entity_const(ir, id);
    if (e == NULL || e->name == NULL || e->name[0] == '\0') {
        return false;
    }
    switch (e->type) {
        case IR_TYPE_FUNCTION_DEF:
        case IR_TYPE_FUNCTION_DECL:
        case IR_TYPE_GLOBAL_VARIABLE:
        case IR_TYPE_ENUM_MEMBER:
        case IR_TYPE_FIELD:
            return true;
        default:
            return false;
    }
}

/*
 * Collects the exact same sorted, deduplicated EntityIDs that a full
 * 1..ir_entity_count(ir) scan with is_function_bundle_symbol() would produce,
 * in O(function_subtree + graph_nodes) instead of O(N_entities * graph_nodes).
 */
static int collect_function_bundle_symbols(
    const IR* ir,
    EntityID function_id,
    const DFG* dfg,
    const PDG* pdg,
    EntityID** out_ids,
    size_t* out_count
) {
    *out_ids = NULL;
    *out_count = 0;

    EntityID* ids = NULL;
    size_t count = 0;
    size_t cap = 0;

    /* 1. The function itself */
    const IREntity* fn_e = ir_get_entity_const(ir, function_id);
    if (fn_e != NULL && fn_e->name != NULL && fn_e->name[0] != '\0' &&
        fn_e->type == IR_TYPE_FUNCTION_DEF) {
        if (!entity_id_list_push(&ids, &count, &cap, function_id)) {
            free(ids);
            return -1;
        }
    }

    /* 2. Local parameters and variables in function_id's LCRS subtree */
    EntityID* stack = NULL;
    size_t stack_len = 0;
    size_t stack_cap = 0;
    EntityID first_child = ir_get_first_child(ir, function_id);
    if (first_child != IR_INVALID_ID) {
        if (!entity_id_list_push(&stack, &stack_len, &stack_cap, first_child)) {
            free(ids);
            free(stack);
            return -1;
        }
        while (stack_len > 0) {
            EntityID cur = stack[--stack_len];
            EntityID next_sib = ir_get_next_sibling(ir, cur);
            if (next_sib != IR_INVALID_ID) {
                if (!entity_id_list_push(&stack, &stack_len, &stack_cap, next_sib)) {
                    free(ids);
                    free(stack);
                    return -1;
                }
            }
            const IREntity* e = ir_get_entity_const(ir, cur);
            if (e != NULL && e->name != NULL && e->name[0] != '\0' &&
                (e->type == IR_TYPE_PARAMETER || e->type == IR_TYPE_VARIABLE)) {
                if (!entity_id_list_push(&ids, &count, &cap, cur)) {
                    free(ids);
                    free(stack);
                    return -1;
                }
            }
            EntityID child = ir_get_first_child(ir, cur);
            if (child != IR_INVALID_ID) {
                if (!entity_id_list_push(&stack, &stack_len, &stack_cap, child)) {
                    free(ids);
                    free(stack);
                    return -1;
                }
            }
        }
    }
    free(stack);

    /* 3. Non-local symbols referenced by this function's DFG or PDG */
    if (dfg != NULL) {
        for (size_t i = 0; i < dfg->node_count; i++) {
            EntityID vid = dfg->nodes[i].variable_id;
            EntityID eid = dfg->nodes[i].ir_entity_id;
            if (vid != IR_INVALID_ID && is_graph_ref_bundle_symbol(ir, vid)) {
                if (!entity_id_list_push(&ids, &count, &cap, vid)) {
                    free(ids);
                    return -1;
                }
            }
            if (eid != IR_INVALID_ID && is_graph_ref_bundle_symbol(ir, eid)) {
                if (!entity_id_list_push(&ids, &count, &cap, eid)) {
                    free(ids);
                    return -1;
                }
            }
        }
        for (size_t i = 0; i < dfg->location_count; i++) {
            EntityID bid = dfg->locations[i].base_entity_id;
            if (bid != IR_INVALID_ID && is_graph_ref_bundle_symbol(ir, bid)) {
                if (!entity_id_list_push(&ids, &count, &cap, bid)) {
                    free(ids);
                    return -1;
                }
            }
        }
    }
    if (pdg != NULL) {
        for (size_t i = 0; i < pdg->node_count; i++) {
            EntityID vid = pdg->nodes[i].variable_id;
            EntityID eid = pdg->nodes[i].ir_entity_id;
            if (vid != IR_INVALID_ID && is_graph_ref_bundle_symbol(ir, vid)) {
                if (!entity_id_list_push(&ids, &count, &cap, vid)) {
                    free(ids);
                    return -1;
                }
            }
            if (eid != IR_INVALID_ID && is_graph_ref_bundle_symbol(ir, eid)) {
                if (!entity_id_list_push(&ids, &count, &cap, eid)) {
                    free(ids);
                    return -1;
                }
            }
        }
    }

    if (count > 1) {
        qsort(ids, count, sizeof(EntityID), cmp_entity_id_asc);
        size_t unique = 1;
        for (size_t i = 1; i < count; i++) {
            if (ids[i] != ids[unique - 1]) {
                ids[unique++] = ids[i];
            }
        }
        count = unique;
    }

    *out_ids = ids;
    *out_count = count;
    return 0;
}

static SourceRange compute_cfg_block_range(const IR* ir, const BasicBlock* block) {
    SourceRange merged = {0};
    for (size_t i = 0; i < block->statement_count; i++) {
        const IREntity* st = ir_get_entity_const(ir, block->statements[i]);
        if (st == NULL || st->source_range.file_id == IR_INVALID_FILE_ID || st->source_range.start_line == 0) {
            continue;
        }
        if (merged.file_id == IR_INVALID_FILE_ID) {
            merged = st->source_range;
        } else if (st->source_range.file_id == merged.file_id) {
            if (st->source_range.start_line < merged.start_line) {
                merged.start_line = st->source_range.start_line;
                merged.start_col = st->source_range.start_col;
            }
            if (st->source_range.end_line > merged.end_line) {
                merged.end_line = st->source_range.end_line;
                merged.end_col = st->source_range.end_col;
            }
        }
    }
    if (block->terminator_id != IR_INVALID_ID) {
        const IREntity* term = ir_get_entity_const(ir, block->terminator_id);
        if (term != NULL && term->source_range.file_id != IR_INVALID_FILE_ID && term->source_range.start_line > 0) {
            if (merged.file_id == IR_INVALID_FILE_ID) {
                merged = term->source_range;
            } else if (term->source_range.file_id == merged.file_id) {
                if (term->source_range.start_line < merged.start_line) {
                    merged.start_line = term->source_range.start_line;
                    merged.start_col = term->source_range.start_col;
                }
                /* For compound branch/loop terminators (if/while/for/switch), clamp end_line to the header line */
                uint32_t term_line = term->source_range.start_line;
                if (term->type == IR_TYPE_RETURN_STMT ||
                    term->type == IR_TYPE_GOTO_STMT ||
                    term->type == IR_TYPE_BREAK_STMT ||
                    term->type == IR_TYPE_CONTINUE_STMT) {
                    term_line = term->source_range.end_line;
                }
                if (term_line > merged.end_line) {
                    merged.end_line = term_line;
                }
            }
        }
    }
    return merged;
}

static void write_function_group_node(
    FILE* out,
    uint32_t group_id,
    const IR* ir,
    EntityID function_id
) {
    const IREntity* fn = ir_get_entity_const(ir, function_id);
    fprintf(out, "{\"id\":%u,\"parent_id\":null,\"type\":\"FUNCTION_DEF\",\"name\":", group_id);
    write_json_string(out, fn != NULL ? fn->name : NULL);
    fprintf(
        out,
        ",\"provenance\":\"%s\",\"status\":\"%s\",\"source_range\":",
        fn != NULL ? provenance_name(fn->provenance) : "UNKNOWN",
        fn != NULL ? ir_status_name(fn->status) : "UNKNOWN"
    );
    if (fn != NULL) write_source_range_val(out, fn->source_range);
    else fputs("null", out);
    fputc('}', out);
}

static void write_bundle_cfg(
    FILE* out,
    const IR* ir,
    SourceFileCache* cache,
    const CFG* cfg,
    const DFG* dfg
) {
    bool has_unresolved_edge = false;
    for (size_t i = 0; i < cfg->edge_count; i++) {
        if (cfg->edges[i].target == BB_INVALID_ID) {
            has_unresolved_edge = true;
            break;
        }
    }
    uint32_t unresolved_sink_id = (uint32_t)cfg->block_count + 1;
    uint32_t group_id = (uint32_t)cfg->block_count + (has_unresolved_edge ? 2U : 1U);

    fprintf(out, "{\"graph_kind\":\"CFG\",\"status\":\"%s\",\"entities\":[", cfg_status_name(cfg->status));
    write_function_group_node(out, group_id, ir, cfg->function_id);

    for (size_t i = 0; i < cfg->block_count; i++) {
        const BasicBlock* block = &cfg->blocks[i];
        SourceRange block_range = compute_cfg_block_range(ir, block);
        char block_title[64];
        if (block->kind == BB_KIND_ENTRY) {
            snprintf(block_title, sizeof(block_title), "ENTRY (BB#%u)", block->id);
        } else if (block->kind == BB_KIND_EXIT) {
            snprintf(block_title, sizeof(block_title), "EXIT (BB#%u)", block->id);
        } else {
            snprintf(block_title, sizeof(block_title), "BB#%u (%zu stmts)", block->id, block->statement_count);
        }

        fprintf(
            out,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"CFG_BLOCK\",\"name\":",
            block->id,
            group_id
        );
        write_json_string(out, block_title);
        fprintf(
            out,
            ",\"block_id\":%u,\"block_kind\":\"%s\",\"reachable\":%s,\"terminator_id\":%" PRIu64 ",\"statement_ids\":[",
            block->id,
            cfg_block_kind_name(block->kind),
            block->is_reachable ? "true" : "false",
            block->terminator_id
        );
        for (size_t j = 0; j < block->statement_count; j++) {
            if (j != 0) fputc(',', out);
            fprintf(out, "%" PRIu64, block->statements[j]);
        }
        fputs("],\"variable_ids\":[", out);
        bool first_var = true;
        if (dfg != NULL) {
            for (size_t j = 0; j < dfg->node_count; j++) {
                const DFGNode* node = &dfg->nodes[j];
                if (node->block_id != block->id || node->variable_id == IR_INVALID_ID) {
                    continue;
                }
                bool seen = false;
                for (size_t k = 0; k < j; k++) {
                    if (dfg->nodes[k].block_id == block->id &&
                        dfg->nodes[k].variable_id == node->variable_id) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    if (!first_var) fputc(',', out);
                    fprintf(out, "%" PRIu64, node->variable_id);
                    first_var = false;
                }
            }
        }
        fputs("],\"source_range\":", out);
        write_source_range_val(out, block_range);
        fputs(",\"source_text\":", out);
        write_source_text_for_range(out, ir, cache, block_range);
        fputc('}', out);
    }

    if (has_unresolved_edge) {
        fprintf(
            out,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"CFG_UNRESOLVED\","
            "\"name\":\"UNRESOLVED TARGET\",\"block_id\":0,\"block_kind\":\"UNKNOWN\","
            "\"reachable\":false,\"statement_ids\":[],\"variable_ids\":[],"
            "\"source_range\":null,\"source_text\":null}",
            unresolved_sink_id,
            group_id
        );
    }

    fputs("],\"edges\":[", out);
    for (size_t i = 0; i < cfg->edge_count; i++) {
        const CFGEdge* edge = &cfg->edges[i];
        uint32_t target_id = edge->target != BB_INVALID_ID ? edge->target : unresolved_sink_id;
        if (i != 0) fputc(',', out);
        fprintf(
            out,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,"
            "\"kind\":\"CONTROL_FLOW\",\"edge_type\":\"%s\","
            "\"certainty\":\"%s\",\"trigger_id\":%" PRIu64 ",\"is_back_edge\":%s}",
            edge->id,
            edge->source,
            target_id,
            cfg_edge_type_name(edge->type),
            cfg_certainty_name(edge->certainty),
            edge->trigger_id,
            edge->is_back_edge ? "true" : "false"
        );
    }
    fputs("]}", out);
}

static void write_bundle_dfg(
    FILE* out,
    const IR* ir,
    SourceFileCache* cache,
    const DFG* dfg
) {
    uint32_t group_id = (uint32_t)dfg->node_count + 1;
    fprintf(out, "{\"graph_kind\":\"DFG\",\"status\":\"%s\",\"entities\":[", dfg_status_name(dfg->status));
    write_function_group_node(out, group_id, ir, dfg->function_id);

    for (size_t i = 0; i < dfg->node_count; i++) {
        const DFGNode* node = &dfg->nodes[i];
        const IREntity* variable = ir_get_entity_const(ir, node->variable_id);
        const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
        char name[512];
        if (variable != NULL && variable->name != NULL && variable->name[0] != '\0') {
            snprintf(name, sizeof(name), "%s %s", operation_name(node->op), variable->name);
        } else if (origin != NULL && origin->name != NULL && origin->name[0] != '\0') {
            snprintf(name, sizeof(name), "%s %s", operation_name(node->op), origin->name);
        } else {
            snprintf(name, sizeof(name), "%s", operation_name(node->op));
        }
        char type_buf[256] = {0};
        if (node->type_id != TYPE_INVALID_ID) {
            ir_format_type(ir, node->type_id, type_buf, sizeof(type_buf));
        }

        fprintf(out, ",{\"id\":%u,\"parent_id\":%u,\"type\":\"DFG_OPERATION\",\"name\":", node->id, group_id);
        write_json_string(out, name);
        fprintf(
            out,
            ",\"operation\":\"%s\",\"dfg_node_id\":%u,\"ir_entity_id\":%" PRIu64 ","
            "\"variable_id\":%" PRIu64 ",\"memory_location_id\":%u,\"block_id\":%u,\"type_id\":%u,\"type_repr\":",
            operation_name(node->op),
            node->id,
            node->ir_entity_id,
            node->variable_id,
            node->mem_loc_id,
            node->block_id,
            node->type_id
        );
        write_json_string(out, type_buf[0] != '\0' ? type_buf : NULL);
        fputs(",\"source_range\":", out);
        if (origin != NULL) write_source_range_val(out, origin->source_range);
        else fputs("null", out);
        fputs(",\"source_text\":", out);
        if (origin != NULL) write_source_text_for_range(out, ir, cache, origin->source_range);
        else fputs("null", out);
        fputc('}', out);
    }

    fputs("],\"edges\":[", out);
    for (size_t i = 0; i < dfg->arc_count; i++) {
        const DFGArc* arc = &dfg->arcs[i];
        if (i != 0) fputc(',', out);
        fprintf(
            out,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,\"kind\":\"%s\","
            "\"certainty\":\"%s\",\"alias_kind\":\"%s\",\"variable_id\":%" PRIu64 ","
            "\"memory_location_id\":%u,\"has_operand_index\":%s,\"operand_index\":%u,"
            "\"is_callee_target\":%s,\"cfg_pred_block_id\":%u,\"cfg_pred_edge_id\":%u}",
            arc->id,
            arc->source,
            arc->target,
            arc->kind == DFG_EDGE_MEMORY_DEP ? "MEMORY_DEPENDENCY" : "DATA_DEPENDENCY",
            dfg_certainty_name(arc->certainty),
            dfg_alias_name(arc->alias_kind),
            arc->variable_id,
            arc->mem_loc_id,
            arc->has_operand_index ? "true" : "false",
            arc->operand_index,
            arc->is_callee_target ? "true" : "false",
            arc->cfg_pred_block_id,
            arc->cfg_pred_edge_id
        );
    }
    fputs("]}", out);
}

static void write_pdg_node_label(FILE* out, const IR* ir, const PDGNode* node) {
    const IREntity* variable = ir_get_entity_const(ir, node->variable_id);
    const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
    char name[512];
    switch (node->kind) {
        case PDG_NODE_OPERATION:
            if (variable != NULL && variable->name != NULL && variable->name[0] != '\0') {
                snprintf(name, sizeof(name), "%s %s", operation_name(node->operation), variable->name);
            } else if (origin != NULL && origin->name != NULL && origin->name[0] != '\0') {
                snprintf(name, sizeof(name), "%s %s", operation_name(node->operation), origin->name);
            } else {
                snprintf(name, sizeof(name), "%s", operation_name(node->operation));
            }
            break;
        case PDG_NODE_ENTRY:
            snprintf(name, sizeof(name), "Function entry");
            break;
        case PDG_NODE_CONTROL_PREDICATE:
            snprintf(name, sizeof(name), "Control predicate");
            break;
        case PDG_NODE_CONTROL_JUMP:
            snprintf(name, sizeof(name), "Control jump");
            break;
        default:
            snprintf(name, sizeof(name), "Unknown node");
            break;
    }
    write_json_string(out, name);
}

static void write_bundle_pdg(
    FILE* out,
    const IR* ir,
    SourceFileCache* cache,
    const PDG* pdg
) {
    uint32_t group_id = (uint32_t)pdg->node_count + 1;
    fprintf(out, "{\"graph_kind\":\"PDG\",\"status\":\"%s\",\"entities\":[", pdg_status_name(pdg->status));
    write_function_group_node(out, group_id, ir, pdg->function_id);

    for (size_t i = 0; i < pdg->node_count; i++) {
        const PDGNode* node = &pdg->nodes[i];
        const IREntity* origin = ir_get_entity_const(ir, node->ir_entity_id);
        char type_buf[256] = {0};
        if (node->type_id != TYPE_INVALID_ID) {
            ir_format_type(ir, node->type_id, type_buf, sizeof(type_buf));
        }

        fprintf(
            out,
            ",{\"id\":%u,\"parent_id\":%u,\"type\":\"PDG_%s\",\"name\":",
            node->id,
            group_id,
            pdg_node_kind_name(node->kind)
        );
        write_pdg_node_label(out, ir, node);
        fprintf(
            out,
            ",\"pdg_kind\":\"%s\",\"operation\":\"%s\",\"dfg_node_id\":%u,"
            "\"ir_entity_id\":%" PRIu64 ",\"variable_id\":%" PRIu64 ","
            "\"memory_location_id\":%u,\"block_id\":%u,\"type_id\":%u,\"type_repr\":",
            pdg_node_kind_name(node->kind),
            operation_name(node->operation),
            node->dfg_node_id,
            node->ir_entity_id,
            node->variable_id,
            node->mem_loc_id,
            node->block_id,
            node->type_id
        );
        write_json_string(out, type_buf[0] != '\0' ? type_buf : NULL);
        fputs(",\"source_range\":", out);
        if (origin != NULL) write_source_range_val(out, origin->source_range);
        else fputs("null", out);
        fputs(",\"source_text\":", out);
        if (origin != NULL) write_source_text_for_range(out, ir, cache, origin->source_range);
        else fputs("null", out);
        fputc('}', out);
    }

    fputs("],\"edges\":[", out);
    for (size_t i = 0; i < pdg->edge_count; i++) {
        const PDGEdge* edge = &pdg->edges[i];
        const char* cert = edge->kind == PDG_EDGE_CONTROL_DEP
            ? cfg_certainty_name(edge->control_certainty)
            : dfg_certainty_name(edge->data_certainty);
        if (i != 0) fputc(',', out);
        fprintf(
            out,
            "{\"id\":%u,\"source_id\":%u,\"target_id\":%u,\"kind\":\"%s\","
            "\"certainty\":\"%s\",\"alias_kind\":\"%s\",\"dfg_arc_id\":%u,"
            "\"control_cfg_edge_id\":%u,\"control_edge_type\":\"%s\","
            "\"control_trigger_id\":%" PRIu64 ",\"is_entry_control\":%s}",
            edge->id,
            edge->source,
            edge->target,
            pdg_edge_kind_name(edge->kind),
            cert,
            dfg_alias_name(edge->alias_kind),
            edge->dfg_arc_id,
            edge->control_cfg_edge_id,
            edge->kind == PDG_EDGE_CONTROL_DEP ? cfg_edge_type_name(edge->control_edge_type) : "NONE",
            edge->control_trigger_id,
            edge->is_entry_control ? "true" : "false"
        );
    }
    fputs("]}", out);
}

static int analysis_write_function_bundle_json_cached(
    FILE* output,
    const IR* ir,
    SourceFileCache* cache,
    EntityID function_id,
    const CFG* cfg,
    const DFG* dfg,
    const PDG* pdg
) {
    if (output == NULL || ir == NULL || function_id == IR_INVALID_ID) {
        return -1;
    }
    if (cfg == NULL && dfg == NULL && pdg == NULL) {
        return -1;
    }
    if ((cfg != NULL && cfg->function_id != function_id) ||
        (dfg != NULL && dfg->function_id != function_id) ||
        (pdg != NULL && pdg->function_id != function_id)) {
        return -1;
    }
    const IREntity* fn = ir_get_entity_const(ir, function_id);
    if (fn == NULL || fn->type != IR_TYPE_FUNCTION_DEF) {
        return -1;
    }

    char fn_type_buf[256] = {0};
    if (fn->type_id != TYPE_INVALID_ID) {
        ir_format_type(ir, fn->type_id, fn_type_buf, sizeof(fn_type_buf));
    }

    fputs("{\"version\":\"0.2\",\"graph_kind\":\"BUNDLE\",\"files\":[", output);
    for (FileID fid = 1; fid <= (FileID)ir_file_count(ir); fid++) {
        if (fid != 1) fputc(',', output);
        fprintf(output, "{\"id\":%u,\"path\":", fid);
        write_json_string(output, ir_get_file_path(ir, fid));
        fputc('}', output);
    }

    fprintf(
        output,
        "],\"function\":{\"id\":%" PRIu64 ",\"file_id\":%u,\"name\":",
        fn->id,
        fn->source_range.file_id
    );
    write_json_string(output, fn->name);
    fputs(",\"type_repr\":", output);
    write_json_string(output, fn_type_buf[0] != '\0' ? fn_type_buf : NULL);
    fprintf(
        output,
        ",\"linkage\":\"%s\",\"cfg_status\":\"%s\",\"dfg_status\":\"%s\",\"pdg_status\":\"%s\",\"source_range\":",
        linkage_name(fn->linkage),
        cfg != NULL ? cfg_status_name(cfg->status) : "UNANALYZED",
        dfg != NULL ? dfg_status_name(dfg->status) : "UNANALYZED",
        pdg != NULL ? pdg_status_name(pdg->status) : "UNANALYZED"
    );
    write_source_range_val(output, fn->source_range);

    /* Scoped symbols[] for this function */
    fputs("},\"symbols\":[", output);
    EntityID* sym_ids = NULL;
    size_t sym_count = 0;
    if (collect_function_bundle_symbols(ir, function_id, dfg, pdg, &sym_ids, &sym_count) != 0) {
        return -1;
    }
    for (size_t si = 0; si < sym_count; si++) {
        const IREntity* e = ir_get_entity_const(ir, sym_ids[si]);
        if (e == NULL) {
            continue;
        }
        if (si != 0) fputc(',', output);

        char tbuf[256] = {0};
        if (e->type_id != TYPE_INVALID_ID) {
            ir_format_type(ir, e->type_id, tbuf, sizeof(tbuf));
        }
        fprintf(output, "{\"id\":%" PRIu64 ",\"parent_id\":%" PRIu64 ",\"name\":", e->id, e->parent_id);
        write_json_string(output, e->name);
        fprintf(
            output,
            ",\"type\":\"%s\",\"linkage\":\"%s\",\"storage_class\":\"%s\",\"type_id\":%u,\"type_repr\":",
            ir_type_name(e->type),
            linkage_name(e->linkage),
            storage_class_name(e->storage_class),
            e->type_id
        );
        write_json_string(output, tbuf[0] != '\0' ? tbuf : NULL);
        fprintf(output, ",\"definition_id\":%" PRIu64 ",\"source_range\":", e->definition_id);
        write_source_range_val(output, e->source_range);
        fputc('}', output);
    }
    free(sym_ids);

    /* Abstract memory_locations[] from DFG */
    fputs("],\"memory_locations\":[", output);
    if (dfg != NULL) {
        for (size_t i = 0; i < dfg->location_count; i++) {
            const MemoryLocation* loc = &dfg->locations[i];
            const IREntity* base = ir_get_entity_const(ir, loc->base_entity_id);
            char label[256];
            if (loc->kind == MEM_LOC_FIELD && loc->field_name != NULL) {
                snprintf(
                    label,
                    sizeof(label),
                    "%s.%s",
                    (base != NULL && base->name != NULL) ? base->name : "<base>",
                    loc->field_name
                );
            } else if (loc->kind == MEM_LOC_ELEMENT) {
                if (loc->has_const_index) {
                    snprintf(
                        label,
                        sizeof(label),
                        "%s[%" PRId64 "]",
                        (base != NULL && base->name != NULL) ? base->name : "<array>",
                        loc->const_index
                    );
                } else {
                    snprintf(
                        label,
                        sizeof(label),
                        "%s[*]",
                        (base != NULL && base->name != NULL) ? base->name : "<array>"
                    );
                }
            } else if (base != NULL && base->name != NULL) {
                snprintf(label, sizeof(label), "%s (%s)", base->name, mem_loc_kind_name(loc->kind));
            } else {
                snprintf(label, sizeof(label), "%s#%u", mem_loc_kind_name(loc->kind), loc->id);
            }

            if (i != 0) fputc(',', output);
            fprintf(
                output,
                "{\"id\":%u,\"kind\":\"%s\",\"base_entity_id\":%" PRIu64 ",\"parent_loc_id\":%u,\"label\":",
                loc->id,
                mem_loc_kind_name(loc->kind),
                loc->base_entity_id,
                loc->parent_loc_id
            );
            write_json_string(output, label);
            fputc('}', output);
        }
    }

    /* Constructed graphs (only non-NULL entries emitted) */
    fputs("],\"graphs\":{", output);
    bool first_graph = true;
    if (cfg != NULL) {
        fputs("\"CFG\":", output);
        write_bundle_cfg(output, ir, cache, cfg, dfg);
        first_graph = false;
    }
    if (dfg != NULL) {
        if (!first_graph) fputc(',', output);
        fputs("\"DFG\":", output);
        write_bundle_dfg(output, ir, cache, dfg);
        first_graph = false;
    }
    if (pdg != NULL) {
        if (!first_graph) fputc(',', output);
        fputs("\"PDG\":", output);
        write_bundle_pdg(output, ir, cache, pdg);
        first_graph = false;
    }
    fputs("}}\n", output);
    return ferror(output) ? -1 : 0;
}

int analysis_write_function_bundle_json(
    FILE* output,
    const IR* ir,
    EntityID function_id,
    const CFG* cfg,
    const DFG* dfg,
    const PDG* pdg
) {
    return analysis_write_function_bundle_json_cached(output, ir, NULL, function_id, cfg, dfg, pdg);
}

/* ============================================================================
 * 3. Two-Tier Directory Exporter (`project.analysis.json` + `functions/fn_<id>.json`)
 * ============================================================================ */

static int ensure_directory_exists(const char* path) {
    if (path == NULL || path[0] == '\0') {
        return -1;
    }
    struct stat st;
    if (stat(path, &st) == 0) {
        return S_ISDIR(st.st_mode) ? 0 : -1;
    }
    if (mkdir(path, 0755) == 0 || errno == EEXIST) {
        return 0;
    }
    return -1;
}

int analysis_export_directory(
    const char* output_dir,
    const IR* ir,
    const TUTable* tus,
    const CFGTable* cfgs,
    const DFGTable* dfgs,
    const PDG* const* pdgs,
    size_t pdg_count,
    const AnalysisExportOptions* options
) {
    if (output_dir == NULL || output_dir[0] == '\0' || ir == NULL) {
        return -1;
    }
    if (pdg_count > 0 && pdgs == NULL) {
        return -1;
    }

    if (ensure_directory_exists(output_dir) != 0) {
        return -1;
    }

    char fn_dir[EXPORT_PATH_MAX];
    int dlen = snprintf(fn_dir, sizeof(fn_dir), "%s/functions", output_dir);
    if (dlen < 0 || (size_t)dlen >= sizeof(fn_dir)) {
        return -1;
    }
    if (ensure_directory_exists(fn_dir) != 0) {
        return -1;
    }

    char index_path[EXPORT_PATH_MAX];
    int ilen = snprintf(index_path, sizeof(index_path), "%s/project.analysis.json", output_dir);
    if (ilen < 0 || (size_t)ilen >= sizeof(index_path)) {
        return -1;
    }

    char* io_buf = (char*)malloc(EXPORT_IO_BUF_SIZE);

    FILE* index_fp = fopen(index_path, "w");
    if (index_fp == NULL) {
        free(io_buf);
        return -1;
    }
    if (io_buf != NULL) {
        (void)setvbuf(index_fp, io_buf, _IOFBF, EXPORT_IO_BUF_SIZE);
    }
    int idx_rc = analysis_write_project_index_json(
        index_fp, ir, tus, cfgs, dfgs, pdgs, pdg_count, options
    );
    if (fclose(index_fp) != 0 || idx_rc != 0) {
        free(io_buf);
        return -1;
    }

    SourceFileCache src_cache = {0};
    SourceFileCache* cache_ptr = source_file_cache_init(&src_cache, ir_file_count(ir)) == 0
        ? &src_cache
        : NULL;

    size_t entity_count = ir_entity_count(ir);
    for (EntityID eid = 1; eid <= (EntityID)entity_count; eid++) {
        const IREntity* e = ir_get_entity_const(ir, eid);
        if (e == NULL || e->type != IR_TYPE_FUNCTION_DEF) {
            continue;
        }
        const CFG* cfg = cfgs != NULL ? cfg_table_get_for_function(cfgs, eid) : NULL;
        const DFG* dfg = dfgs != NULL ? dfg_table_get_for_function(dfgs, eid) : NULL;
        const PDG* pdg = find_pdg_for_function(pdgs, pdg_count, eid);
        if (cfg == NULL && dfg == NULL && pdg == NULL) {
            continue;
        }

        char bundle_path[EXPORT_PATH_MAX];
        int blen = snprintf(
            bundle_path,
            sizeof(bundle_path),
            "%s/fn_%" PRIu64 ".json",
            fn_dir,
            eid
        );
        if (blen < 0 || (size_t)blen >= sizeof(bundle_path)) {
            source_file_cache_destroy(&src_cache);
            free(io_buf);
            return -1;
        }
        FILE* bfp = fopen(bundle_path, "w");
        if (bfp == NULL) {
            source_file_cache_destroy(&src_cache);
            free(io_buf);
            return -1;
        }
        if (io_buf != NULL) {
            (void)setvbuf(bfp, io_buf, _IOFBF, EXPORT_IO_BUF_SIZE);
        }
        int brc = analysis_write_function_bundle_json_cached(bfp, ir, cache_ptr, eid, cfg, dfg, pdg);
        if (fclose(bfp) != 0 || brc != 0) {
            source_file_cache_destroy(&src_cache);
            free(io_buf);
            return -1;
        }
    }

    source_file_cache_destroy(&src_cache);
    free(io_buf);
    return 0;
}
