#include "frontend.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tree_sitter/api.h>

/* Forward declaration for the C language grammar */
const TSLanguage *tree_sitter_c(void);

/*
 * ============================================================================
 * Per-File Function-Like Macro Table (#define FOO(...) / #undef FOO)
 * ============================================================================
 * Filters Tree-sitter macro invocations out of IR_TYPE_CALL_EXPR while still
 * traversing their argument expressions for real function calls and references.
 */
typedef struct {
    char** names;
    size_t count;
    size_t capacity;
} TSMacroTable;

static _Thread_local TSMacroTable* g_active_ts_macros = NULL;

static void ts_macro_table_destroy(TSMacroTable* tbl) {
    if (tbl == NULL) return;
    for (size_t i = 0; i < tbl->count; i++) {
        free(tbl->names[i]);
    }
    free(tbl->names);
    tbl->names = NULL;
    tbl->count = 0;
    tbl->capacity = 0;
}

static bool ts_macro_table_contains(const TSMacroTable* tbl, const char* name) {
    if (tbl == NULL || name == NULL || name[0] == '\0') return false;
    for (size_t i = 0; i < tbl->count; i++) {
        if (tbl->names[i] != NULL && strcmp(tbl->names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static void ts_macro_table_add(TSMacroTable* tbl, const char* name) {
    if (tbl == NULL || name == NULL || name[0] == '\0') return;
    if (ts_macro_table_contains(tbl, name)) return;
    if (tbl->count == tbl->capacity) {
        size_t new_cap = tbl->capacity == 0 ? 32 : tbl->capacity * 2;
        char** grown = (char**)realloc(tbl->names, new_cap * sizeof(char*));
        if (grown == NULL) return;
        tbl->names = grown;
        tbl->capacity = new_cap;
    }
    char* copy = strdup(name);
    if (copy != NULL) {
        tbl->names[tbl->count++] = copy;
    }
}

static void ts_macro_table_remove(TSMacroTable* tbl, const char* name) {
    if (tbl == NULL || name == NULL || name[0] == '\0') return;
    for (size_t i = 0; i < tbl->count; i++) {
        if (tbl->names[i] != NULL && strcmp(tbl->names[i], name) == 0) {
            free(tbl->names[i]);
            tbl->names[i] = tbl->names[tbl->count - 1];
            tbl->count--;
            return;
        }
    }
}

/*
 * ============================================================================
 * Internal Helpers: Source Location & Substring Extraction
 * ============================================================================
 */

static SourceRange ts_node_to_range(TSNode node, FileID file_id) {
    TSPoint start_pt = ts_node_start_point(node);
    TSPoint end_pt = ts_node_end_point(node);

    SourceRange range = {
        .file_id = file_id,
        .start_byte = (uint64_t)ts_node_start_byte(node),
        .end_byte = (uint64_t)ts_node_end_byte(node),
        /* Tree-sitter rows and columns are 0-indexed; convert to 1-based */
        .start_line = (uint32_t)(start_pt.row + 1),
        .start_col = (uint32_t)(start_pt.column + 1),
        .end_line = (uint32_t)(end_pt.row + 1),
        .end_col = (uint32_t)(end_pt.column + 1)
    };

    return range;
}

static bool line_matches_ifdef(
    const char* line,
    size_t length,
    const char* macro
) {
    size_t i = 0;
    while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i == length || line[i++] != '#') return false;
    while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
    if (length - i < 5 || memcmp(line + i, "ifdef", 5) != 0) return false;
    i += 5;
    if (i < length && line[i] != ' ' && line[i] != '\t') return false;
    while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t macro_length = strlen(macro);
    if (length - i < macro_length || memcmp(line + i, macro, macro_length) != 0) {
        return false;
    }
    i += macro_length;
    while (i < length && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) i++;
    return i == length || line[i] == '\n';
}

static bool line_starts_directive(
    const char* line,
    size_t length,
    const char* keyword
) {
    size_t i = 0;
    while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i == length || line[i++] != '#') return false;
    while (i < length && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t keyword_length = strlen(keyword);
    return length - i >= keyword_length &&
        memcmp(line + i, keyword, keyword_length) == 0 &&
        (i + keyword_length == length ||
            line[i + keyword_length] == ' ' ||
            line[i + keyword_length] == '\t' ||
            line[i + keyword_length] == '\r' ||
            line[i + keyword_length] == '\n');
}

static void blank_line(char* line, size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (line[i] != '\n' && line[i] != '\r') line[i] = ' ';
    }
}

static char* ts_prepare_c_source(const char* source_code, size_t length) {
    typedef struct {
        bool parent_suppressed;
        bool known_disabled;
    } ConditionalFrame;
    ConditionalFrame frames[128];
    size_t frame_count = 0;
    bool suppressed = false;

    char* prepared = (char*)malloc(length + 1);
    if (prepared == NULL) return NULL;
    memcpy(prepared, source_code, length);
    prepared[length] = '\0';

    size_t position = 0;
    while (position < length) {
        size_t line_end = position;
        while (line_end < length && prepared[line_end] != '\n') line_end++;
        if (line_end < length) line_end++;
        size_t line_length = line_end - position;
        char* line = prepared + position;

        if (line_starts_directive(line, line_length, "if") ||
            line_starts_directive(line, line_length, "ifdef") ||
            line_starts_directive(line, line_length, "ifndef")) {
            if (frame_count == sizeof(frames) / sizeof(frames[0])) {
                free(prepared);
                return NULL;
            }
            bool known_disabled =
                line_matches_ifdef(line, line_length, "__cplusplus") ||
                line_matches_ifdef(line, line_length, "VM_CUSTOM_EXTENSION_CASES");
            frames[frame_count++] = (ConditionalFrame){
                .parent_suppressed = suppressed,
                .known_disabled = known_disabled
            };
            suppressed = suppressed || known_disabled;
            if (suppressed) blank_line(line, line_length);
        } else if (line_starts_directive(line, line_length, "else") ||
                   line_starts_directive(line, line_length, "elif")) {
            if (frame_count != 0) {
                ConditionalFrame* frame = &frames[frame_count - 1];
                if (frame->parent_suppressed) {
                    suppressed = true;
                    blank_line(line, line_length);
                } else if (frame->known_disabled) {
                    suppressed = false;
                    blank_line(line, line_length);
                }
            }
        } else if (line_starts_directive(line, line_length, "endif")) {
            if (frame_count != 0) {
                ConditionalFrame frame = frames[--frame_count];
                if (suppressed || frame.parent_suppressed || frame.known_disabled) {
                    blank_line(line, line_length);
                }
                suppressed = frame.parent_suppressed;
            }
        } else if (suppressed) {
            blank_line(line, line_length);
        }
        position = line_end;
    }
    return prepared;
}

/* Extract a null-terminated string slice from source buffer */
static char* ts_node_get_text(TSNode node, const char* source_code) {
    if (ts_node_is_null(node)) {
        return NULL;
    }

    uint32_t start = ts_node_start_byte(node);
    uint32_t end = ts_node_end_byte(node);
    if (end < start) {
        return NULL;
    }

    size_t len = end - start;
    char* str = (char*)malloc(len + 1);
    if (str == NULL) {
        return NULL;
    }

    memcpy(str, source_code + start, len);
    str[len] = '\0';
    return str;
}

/* Find first child matching a given node type */
static TSNode ts_find_child_by_type(TSNode parent, const char* type_name) {
    uint32_t count = ts_node_child_count(parent);
    for (uint32_t i = 0; i < count; i++) {
        TSNode child = ts_node_child(parent, i);
        if (strcmp(ts_node_type(child), type_name) == 0) {
            return child;
        }
    }
    TSNode null_node = {0};
    return null_node;
}

/* Recursively locate a function_declarator through pointer/parenthesized declarators */
static TSNode ts_find_function_declarator(TSNode node) {
    if (ts_node_is_null(node)) {
        return node;
    }

    const char* type = ts_node_type(node);
    if (strcmp(type, "function_declarator") == 0) {
        return node;
    }

    uint32_t count = ts_node_child_count(node);
    for (uint32_t i = 0; i < count; i++) {
        TSNode child = ts_node_child(node, i);
        TSNode found = ts_find_function_declarator(child);
        if (!ts_node_is_null(found)) {
            return found;
        }
    }

    TSNode null_node = {0};
    return null_node;
}

/* Recursively extract the core leaf identifier from any declarator chain */
static TSNode ts_resolve_declarator_identifier(TSNode declarator) {
    if (ts_node_is_null(declarator)) {
        return declarator;
    }

    const char* type = ts_node_type(declarator);
    if (strcmp(type, "identifier") == 0 ||
        strcmp(type, "type_identifier") == 0 ||
        strcmp(type, "field_identifier") == 0 ||
        strcmp(type, "primitive_type") == 0) {
        return declarator;
    }

    /* Recurse into declarator children */
    uint32_t count = ts_node_child_count(declarator);
    for (uint32_t i = 0; i < count; i++) {
        TSNode child = ts_node_child(declarator, i);
        const char* child_type = ts_node_type(child);

        /* Avoid stepping into parameter lists or initializer expressions */
        if (strcmp(child_type, "parameter_list") == 0 ||
            strcmp(child_type, "compound_statement") == 0) {
            continue;
        }

        TSNode resolved = ts_resolve_declarator_identifier(child);
        if (!ts_node_is_null(resolved)) {
            return resolved;
        }
    }

    TSNode null_node = {0};
    return null_node;
}

static EntityID ts_find_type_entity(
    const IR* ir,
    FileID file_id,
    const char* name,
    IRType wanted_type
) {
    if (name == NULL || name[0] == '\0') {
        return IR_INVALID_ID;
    }

    RepoID src_repo = ir_get_file_repo_id(ir, file_id);
    EntityID unique_match = IR_INVALID_ID;
    size_t matches = 0;
    size_t entity_count = ir_entity_count(ir);
    for (EntityID id = 1; id <= entity_count; id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity == NULL || entity->type != wanted_type ||
            entity->name == NULL || strcmp(entity->name, name) != 0) {
            continue;
        }
        if (entity->source_range.file_id == file_id) {
            return id;
        }
        RepoID cand_repo = ir_get_file_repo_id(ir, entity->source_range.file_id);
        if (src_repo != IR_INVALID_REPO_ID && cand_repo != IR_INVALID_REPO_ID &&
            src_repo != cand_repo) {
            continue;
        }
        unique_match = id;
        matches++;
    }
    return matches == 1 ? unique_match : IR_INVALID_ID;
}

static EntityID ts_find_type_entity_at(
    const IR* ir,
    FileID file_id,
    uint64_t start_byte,
    IRType wanted_type
) {
    size_t entity_count = ir_entity_count(ir);
    for (EntityID id = 1; id <= entity_count; id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity != NULL && entity->type == wanted_type &&
            entity->source_range.file_id == file_id &&
            entity->source_range.start_byte == start_byte) {
            return id;
        }
    }
    return IR_INVALID_ID;
}

static bool ts_builtin_kind_from_text(const char* text, BuiltinKind* builtin) {
    char normalized[96];
    size_t length = 0;
    for (const unsigned char* p = (const unsigned char*)text; *p != '\0'; p++) {
        if (!isspace(*p)) {
            if (length + 1 >= sizeof(normalized)) {
                return false;
            }
            normalized[length++] = (char)*p;
        }
    }
    normalized[length] = '\0';

    if (strcmp(normalized, "void") == 0) *builtin = BUILTIN_VOID;
    else if (strcmp(normalized, "char") == 0) *builtin = BUILTIN_CHAR;
    else if (strcmp(normalized, "signedchar") == 0) *builtin = BUILTIN_SIGNED_CHAR;
    else if (strcmp(normalized, "unsignedchar") == 0) *builtin = BUILTIN_UNSIGNED_CHAR;
    else if (strcmp(normalized, "short") == 0 || strcmp(normalized, "shortint") == 0 ||
             strcmp(normalized, "signedshort") == 0 || strcmp(normalized, "signedshortint") == 0) {
        *builtin = BUILTIN_SHORT;
    } else if (strcmp(normalized, "unsignedshort") == 0 ||
               strcmp(normalized, "unsignedshortint") == 0) {
        *builtin = BUILTIN_UNSIGNED_SHORT;
    } else if (strcmp(normalized, "int") == 0 || strcmp(normalized, "signed") == 0 ||
               strcmp(normalized, "signedint") == 0) {
        *builtin = BUILTIN_INT;
    } else if (strcmp(normalized, "unsigned") == 0 || strcmp(normalized, "unsignedint") == 0) {
        *builtin = BUILTIN_UNSIGNED_INT;
    } else if (strcmp(normalized, "long") == 0 || strcmp(normalized, "longint") == 0 ||
               strcmp(normalized, "signedlong") == 0 || strcmp(normalized, "signedlongint") == 0) {
        *builtin = BUILTIN_LONG;
    } else if (strcmp(normalized, "unsignedlong") == 0 ||
               strcmp(normalized, "unsignedlongint") == 0) {
        *builtin = BUILTIN_UNSIGNED_LONG;
    } else if (strcmp(normalized, "longlong") == 0 || strcmp(normalized, "longlongint") == 0 ||
               strcmp(normalized, "signedlonglong") == 0 ||
               strcmp(normalized, "signedlonglongint") == 0) {
        *builtin = BUILTIN_LONG_LONG;
    } else if (strcmp(normalized, "unsignedlonglong") == 0 ||
               strcmp(normalized, "unsignedlonglongint") == 0) {
        *builtin = BUILTIN_UNSIGNED_LONG_LONG;
    } else if (strcmp(normalized, "float") == 0) *builtin = BUILTIN_FLOAT;
    else if (strcmp(normalized, "double") == 0) *builtin = BUILTIN_DOUBLE;
    else if (strcmp(normalized, "longdouble") == 0) *builtin = BUILTIN_LONG_DOUBLE;
    else if (strcmp(normalized, "_Bool") == 0 || strcmp(normalized, "bool") == 0) {
        *builtin = BUILTIN_BOOL;
    } else {
        return false;
    }
    return true;
}

static TypeID ts_base_type_id(IR* ir, FileID file_id, TSNode declaration, const char* source_code) {
    TypeTable* types = ir_get_type_table(ir);
    TSNode type_node = ts_node_child_by_field_name(declaration, "type", 4);
    if (ts_node_is_null(type_node)) {
        return TYPE_INVALID_ID;
    }

    char* type_text = ts_node_get_text(type_node, source_code);
    if (type_text == NULL) {
        return TYPE_INVALID_ID;
    }

    TypeID result = TYPE_INVALID_ID;
    BuiltinKind builtin;
    if (ts_builtin_kind_from_text(type_text, &builtin)) {
        result = type_table_intern_builtin(types, builtin);
    } else {
        TSNode named_node = type_node;
        if (strcmp(ts_node_type(type_node), "struct_specifier") == 0 ||
            strcmp(ts_node_type(type_node), "union_specifier") == 0 ||
            strcmp(ts_node_type(type_node), "enum_specifier") == 0) {
            named_node = ts_node_child_by_field_name(type_node, "name", 4);
            if (ts_node_is_null(named_node)) {
                named_node = ts_find_child_by_type(type_node, "type_identifier");
            }
        }

        IRType named_kind = IR_TYPE_TYPEDEF;
        if (strcmp(ts_node_type(type_node), "struct_specifier") == 0) {
            named_kind = IR_TYPE_STRUCT_DEF;
        } else if (strcmp(ts_node_type(type_node), "union_specifier") == 0) {
            named_kind = IR_TYPE_UNION_DEF;
        } else if (strcmp(ts_node_type(type_node), "enum_specifier") == 0) {
            named_kind = IR_TYPE_ENUM_DEF;
        }

        char* type_name = ts_node_get_text(named_node, source_code);
        EntityID symbol_id = type_name != NULL
            ? ts_find_type_entity(ir, file_id, type_name, named_kind)
            : IR_INVALID_ID;
        if (symbol_id == IR_INVALID_ID &&
            (named_kind == IR_TYPE_STRUCT_DEF || named_kind == IR_TYPE_UNION_DEF ||
             named_kind == IR_TYPE_ENUM_DEF)) {
            symbol_id = ts_find_type_entity_at(
                ir,
                file_id,
                ts_node_start_byte(type_node),
                named_kind
            );
        }
        if (symbol_id != IR_INVALID_ID) {
            const IREntity* entity = ir_get_entity_const(ir, symbol_id);
            result = entity != NULL ? entity->type_id : TYPE_INVALID_ID;
            if (result == TYPE_INVALID_ID &&
                (named_kind == IR_TYPE_STRUCT_DEF || named_kind == IR_TYPE_UNION_DEF ||
                 named_kind == IR_TYPE_ENUM_DEF)) {
                result = type_table_intern_record(types, symbol_id);
            }
        }
        free(type_name);
    }
    free(type_text);

    if (result != TYPE_INVALID_ID) {
        uint32_t child_count = ts_node_child_count(declaration);
        for (uint32_t i = 0; i < child_count; i++) {
            TSNode child = ts_node_child(declaration, i);
            if (strcmp(ts_node_type(child), "type_qualifier") == 0) {
                char* qualifier = ts_node_get_text(child, source_code);
                if (qualifier != NULL && strcmp(qualifier, "const") == 0) {
                    result = type_table_intern_const(types, result);
                }
                free(qualifier);
            }
        }
    }
    return result;
}

static TSNode ts_declarator_child(TSNode declarator) {
    TSNode child = ts_node_child_by_field_name(declarator, "declarator", 10);
    if (!ts_node_is_null(child)) {
        return child;
    }
    uint32_t count = ts_node_child_count(declarator);
    for (uint32_t i = 0; i < count; i++) {
        TSNode candidate = ts_node_child(declarator, i);
        const char* type = ts_node_type(candidate);
        if (strcmp(type, "identifier") == 0 || strcmp(type, "type_identifier") == 0 ||
            strcmp(type, "field_identifier") == 0 || strcmp(type, "pointer_declarator") == 0 ||
            strcmp(type, "array_declarator") == 0 || strcmp(type, "function_declarator") == 0 ||
            strcmp(type, "parenthesized_declarator") == 0) {
            return candidate;
        }
    }
    TSNode null_node = {0};
    return null_node;
}

static TypeID ts_function_type_with_return(
    IR* ir,
    FileID file_id,
    TypeID return_type,
    TSNode function_declarator,
    const char* source_code
);

static TypeID ts_apply_declarator(
    IR* ir,
    FileID file_id,
    TypeID base_type,
    TSNode declarator,
    const char* source_code
) {
    if (base_type == TYPE_INVALID_ID || ts_node_is_null(declarator)) {
        return base_type;
    }

    const char* type = ts_node_type(declarator);
    TypeTable* types = ir_get_type_table(ir);
    if (strcmp(type, "pointer_declarator") == 0) {
        TypeID pointer = type_table_intern_pointer(types, base_type);
        uint32_t count = ts_node_child_count(declarator);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(declarator, i);
            if (strcmp(ts_node_type(child), "type_qualifier") == 0) {
                char* qualifier = ts_node_get_text(child, source_code);
                if (qualifier != NULL && strcmp(qualifier, "const") == 0) {
                    pointer = type_table_intern_const(types, pointer);
                }
                free(qualifier);
            }
        }
        return ts_apply_declarator(
            ir,
            file_id,
            pointer,
            ts_declarator_child(declarator),
            source_code
        );
    }
    if (strcmp(type, "array_declarator") == 0) {
        TSNode size_node = ts_node_child_by_field_name(declarator, "size", 4);
        char* size_text = ts_node_get_text(size_node, source_code);
        int64_t size = -1;
        if (size_text != NULL) {
            char* end = NULL;
            long long parsed = strtoll(size_text, &end, 10);
            if (end != size_text && *end == '\0' && parsed >= 0) {
                size = (int64_t)parsed;
            }
            free(size_text);
        }
        TypeID array = type_table_intern_array(types, base_type, size);
        return ts_apply_declarator(
            ir,
            file_id,
            array,
            ts_declarator_child(declarator),
            source_code
        );
    }
    if (strcmp(type, "parenthesized_declarator") == 0) {
        return ts_apply_declarator(
            ir,
            file_id,
            base_type,
            ts_declarator_child(declarator),
            source_code
        );
    }
    if (strcmp(type, "function_declarator") == 0) {
        TypeID function = ts_function_type_with_return(
            ir,
            file_id,
            base_type,
            declarator,
            source_code
        );
        return ts_apply_declarator(
            ir,
            file_id,
            function,
            ts_declarator_child(declarator),
            source_code
        );
    }
    return base_type;
}

static TypeID ts_type_from_declaration(
    IR* ir,
    FileID file_id,
    TSNode declaration,
    TSNode declarator,
    const char* source_code
) {
    return ts_apply_declarator(
        ir,
        file_id,
        ts_base_type_id(ir, file_id, declaration, source_code),
        declarator,
        source_code
    );
}

static bool ts_count_pointer_wrappers_to_node(
    TSNode current,
    TSNode target,
    uint32_t* pointer_count
) {
    if (ts_node_eq(current, target)) {
        return true;
    }
    uint32_t child_count = ts_node_child_count(current);
    for (uint32_t i = 0; i < child_count; i++) {
        if (ts_count_pointer_wrappers_to_node(ts_node_child(current, i), target, pointer_count)) {
            if (strcmp(ts_node_type(current), "pointer_declarator") == 0) {
                (*pointer_count)++;
            }
            return true;
        }
    }
    return false;
}

static TypeID ts_function_type_with_return(
    IR* ir,
    FileID file_id,
    TypeID return_type,
    TSNode function_declarator,
    const char* source_code
) {
    TypeTable* types = ir_get_type_table(ir);
    TSNode parameter_list = ts_node_child_by_field_name(function_declarator, "parameters", 10);
    if (ts_node_is_null(parameter_list)) {
        parameter_list = ts_find_child_by_type(function_declarator, "parameter_list");
    }

    uint32_t capacity = ts_node_is_null(parameter_list) ? 0 : ts_node_child_count(parameter_list);
    TypeID* parameters = capacity > 0 ? (TypeID*)malloc(capacity * sizeof(TypeID)) : NULL;
    if (capacity > 0 && parameters == NULL) {
        return TYPE_INVALID_ID;
    }
    uint32_t parameter_count = 0;
    for (uint32_t i = 0; i < capacity; i++) {
        TSNode parameter = ts_node_child(parameter_list, i);
        if (strcmp(ts_node_type(parameter), "parameter_declaration") != 0) {
            continue;
        }
        TSNode parameter_declarator = ts_node_child_by_field_name(parameter, "declarator", 10);
        if (ts_node_is_null(parameter_declarator)) {
            continue;
        }
        TypeID parameter_type = ts_type_from_declaration(
            ir,
            file_id,
            parameter,
            parameter_declarator,
            source_code
        );
        const TypeNode* parameter_node = type_table_get(types, parameter_type);
        if (parameter_type == TYPE_INVALID_ID || parameter_node == NULL) {
            free(parameters);
            return TYPE_INVALID_ID;
        }
        if (parameter_node->kind == TYPE_ARRAY) {
            parameter_type = type_table_intern_pointer(types, parameter_node->as.array.elem);
        } else if (parameter_node->kind == TYPE_FUNCTION) {
            parameter_type = type_table_intern_pointer(types, parameter_type);
        }
        parameters[parameter_count++] = parameter_type;
    }

    TypeID function_type = type_table_intern_function(
        types,
        return_type,
        parameters,
        parameter_count
    );
    free(parameters);
    return function_type;
}

static bool ts_is_function_entity_declarator(TSNode function_declarator) {
    TSNode inner = ts_node_child_by_field_name(function_declarator, "declarator", 10);
    if (ts_node_is_null(inner)) {
        return false;
    }
    const char* type = ts_node_type(inner);
    return strcmp(type, "identifier") == 0 || strcmp(type, "type_identifier") == 0;
}

static TypeID ts_function_type_id(
    IR* ir,
    FileID file_id,
    TSNode declaration,
    TSNode declarator,
    TSNode function_declarator,
    const char* source_code
) {
    TypeTable* types = ir_get_type_table(ir);
    TypeID return_type = ts_base_type_id(ir, file_id, declaration, source_code);
    uint32_t return_pointer_count = 0;
    if (!ts_count_pointer_wrappers_to_node(declarator, function_declarator, &return_pointer_count)) {
        return TYPE_INVALID_ID;
    }
    for (uint32_t i = 0; i < return_pointer_count; i++) {
        return_type = type_table_intern_pointer(types, return_type);
    }

    return ts_function_type_with_return(ir, file_id, return_type, function_declarator, source_code);
}

typedef struct {
    bool has_static;
    bool has_extern;
    bool has_auto;
    bool has_register;
    bool has_thread_local;
    bool has_unknown;
} TSStorageFlags;

static TSStorageFlags ts_scan_storage_specifiers(TSNode decl_node, const char* source_code) {
    TSStorageFlags flags = {0};
    uint32_t count = ts_node_child_count(decl_node);
    for (uint32_t i = 0; i < count; i++) {
        TSNode child = ts_node_child(decl_node, i);
        if (strcmp(ts_node_type(child), "storage_class_specifier") == 0) {
            char* spec = ts_node_get_text(child, source_code);
            if (spec == NULL) {
                flags.has_unknown = true;
                continue;
            }
            if (strcmp(spec, "static") == 0) {
                flags.has_static = true;
            } else if (strcmp(spec, "extern") == 0) {
                flags.has_extern = true;
            } else if (strcmp(spec, "auto") == 0) {
                flags.has_auto = true;
            } else if (strcmp(spec, "register") == 0) {
                flags.has_register = true;
            } else if (strcmp(spec, "_Thread_local") == 0 ||
                       strcmp(spec, "__thread") == 0 ||
                       strcmp(spec, "thread_local") == 0) {
                flags.has_thread_local = true;
            } else {
                flags.has_unknown = true;
            }
            free(spec);
        }
    }
    return flags;
}

static bool ts_has_prior_static_in_file(
    const IR* ir,
    FileID file_id,
    EntityID exclude_id,
    const char* name,
    IRType kind_a,
    IRType kind_b
) {
    if (ir == NULL || name == NULL || name[0] == '\0') {
        return false;
    }

    size_t count = ir_entity_count(ir);
    for (EntityID id = 1; id <= count; id++) {
        if (id == exclude_id) {
            continue;
        }
        const IREntity* e = ir_get_entity_const(ir, id);
        if (e == NULL || e->source_range.file_id != file_id || e->name == NULL) {
            continue;
        }
        if ((e->type == kind_a || e->type == kind_b) &&
            e->linkage == IR_LINKAGE_INTERNAL &&
            strcmp(e->name, name) == 0) {
            return true;
        }
    }
    return false;
}

static void ts_set_non_object_semantics(
    IR* ir,
    EntityID entity_id,
    IRStorageClass storage_class,
    IRChildRole role
) {
    if (ir == NULL || entity_id == IR_INVALID_ID) {
        return;
    }
    ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_NONE);
    ir_set_entity_storage_class(ir, entity_id, storage_class);
    ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
    ir_set_entity_role(ir, entity_id, role != IR_ROLE_INVALID ? role : IR_ROLE_NONE);
}

static char* ts_extract_operator_text(TSNode expr_node, const char* source_code) {
    TSNode op_node = ts_node_child_by_field_name(expr_node, "operator", 8);
    if (!ts_node_is_null(op_node)) {
        return ts_node_get_text(op_node, source_code);
    }

    uint32_t count = ts_node_child_count(expr_node);
    for (uint32_t i = 0; i < count; i++) {
        TSNode child = ts_node_child(expr_node, i);
        if (!ts_node_is_named(child)) {
            const char* t = ts_node_type(child);
            if (strcmp(t, "(") != 0 && strcmp(t, ")") != 0) {
                return ts_node_get_text(child, source_code);
            }
        }
    }
    return NULL;
}

static void ts_enrich_declaration_semantics(
    IR* ir,
    FileID file_id,
    EntityID entity_id,
    IRType entity_type,
    const char* entity_name,
    TSNode decl_node,
    const char* source_code,
    IRChildRole role
) {
    if (ir == NULL || entity_id == IR_INVALID_ID) {
        return;
    }

    ir_set_entity_role(ir, entity_id, role != IR_ROLE_INVALID ? role : IR_ROLE_NONE);

    if (ts_node_has_error(decl_node)) {
        return;
    }

    TSStorageFlags flags = ts_scan_storage_specifiers(decl_node, source_code);
    if (flags.has_unknown) {
        return;
    }

    /* 1. Storage class */
    IRStorageClass sc = IR_STORAGE_NONE;
    if (flags.has_static) sc = IR_STORAGE_STATIC;
    else if (flags.has_extern) sc = IR_STORAGE_EXTERN;
    else if (flags.has_thread_local) sc = IR_STORAGE_THREAD_LOCAL;
    else if (flags.has_auto) sc = IR_STORAGE_AUTO;
    else if (flags.has_register) sc = IR_STORAGE_REGISTER;
    ir_set_entity_storage_class(ir, entity_id, sc);

    /* 2. Linkage & Storage duration */
    if (entity_type == IR_TYPE_FUNCTION_DEF || entity_type == IR_TYPE_FUNCTION_DECL) {
        ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_NONE);
        if (flags.has_static ||
            ts_has_prior_static_in_file(
                ir,
                file_id,
                entity_id,
                entity_name,
                IR_TYPE_FUNCTION_DECL,
                IR_TYPE_FUNCTION_DEF
            )) {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_INTERNAL);
        } else {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_EXTERNAL);
        }
    } else if (entity_type == IR_TYPE_GLOBAL_VARIABLE) {
        ir_set_entity_storage_duration(
            ir,
            entity_id,
            flags.has_thread_local ? IR_DURATION_THREAD : IR_DURATION_STATIC
        );
        if (flags.has_static ||
            ts_has_prior_static_in_file(
                ir,
                file_id,
                entity_id,
                entity_name,
                IR_TYPE_GLOBAL_VARIABLE,
                IR_TYPE_GLOBAL_VARIABLE
            )) {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_INTERNAL);
        } else {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_EXTERNAL);
        }
    } else if (entity_type == IR_TYPE_VARIABLE) {
        if (flags.has_thread_local) {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_THREAD);
        } else if (flags.has_static || flags.has_extern) {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_STATIC);
        } else {
            ir_set_entity_storage_duration(ir, entity_id, IR_DURATION_AUTOMATIC);
        }

        if (!flags.has_extern) {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_NONE);
        } else if (ts_has_prior_static_in_file(
                       ir,
                       file_id,
                       entity_id,
                       entity_name,
                       IR_TYPE_GLOBAL_VARIABLE,
                       IR_TYPE_GLOBAL_VARIABLE
                   )) {
            ir_set_entity_linkage(ir, entity_id, IR_LINKAGE_INTERNAL);
        }
        /* Block-scope `extern` without visible prior `static` remains IR_LINKAGE_UNKNOWN
         * because an unexpanded #include header could have declared it `static`. */
    }
}

/*
 * Helper to extract parameters from a function_declarator node
 */
static void ts_extract_parameters(
    TSNode fn_declarator,
    IR* ir,
    FileID file_id,
    EntityID fn_entity_id,
    const char* source_code
) {
    TSNode param_list = ts_node_child_by_field_name(fn_declarator, "parameters", 10);
    if (ts_node_is_null(param_list)) {
        param_list = ts_find_child_by_type(fn_declarator, "parameter_list");
    }
    if (ts_node_is_null(param_list)) {
        return;
    }

    uint32_t param_count = ts_node_child_count(param_list);
    for (uint32_t i = 0; i < param_count; i++) {
        TSNode child = ts_node_child(param_list, i);
        if (strcmp(ts_node_type(child), "parameter_declaration") == 0) {
            /* If parameter has no declarator (e.g. 'void' in 'reset(void)'), skip it */
            TSNode decl_node = ts_node_child_by_field_name(child, "declarator", 10);
            if (ts_node_is_null(decl_node)) {
                continue;
            }

            TSNode id_node = ts_resolve_declarator_identifier(decl_node);
            char* param_name = ts_node_get_text(id_node, source_code);
            SourceRange param_range = ts_node_to_range(child, file_id);

            EntityID parameter_id = ir_add_entity(
                ir,
                IR_TYPE_PARAMETER,
                param_name,
                fn_entity_id,
                param_range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ir_set_entity_role(ir, parameter_id, IR_ROLE_NONE);
            if (!ts_node_has_error(child)) {
                TSStorageFlags pflags = ts_scan_storage_specifiers(child, source_code);
                if (!pflags.has_unknown) {
                    ir_set_entity_linkage(ir, parameter_id, IR_LINKAGE_NONE);
                    ir_set_entity_storage_class(
                        ir,
                        parameter_id,
                        pflags.has_register ? IR_STORAGE_REGISTER : IR_STORAGE_NONE
                    );
                    ir_set_entity_storage_duration(ir, parameter_id, IR_DURATION_AUTOMATIC);
                }
            }
            TypeID type_id = ts_type_from_declaration(
                ir,
                file_id,
                child,
                decl_node,
                source_code
            );
            if (type_id != TYPE_INVALID_ID) {
                ir_set_entity_type_id(ir, parameter_id, type_id);
            }

            if (param_name) free(param_name);
        }
    }
}

/*
 * ============================================================================
 * Recursive CST Walker & Entity Extraction
 * ============================================================================
 */

static void ts_walk_cst_ex(
    TSNode node,
    IR* ir,
    FileID file_id,
    EntityID current_parent_id,
    const char* source_code,
    IRChildRole pending_role,
    bool emit_stmt_expr
);

static void ts_walk_cst(
    TSNode node,
    IR* ir,
    FileID file_id,
    EntityID current_parent_id,
    const char* source_code
) {
    ts_walk_cst_ex(node, ir, file_id, current_parent_id, source_code, IR_ROLE_NONE, false);
}

static void ts_walk_cst_ex(
    TSNode node,
    IR* ir,
    FileID file_id,
    EntityID current_parent_id,
    const char* source_code,
    IRChildRole pending_role,
    bool emit_stmt_expr
) {
    if (ts_node_is_null(node)) {
        return;
    }

    const char* type = ts_node_type(node);
    SourceRange range = ts_node_to_range(node, file_id);
    EntityID new_entity_id = IR_INVALID_ID;
    IRChildRole assigned_role = pending_role != IR_ROLE_INVALID ? pending_role : IR_ROLE_NONE;

    /* Function-like macro definitions (#define FOO(x) ...): record in TSMacroTable */
    if (strcmp(type, "preproc_function_def") == 0) {
        TSNode name_node = ts_node_child_by_field_name(node, "name", 4);
        if (!ts_node_is_null(name_node) && g_active_ts_macros != NULL) {
            char* macro_name = ts_node_get_text(name_node, source_code);
            if (macro_name != NULL) {
                ts_macro_table_add(g_active_ts_macros, macro_name);
                free(macro_name);
            }
        }
        return;
    }

    /* Preprocessor #undef directives: remove macro from active TSMacroTable */
    if (strcmp(type, "preproc_call") == 0) {
        TSNode dir_node = ts_node_child_by_field_name(node, "directive", 9);
        TSNode arg_node = ts_node_child_by_field_name(node, "argument", 8);
        if (!ts_node_is_null(dir_node) && !ts_node_is_null(arg_node) && g_active_ts_macros != NULL) {
            char* dir_text = ts_node_get_text(dir_node, source_code);
            if (dir_text != NULL && strstr(dir_text, "undef") != NULL) {
                char* arg_text = ts_node_get_text(arg_node, source_code);
                if (arg_text != NULL) {
                    char* p = arg_text;
                    while (*p == ' ' || *p == '\t') p++;
                    char* end = p;
                    while (*end != '\0' && (isalnum((unsigned char)*end) || *end == '_')) end++;
                    *end = '\0';
                    if (*p != '\0') {
                        ts_macro_table_remove(g_active_ts_macros, p);
                    }
                    free(arg_text);
                }
            }
            free(dir_text);
        }
        return;
    }

    /*
     * Preprocessor conditional branches (#ifdef / #ifndef / #if / #elif) inside function bodies:
     * Emit tagged IR_TYPE_IF_STMT (name starting with '#') so CFG builds POSSIBLE mutually
     * exclusive branch edges instead of silently flattening dead branches sequentially.
     */
    if (emit_stmt_expr &&
        (strcmp(type, "preproc_ifdef") == 0 ||
         strcmp(type, "preproc_if") == 0 ||
         strcmp(type, "preproc_elif") == 0)) {
        TSNode cond_node = strcmp(type, "preproc_ifdef") == 0
            ? ts_node_child_by_field_name(node, "name", 4)
            : ts_node_child_by_field_name(node, "condition", 9);
        TSNode alt_node = ts_node_child_by_field_name(node, "alternative", 11);

        char* cond_text = !ts_node_is_null(cond_node)
            ? ts_node_get_text(cond_node, source_code)
            : NULL;
        const char* kw = "#if";
        if (strcmp(type, "preproc_elif") == 0) {
            kw = "#elif";
        } else if (strcmp(type, "preproc_ifdef") == 0) {
            uint32_t sb = ts_node_start_byte(node);
            uint32_t eb = ts_node_end_byte(node);
            if (eb > sb && strstr(source_code + sb, "ifndef") != NULL &&
                (cond_node.id == NULL || (uint32_t)(strstr(source_code + sb, "ifndef") - source_code) < ts_node_start_byte(cond_node))) {
                kw = "#ifndef";
            } else {
                kw = "#ifdef";
            }
        }
        char guard_label[256];
        if (cond_text != NULL && cond_text[0] != '\0') {
            snprintf(guard_label, sizeof(guard_label), "%s %s", kw, cond_text);
        } else {
            snprintf(guard_label, sizeof(guard_label), "%s", kw);
        }

        EntityID branch_id = ir_add_entity(
            ir,
            IR_TYPE_IF_STMT,
            guard_label,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, branch_id, IR_STORAGE_NONE, assigned_role);

        if (!ts_node_is_null(cond_node)) {
            EntityID cond_id = ir_add_entity(
                ir,
                IR_TYPE_LITERAL,
                cond_text != NULL ? cond_text : guard_label,
                branch_id,
                ts_node_to_range(cond_node, file_id),
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, cond_id, IR_STORAGE_NONE, IR_ROLE_CONDITION);
        }
        free(cond_text);

        /* Wrap all active-arm statements under IR_ROLE_THEN */
        EntityID then_block_id = ir_add_entity(
            ir,
            IR_TYPE_COMPOUND_STMT,
            NULL,
            branch_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, then_block_id, IR_STORAGE_NONE, IR_ROLE_THEN);

        uint32_t ccount = ts_node_child_count(node);
        for (uint32_t i = 0; i < ccount; i++) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_named(ch)) continue;
            if (!ts_node_is_null(cond_node) && ts_node_eq(ch, cond_node)) continue;
            if (!ts_node_is_null(alt_node) && ts_node_eq(ch, alt_node)) continue;
            ts_walk_cst_ex(ch, ir, file_id, then_block_id, source_code, IR_ROLE_NONE, true);
        }

        /* Handle #else / #elif alternative arm under IR_ROLE_ELSE */
        if (!ts_node_is_null(alt_node)) {
            const char* alt_type = ts_node_type(alt_node);
            if (strcmp(alt_type, "preproc_elif") == 0) {
                ts_walk_cst_ex(alt_node, ir, file_id, branch_id, source_code, IR_ROLE_ELSE, true);
            } else {
                EntityID else_block_id = ir_add_entity(
                    ir,
                    IR_TYPE_COMPOUND_STMT,
                    NULL,
                    branch_id,
                    ts_node_to_range(alt_node, file_id),
                    IR_PROV_TREE_SITTER,
                    IR_STATUS_VALID
                );
                ts_set_non_object_semantics(ir, else_block_id, IR_STORAGE_NONE, IR_ROLE_ELSE);
                uint32_t acount = ts_node_child_count(alt_node);
                for (uint32_t i = 0; i < acount; i++) {
                    TSNode ach = ts_node_child(alt_node, i);
                    if (ts_node_is_named(ach)) {
                        ts_walk_cst_ex(ach, ir, file_id, else_block_id, source_code, IR_ROLE_NONE, true);
                    }
                }
            }
        }
        return;
    }

    /* Syntactic #include directives: record in FileIncludeTable without adding AST entities */
    if (strcmp(type, "preproc_include") == 0) {
        TSNode path_node = ts_node_child_by_field_name(node, "path", 4);
        if (!ts_node_is_null(path_node) && file_id != IR_INVALID_FILE_ID) {
            const char* ptype = ts_node_type(path_node);
            char* raw_text = ts_node_get_text(path_node, source_code);
            if (raw_text != NULL) {
                size_t rlen = strlen(raw_text);
                IRIncludeKind ikind = IR_INCLUDE_KIND_UNKNOWN;
                const char* clean_path = raw_text;
                if (strcmp(ptype, "system_lib_string") == 0 ||
                    (rlen >= 2 && raw_text[0] == '<' && raw_text[rlen - 1] == '>')) {
                    ikind = IR_INCLUDE_KIND_SYSTEM;
                    if (rlen >= 2 && raw_text[0] == '<' && raw_text[rlen - 1] == '>') {
                        raw_text[rlen - 1] = '\0';
                        clean_path = raw_text + 1;
                    }
                } else if (strcmp(ptype, "string_literal") == 0 ||
                           (rlen >= 2 && raw_text[0] == '"' && raw_text[rlen - 1] == '"')) {
                    ikind = IR_INCLUDE_KIND_LOCAL;
                    if (rlen >= 2 && raw_text[0] == '"' && raw_text[rlen - 1] == '"') {
                        raw_text[rlen - 1] = '\0';
                        clean_path = raw_text + 1;
                    }
                }
                if (clean_path[0] != '\0') {
                    file_include_table_add(
                        ir_get_include_table(ir),
                        file_id,
                        ikind,
                        clean_path,
                        NULL,
                        IR_INVALID_FILE_ID,
                        IR_INCLUDE_RES_UNRESOLVED,
                        range
                    );
                }
                free(raw_text);
            }
        }
        return;
    }

    /* Transparent syntactic wrappers: preserve pending_role and statement-expression context */
    if (strcmp(type, "expression_statement") == 0 ||
        strcmp(type, "parenthesized_expression") == 0) {
        bool next_emit = strcmp(type, "expression_statement") == 0 ? true : emit_stmt_expr;
        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(node, i);
            if (ts_node_is_named(child)) {
                ts_walk_cst_ex(
                    child,
                    ir,
                    file_id,
                    current_parent_id,
                    source_code,
                    assigned_role,
                    next_emit
                );
            }
        }
        return;
    }

    /*
     * 1. Function Definition: int add(...) { ... }
     */
    if (strcmp(type, "function_definition") == 0) {
        TSNode declarator = ts_node_child_by_field_name(node, "declarator", 10);
        TSNode fn_decl = ts_find_function_declarator(declarator);

        char* fn_name = NULL;
        if (!ts_node_is_null(fn_decl)) {
            TSNode id_node = ts_resolve_declarator_identifier(fn_decl);
            fn_name = ts_node_get_text(id_node, source_code);
        }

        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_FUNCTION_DEF,
            fn_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_enrich_declaration_semantics(
            ir,
            file_id,
            new_entity_id,
            IR_TYPE_FUNCTION_DEF,
            fn_name,
            node,
            source_code,
            assigned_role
        );

        if (fn_name) free(fn_name);

        TypeID function_type = ts_function_type_id(
            ir,
            file_id,
            node,
            declarator,
            fn_decl,
            source_code
        );
        if (function_type != TYPE_INVALID_ID) {
            ir_set_entity_type_id(ir, new_entity_id, function_type);
        }

        /* Extract parameters under function_declarator */
        if (!ts_node_is_null(fn_decl)) {
            ts_extract_parameters(fn_decl, ir, file_id, new_entity_id, source_code);
        }

        /* Unwrap outermost function compound_statement so top-level locals share FUNCTION_DEF parent */
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(body)) {
            body = ts_find_child_by_type(node, "compound_statement");
        }

        if (!ts_node_is_null(body)) {
            uint32_t body_count = ts_node_child_count(body);
            for (uint32_t i = 0; i < body_count; i++) {
                TSNode bchild = ts_node_child(body, i);
                if (ts_node_is_named(bchild)) {
                    ts_walk_cst_ex(bchild, ir, file_id, new_entity_id, source_code, IR_ROLE_NONE, true);
                }
            }
        }

        return;
    }

    /*
     * 2. Declarations (Global variables, local variables, function prototypes, struct tags)
     */
    if (strcmp(type, "declaration") == 0) {
        /* Check if declaration contains function prototype declarator(s) (e.g. Node *create_node(...);) */
        TSNode first_declarator = ts_node_child_by_field_name(node, "declarator", 10);
        TSNode first_fn_decl = ts_find_function_declarator(first_declarator);
        if (!ts_node_is_null(first_fn_decl) && ts_is_function_entity_declarator(first_fn_decl)) {
            uint32_t dcount = ts_node_child_count(node);
            for (uint32_t i = 0; i < dcount; i++) {
                const char* fname = ts_node_field_name_for_child(node, i);
                if (fname == NULL || strcmp(fname, "declarator") != 0) {
                    continue;
                }
                TSNode decl_item = ts_node_child(node, i);
                TSNode fn_decl = ts_find_function_declarator(decl_item);
                if (ts_node_is_null(fn_decl) || !ts_is_function_entity_declarator(fn_decl)) {
                    continue;
                }
                TSNode id_node = ts_resolve_declarator_identifier(fn_decl);
                char* fn_name = ts_node_get_text(id_node, source_code);

                EntityID proto_id = ir_add_entity(
                    ir,
                    IR_TYPE_FUNCTION_DECL,
                    fn_name,
                    current_parent_id,
                    range,
                    IR_PROV_TREE_SITTER,
                    IR_STATUS_VALID
                );
                ts_enrich_declaration_semantics(
                    ir,
                    file_id,
                    proto_id,
                    IR_TYPE_FUNCTION_DECL,
                    fn_name,
                    node,
                    source_code,
                    assigned_role
                );

                if (fn_name) free(fn_name);

                TypeID function_type = ts_function_type_id(
                    ir,
                    file_id,
                    node,
                    decl_item,
                    fn_decl,
                    source_code
                );
                if (function_type != TYPE_INVALID_ID) {
                    ir_set_entity_type_id(ir, proto_id, function_type);
                }

                ts_extract_parameters(fn_decl, ir, file_id, proto_id, source_code);
            }
            return;
        }
        TSNode declarator = first_declarator;

        /* Standalone or inline struct/union/enum specifier inside declaration */
        TSNode struct_spec = ts_find_child_by_type(node, "struct_specifier");
        if (!ts_node_is_null(struct_spec)) {
            bool has_body = !ts_node_is_null(ts_node_child_by_field_name(struct_spec, "body", 4)) ||
                            !ts_node_is_null(ts_find_child_by_type(struct_spec, "field_declaration_list"));
            if (has_body || ts_node_is_null(declarator)) {
                ts_walk_cst(struct_spec, ir, file_id, current_parent_id, source_code);
            }
            if (ts_node_is_null(declarator)) {
                return;
            }
        }

        TSNode union_spec = ts_find_child_by_type(node, "union_specifier");
        if (!ts_node_is_null(union_spec)) {
            bool has_body = !ts_node_is_null(ts_node_child_by_field_name(union_spec, "body", 4)) ||
                            !ts_node_is_null(ts_find_child_by_type(union_spec, "field_declaration_list"));
            if (has_body || ts_node_is_null(declarator)) {
                ts_walk_cst(union_spec, ir, file_id, current_parent_id, source_code);
            }
            if (ts_node_is_null(declarator)) {
                return;
            }
        }

        /* Standalone or inline enum_specifier inside declaration */
        TSNode enum_spec = ts_find_child_by_type(node, "enum_specifier");
        if (!ts_node_is_null(enum_spec)) {
            bool has_body = !ts_node_is_null(ts_node_child_by_field_name(enum_spec, "body", 4)) ||
                            !ts_node_is_null(ts_find_child_by_type(enum_spec, "enumerator_list"));
            if (has_body || ts_node_is_null(declarator)) {
                ts_walk_cst(enum_spec, ir, file_id, current_parent_id, source_code);
            }
            if (ts_node_is_null(declarator)) {
                return;
            }
        }

        /* Variable declarations (init_declarator or identifier) */
        const IREntity* parent_entity = ir_get_entity_const(ir, current_parent_id);
        IRType var_type = (parent_entity != NULL && parent_entity->type == IR_TYPE_TRANSLATION_UNIT)
            ? IR_TYPE_GLOBAL_VARIABLE
            : IR_TYPE_VARIABLE;

        uint32_t child_count = ts_node_child_count(node);
        for (uint32_t i = 0; i < child_count; i++) {
            TSNode child = ts_node_child(node, i);
            const char* child_type = ts_node_type(child);

            if (strcmp(child_type, "init_declarator") == 0 || strcmp(child_type, "identifier") == 0 ||
                strcmp(child_type, "pointer_declarator") == 0 ||
                strcmp(child_type, "array_declarator") == 0 ||
                strcmp(child_type, "function_declarator") == 0 ||
                strcmp(child_type, "parenthesized_declarator") == 0) {
                TSNode id_node = ts_resolve_declarator_identifier(child);
                char* var_name = ts_node_get_text(id_node, source_code);
                SourceRange var_range = ts_node_to_range(node, file_id);

                EntityID variable_id = ir_add_entity(
                    ir,
                    var_type,
                    var_name,
                    current_parent_id,
                    var_range,
                    IR_PROV_TREE_SITTER,
                    IR_STATUS_VALID
                );
                ts_enrich_declaration_semantics(
                    ir,
                    file_id,
                    variable_id,
                    var_type,
                    var_name,
                    node,
                    source_code,
                    assigned_role
                );
                TSNode variable_declarator = child;
                if (strcmp(child_type, "init_declarator") == 0) {
                    variable_declarator = ts_node_child_by_field_name(child, "declarator", 10);
                }
                TypeID type_id = ts_type_from_declaration(
                    ir,
                    file_id,
                    node,
                    variable_declarator,
                    source_code
                );
                if (type_id != TYPE_INVALID_ID) {
                    ir_set_entity_type_id(ir, variable_id, type_id);
                }
                if (var_name) free(var_name);

                /* Recurse into initializer value expression with IR_ROLE_INIT */
                if (strcmp(child_type, "init_declarator") == 0) {
                    TSNode init_val = ts_node_child_by_field_name(child, "value", 5);
                    if (!ts_node_is_null(init_val)) {
                        ts_walk_cst_ex(init_val, ir, file_id, variable_id, source_code, IR_ROLE_INIT, true);
                    }
                }
            }
        }
        return;
    }

    /*
     * 3. Struct / Union Specifier
     */
    if (strcmp(type, "struct_specifier") == 0 || strcmp(type, "union_specifier") == 0) {
        IRType record_kind = strcmp(type, "struct_specifier") == 0
            ? IR_TYPE_STRUCT_DEF
            : IR_TYPE_UNION_DEF;
        TSNode name_node = ts_node_child_by_field_name(node, "name", 4);
        if (ts_node_is_null(name_node)) {
            name_node = ts_find_child_by_type(node, "type_identifier");
        }
        char* struct_name = !ts_node_is_null(name_node) ? ts_node_get_text(name_node, source_code) : NULL;

        new_entity_id = ir_add_entity(
            ir,
            record_kind,
            struct_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        TypeID record_type = type_table_intern_record(ir_get_type_table(ir), new_entity_id);
        if (record_type != TYPE_INVALID_ID) {
            ir_set_entity_type_id(ir, new_entity_id, record_type);
        }
        if (struct_name) free(struct_name);

        /* Extract fields inside field_declaration_list */
        TSNode field_list = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(field_list)) {
            field_list = ts_find_child_by_type(node, "field_declaration_list");
        }

        if (!ts_node_is_null(field_list)) {
            uint32_t count = ts_node_child_count(field_list);
            for (uint32_t i = 0; i < count; i++) {
                TSNode field_decl = ts_node_child(field_list, i);
                if (strcmp(ts_node_type(field_decl), "field_declaration") == 0) {
                    SourceRange field_range = ts_node_to_range(field_decl, file_id);
                    uint32_t fchild_count = ts_node_child_count(field_decl);
                    bool emitted_declarator = false;
                    for (uint32_t j = 0; j < fchild_count; j++) {
                        const char* fname = ts_node_field_name_for_child(field_decl, j);
                        if (fname == NULL || strcmp(fname, "declarator") != 0) {
                            continue;
                        }
                        emitted_declarator = true;
                        TSNode decl_node = ts_node_child(field_decl, j);
                        TSNode id_node = ts_resolve_declarator_identifier(decl_node);
                        char* field_name = ts_node_get_text(id_node, source_code);

                        EntityID field_id = ir_add_entity(
                            ir,
                            IR_TYPE_FIELD,
                            field_name,
                            new_entity_id,
                            field_range,
                            IR_PROV_TREE_SITTER,
                            IR_STATUS_VALID
                        );
                        ts_set_non_object_semantics(ir, field_id, IR_STORAGE_NONE, IR_ROLE_NONE);
                        TypeID field_type = ts_type_from_declaration(
                            ir,
                            file_id,
                            field_decl,
                            decl_node,
                            source_code
                        );
                        if (field_type != TYPE_INVALID_ID) {
                            ir_set_entity_type_id(ir, field_id, field_type);
                        }
                        if (field_name) free(field_name);
                    }
                    if (!emitted_declarator) {
                        /* Anonymous bitfield or unnamed member fallback */
                        TSNode decl_node = ts_node_child_by_field_name(field_decl, "declarator", 10);
                        if (!ts_node_is_null(decl_node)) {
                            TSNode id_node = ts_resolve_declarator_identifier(decl_node);
                            char* field_name = ts_node_get_text(id_node, source_code);
                            EntityID field_id = ir_add_entity(
                                ir,
                                IR_TYPE_FIELD,
                                field_name,
                                new_entity_id,
                                field_range,
                                IR_PROV_TREE_SITTER,
                                IR_STATUS_VALID
                            );
                            ts_set_non_object_semantics(ir, field_id, IR_STORAGE_NONE, IR_ROLE_NONE);
                            if (field_name) free(field_name);
                        }
                    }
                }
            }
        }
        return;
    }

    /*
     * 4. Enum Specifier: enum LogLevel { ... };
     */
    if (strcmp(type, "enum_specifier") == 0) {
        TSNode name_node = ts_node_child_by_field_name(node, "name", 4);
        if (ts_node_is_null(name_node)) {
            name_node = ts_find_child_by_type(node, "type_identifier");
        }
        char* enum_name = !ts_node_is_null(name_node) ? ts_node_get_text(name_node, source_code) : NULL;

        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_ENUM_DEF,
            enum_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        TypeID enum_type = type_table_intern_record(ir_get_type_table(ir), new_entity_id);
        if (enum_type != TYPE_INVALID_ID) {
            ir_set_entity_type_id(ir, new_entity_id, enum_type);
        }
        if (enum_name) free(enum_name);

        TSNode enum_list = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(enum_list)) {
            enum_list = ts_find_child_by_type(node, "enumerator_list");
        }

        if (!ts_node_is_null(enum_list)) {
            uint32_t count = ts_node_child_count(enum_list);
            for (uint32_t i = 0; i < count; i++) {
                TSNode item = ts_node_child(enum_list, i);
                if (strcmp(ts_node_type(item), "enumerator") == 0) {
                    TSNode id_node = ts_node_child_by_field_name(item, "name", 4);
                    if (ts_node_is_null(id_node)) {
                        id_node = ts_find_child_by_type(item, "identifier");
                    }
                    char* member_name = !ts_node_is_null(id_node) ? ts_node_get_text(id_node, source_code) : NULL;
                    SourceRange member_range = ts_node_to_range(item, file_id);

                    EntityID member_id = ir_add_entity(
                        ir,
                        IR_TYPE_ENUM_MEMBER,
                        member_name,
                        new_entity_id,
                        member_range,
                        IR_PROV_TREE_SITTER,
                        IR_STATUS_VALID
                    );
                    ts_set_non_object_semantics(ir, member_id, IR_STORAGE_NONE, IR_ROLE_NONE);
                    TypeID member_type = type_table_intern_builtin(
                        ir_get_type_table(ir),
                        BUILTIN_INT
                    );
                    if (member_type != TYPE_INVALID_ID) {
                        ir_set_entity_type_id(ir, member_id, member_type);
                    }
                    if (member_name) free(member_name);
                }
            }
        }
        return;
    }

    /*
     * 5. Type Definition: typedef ... Name;
     */
    if (strcmp(type, "type_definition") == 0) {
        TSNode struct_spec = ts_find_child_by_type(node, "struct_specifier");
        if (!ts_node_is_null(struct_spec)) {
            ts_walk_cst(struct_spec, ir, file_id, current_parent_id, source_code);
        }

        TSNode union_spec = ts_find_child_by_type(node, "union_specifier");
        if (!ts_node_is_null(union_spec)) {
            ts_walk_cst(union_spec, ir, file_id, current_parent_id, source_code);
        }

        TSNode enum_spec = ts_find_child_by_type(node, "enum_specifier");
        if (!ts_node_is_null(enum_spec)) {
            ts_walk_cst(enum_spec, ir, file_id, current_parent_id, source_code);
        }

        TSNode decl_node = ts_node_child_by_field_name(node, "declarator", 10);
        char* alias_name = NULL;
        if (!ts_node_is_null(decl_node)) {
            TSNode id_node = ts_resolve_declarator_identifier(decl_node);
            alias_name = ts_node_get_text(id_node, source_code);
        }

        EntityID typedef_id = ir_add_entity(
            ir,
            IR_TYPE_TYPEDEF,
            alias_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, typedef_id, IR_STORAGE_TYPEDEF, assigned_role);
        TypeID underlying_type = ts_type_from_declaration(
            ir,
            file_id,
            node,
            decl_node,
            source_code
        );
        TypeID typedef_type = type_table_intern_typedef(
            ir_get_type_table(ir),
            typedef_id,
            underlying_type
        );
        if (typedef_type != TYPE_INVALID_ID) {
            ir_set_entity_type_id(ir, typedef_id, typedef_type);
        }
        if (alias_name) free(alias_name);
        return;
    }

    /*
     * 6. Nested Compound Blocks (`{ ... }` inside control flow or nested lexical scopes)
     */
    if (strcmp(type, "compound_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_COMPOUND_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(node, i);
            if (ts_node_is_named(child)) {
                ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, IR_ROLE_NONE, true);
            }
        }
        return;
    }

    /*
     * 7. Structured Loops (`for`, `while`, `do-while`) with Explicit Clause Roles
     */
    if (strcmp(type, "for_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_FOR_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        TSNode init_node = ts_node_child_by_field_name(node, "initializer", 11);
        TSNode cond_node = ts_node_child_by_field_name(node, "condition", 9);
        TSNode upd_node  = ts_node_child_by_field_name(node, "update", 6);
        TSNode body_node = ts_node_child_by_field_name(node, "body", 4);

        if (!ts_node_is_null(init_node)) {
            ts_walk_cst_ex(init_node, ir, file_id, new_entity_id, source_code, IR_ROLE_INIT, true);
        }
        if (!ts_node_is_null(cond_node)) {
            ts_walk_cst_ex(cond_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
        }
        if (!ts_node_is_null(upd_node)) {
            ts_walk_cst_ex(upd_node, ir, file_id, new_entity_id, source_code, IR_ROLE_UPDATE, true);
        }
        if (!ts_node_is_null(body_node)) {
            ts_walk_cst_ex(body_node, ir, file_id, new_entity_id, source_code, IR_ROLE_BODY, true);
        }
        return;
    }

    if (strcmp(type, "while_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_WHILE_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        TSNode cond_node = ts_node_child_by_field_name(node, "condition", 9);
        TSNode body_node = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(cond_node)) {
            ts_walk_cst_ex(cond_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
        }
        if (!ts_node_is_null(body_node)) {
            ts_walk_cst_ex(body_node, ir, file_id, new_entity_id, source_code, IR_ROLE_BODY, true);
        }
        return;
    }

    if (strcmp(type, "do_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_DO_WHILE_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        TSNode body_node = ts_node_child_by_field_name(node, "body", 4);
        TSNode cond_node = ts_node_child_by_field_name(node, "condition", 9);
        if (!ts_node_is_null(body_node)) {
            ts_walk_cst_ex(body_node, ir, file_id, new_entity_id, source_code, IR_ROLE_BODY, true);
        }
        if (!ts_node_is_null(cond_node)) {
            ts_walk_cst_ex(cond_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
        }
        return;
    }

    /*
     * 8. Conditional & Switch Branching (`if`, `switch`, `case`, `default`)
     */
    if (strcmp(type, "if_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_IF_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        TSNode cond_node = ts_node_child_by_field_name(node, "condition", 9);
        TSNode then_node = ts_node_child_by_field_name(node, "consequence", 11);
        TSNode else_node = ts_node_child_by_field_name(node, "alternative", 11);

        if (!ts_node_is_null(cond_node)) {
            ts_walk_cst_ex(cond_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
        }
        if (!ts_node_is_null(then_node)) {
            ts_walk_cst_ex(then_node, ir, file_id, new_entity_id, source_code, IR_ROLE_THEN, true);
        }
        if (!ts_node_is_null(else_node)) {
            if (strcmp(ts_node_type(else_node), "else_clause") == 0) {
                uint32_t ecount = ts_node_child_count(else_node);
                for (uint32_t i = 0; i < ecount; i++) {
                    TSNode ec = ts_node_child(else_node, i);
                    if (ts_node_is_named(ec)) {
                        ts_walk_cst_ex(ec, ir, file_id, new_entity_id, source_code, IR_ROLE_ELSE, true);
                        break;
                    }
                }
            } else {
                ts_walk_cst_ex(else_node, ir, file_id, new_entity_id, source_code, IR_ROLE_ELSE, true);
            }
        }
        return;
    }

    if (strcmp(type, "switch_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_SWITCH_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        TSNode cond_node = ts_node_child_by_field_name(node, "condition", 9);
        TSNode body_node = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(cond_node)) {
            ts_walk_cst_ex(cond_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
        }
        if (!ts_node_is_null(body_node)) {
            ts_walk_cst_ex(body_node, ir, file_id, new_entity_id, source_code, IR_ROLE_BODY, true);
        }
        return;
    }

    if (strcmp(type, "case_statement") == 0) {
        TSNode val_node = ts_node_child_by_field_name(node, "value", 5);
        bool is_case = !ts_node_is_null(val_node);

        new_entity_id = ir_add_entity(
            ir,
            is_case ? IR_TYPE_CASE_STMT : IR_TYPE_DEFAULT_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        if (is_case) {
            ts_walk_cst_ex(val_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CASE_VALUE, true);
        }

        /* Emit statements following `case V:` / `default:` into the enclosing switch block sequence */
        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(node, i);
            if (!ts_node_is_named(child)) {
                continue;
            }
            if (is_case && ts_node_eq(child, val_node)) {
                continue;
            }
            ts_walk_cst_ex(child, ir, file_id, current_parent_id, source_code, IR_ROLE_NONE, true);
        }
        return;
    }

    /*
     * 9. Terminators, Jumps & Labels (`return`, `break`, `continue`, `goto`, `label:`)
     */
    if (strcmp(type, "return_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_RETURN_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(node, i);
            if (ts_node_is_named(child)) {
                ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, IR_ROLE_RETURN_VALUE, true);
                break;
            }
        }
        return;
    }

    if (strcmp(type, "break_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_BREAK_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        return;
    }

    if (strcmp(type, "continue_statement") == 0) {
        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_CONTINUE_STMT,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        return;
    }

    if (strcmp(type, "goto_statement") == 0) {
        TSNode lbl_node = ts_node_child_by_field_name(node, "label", 5);
        if (ts_node_is_null(lbl_node)) {
            lbl_node = ts_find_child_by_type(node, "statement_identifier");
        }
        char* lbl_name = !ts_node_is_null(lbl_node) ? ts_node_get_text(lbl_node, source_code) : NULL;

        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_GOTO_STMT,
            lbl_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        free(lbl_name);
        return;
    }

    if (strcmp(type, "labeled_statement") == 0) {
        TSNode lbl_node = ts_node_child_by_field_name(node, "label", 5);
        if (ts_node_is_null(lbl_node)) {
            lbl_node = ts_find_child_by_type(node, "statement_identifier");
        }
        char* lbl_name = !ts_node_is_null(lbl_node) ? ts_node_get_text(lbl_node, source_code) : NULL;

        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_LABEL_STMT,
            lbl_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        free(lbl_name);

        uint32_t count = ts_node_child_count(node);
        for (uint32_t i = 0; i < count; i++) {
            TSNode child = ts_node_child(node, i);
            if (ts_node_is_named(child) && (ts_node_is_null(lbl_node) || !ts_node_eq(child, lbl_node))) {
                ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, IR_ROLE_BODY, true);
                break;
            }
        }
        return;
    }

    /*
     * 10. Call Expressions: preserve individual call occurrences and source ranges
     */
    if (strcmp(type, "call_expression") == 0) {
        TSNode fn_node = ts_node_child_by_field_name(node, "function", 8);
        TSNode target_node = fn_node;

        /* Unwrap simple parenthesized callee identifiers such as `(foo)(x)` */
        while (!ts_node_is_null(target_node) &&
               strcmp(ts_node_type(target_node), "parenthesized_expression") == 0) {
            TSNode inner = {0};
            uint32_t pcount = ts_node_child_count(target_node);
            for (uint32_t i = 0; i < pcount; i++) {
                TSNode c = ts_node_child(target_node, i);
                if (ts_node_is_named(c)) {
                    inner = c;
                    break;
                }
            }
            target_node = inner;
        }

        char* callee_name = NULL;
        if (!ts_node_is_null(target_node) &&
            strcmp(ts_node_type(target_node), "identifier") == 0) {
            callee_name = ts_node_get_text(target_node, source_code);
        }

        /* Filter function-like macro invocations while preserving nested calls/refs in arguments */
        if (callee_name != NULL && ts_macro_table_contains(g_active_ts_macros, callee_name)) {
            free(callee_name);
            TSNode args_node = ts_node_child_by_field_name(node, "arguments", 9);
            if (!ts_node_is_null(args_node)) {
                uint32_t acount = ts_node_child_count(args_node);
                for (uint32_t i = 0; i < acount; i++) {
                    TSNode arg_child = ts_node_child(args_node, i);
                    if (ts_node_is_named(arg_child)) {
                        ts_walk_cst_ex(arg_child, ir, file_id, current_parent_id, source_code, assigned_role, true);
                    }
                }
            }
            return;
        }

        new_entity_id = ir_add_entity(
            ir,
            IR_TYPE_CALL_EXPR,
            callee_name,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_VALID
        );
        ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
        if (callee_name != NULL) {
            free(callee_name);
        }

        /* Recurse into callee target expression and ordered arguments */
        if (!ts_node_is_null(fn_node)) {
            ts_walk_cst_ex(fn_node, ir, file_id, new_entity_id, source_code, IR_ROLE_CALLEE, true);
        }
        TSNode args_node = ts_node_child_by_field_name(node, "arguments", 9);
        if (!ts_node_is_null(args_node)) {
            uint32_t acount = ts_node_child_count(args_node);
            for (uint32_t i = 0; i < acount; i++) {
                TSNode arg_child = ts_node_child(args_node, i);
                if (ts_node_is_named(arg_child)) {
                    ts_walk_cst_ex(arg_child, ir, file_id, new_entity_id, source_code, IR_ROLE_ARG, true);
                }
            }
        }
        return;
    }

    /*
     * 11. Recursive Statement & Sub-Expressions (decomposed into individual operations)
     */
    if (emit_stmt_expr) {
        if (strcmp(type, "compound_literal_expression") == 0) {
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(val)) {
                ts_walk_cst_ex(val, ir, file_id, current_parent_id, source_code, assigned_role, true);
            }
            return;
        }

        if (strcmp(type, "assignment_expression") == 0 ||
            strcmp(type, "binary_expression") == 0 ||
            strcmp(type, "comma_expression") == 0) {
            char* op_text = strcmp(type, "comma_expression") == 0
                ? NULL
                : ts_extract_operator_text(node, source_code);
            const char* op_name = strcmp(type, "comma_expression") == 0 ? "," : op_text;
            IRType expr_kind = strcmp(type, "assignment_expression") == 0
                ? IR_TYPE_ASSIGNMENT_EXPR
                : IR_TYPE_BINARY_EXPR;

            new_entity_id = ir_add_entity(
                ir,
                expr_kind,
                op_name,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            free(op_text);

            uint32_t named_idx = 0;
            uint32_t count = ts_node_child_count(node);
            for (uint32_t i = 0; i < count; i++) {
                TSNode child = ts_node_child(node, i);
                if (ts_node_is_named(child)) {
                    IRChildRole crole = (named_idx == 0) ? IR_ROLE_LHS : IR_ROLE_RHS;
                    ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, crole, true);
                    named_idx++;
                }
            }
            return;
        }

        if (strcmp(type, "update_expression") == 0 ||
            strcmp(type, "unary_expression") == 0 ||
            strcmp(type, "pointer_expression") == 0) {
            char* op_text = ts_extract_operator_text(node, source_code);
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_UNARY_EXPR,
                op_text,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            free(op_text);

            uint32_t count = ts_node_child_count(node);
            for (uint32_t i = 0; i < count; i++) {
                TSNode child = ts_node_child(node, i);
                if (ts_node_is_named(child)) {
                    bool is_postfix = (strcmp(type, "update_expression") == 0) &&
                                      (ts_node_start_byte(child) == ts_node_start_byte(node));
                    ts_walk_cst_ex(
                        child,
                        ir,
                        file_id,
                        new_entity_id,
                        source_code,
                        is_postfix ? IR_ROLE_POSTFIX_OPERAND : IR_ROLE_OPERAND,
                        true
                    );
                    break;
                }
            }
            return;
        }

        if (strcmp(type, "sizeof_expression") == 0 ||
            strcmp(type, "alignof_expression") == 0) {
            const char* kw = strcmp(type, "alignof_expression") == 0 ? "_Alignof" : "sizeof";
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_SIZEOF_EXPR,
                kw,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            /* Unevaluated operand: intentionally do not emit runtime value-flow children */
            return;
        }

        if (strcmp(type, "conditional_expression") == 0) {
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_CONDITIONAL_EXPR,
                "?:",
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

            TSNode cond_n = ts_node_child_by_field_name(node, "condition", 9);
            TSNode then_n = ts_node_child_by_field_name(node, "consequence", 11);
            TSNode else_n = ts_node_child_by_field_name(node, "alternative", 11);
            if (!ts_node_is_null(cond_n)) {
                ts_walk_cst_ex(cond_n, ir, file_id, new_entity_id, source_code, IR_ROLE_CONDITION, true);
            }
            if (!ts_node_is_null(then_n)) {
                ts_walk_cst_ex(then_n, ir, file_id, new_entity_id, source_code, IR_ROLE_THEN, true);
            }
            if (!ts_node_is_null(else_n)) {
                ts_walk_cst_ex(else_n, ir, file_id, new_entity_id, source_code, IR_ROLE_ELSE, true);
            }
            return;
        }

        if (strcmp(type, "initializer_list") == 0) {
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_INIT_LIST_EXPR,
                NULL,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);

            uint32_t count = ts_node_child_count(node);
            for (uint32_t i = 0; i < count; i++) {
                TSNode child = ts_node_child(node, i);
                if (!ts_node_is_named(child)) {
                    continue;
                }
                if (strcmp(ts_node_type(child), "initializer_pair") == 0) {
                    TSNode val = ts_node_child_by_field_name(child, "value", 5);
                    if (!ts_node_is_null(val)) {
                        ts_walk_cst_ex(val, ir, file_id, new_entity_id, source_code, IR_ROLE_ARG, true);
                    }
                } else {
                    ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, IR_ROLE_ARG, true);
                }
            }
            return;
        }

        if (strcmp(type, "identifier") == 0) {
            char* id_text = ts_node_get_text(node, source_code);
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_REFERENCE_EXPR,
                id_text,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            free(id_text);
            return;
        }

        if (strcmp(type, "number_literal") == 0 ||
            strcmp(type, "char_literal") == 0 ||
            strcmp(type, "string_literal") == 0 ||
            strcmp(type, "concatenated_string") == 0 ||
            strcmp(type, "true") == 0 ||
            strcmp(type, "false") == 0 ||
            strcmp(type, "null") == 0) {
            char* lit_text = ts_node_get_text(node, source_code);
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_LITERAL,
                lit_text,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            free(lit_text);
            return;
        }

        if (strcmp(type, "field_expression") == 0) {
            TSNode fld = ts_node_child_by_field_name(node, "field", 5);
            if (ts_node_is_null(fld)) {
                fld = ts_find_child_by_type(node, "field_identifier");
            }
            char* fld_name = !ts_node_is_null(fld) ? ts_node_get_text(fld, source_code) : NULL;
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_MEMBER_EXPR,
                fld_name,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            free(fld_name);

            bool is_arrow = false;
            uint32_t fcount = ts_node_child_count(node);
            for (uint32_t i = 0; i < fcount; i++) {
                TSNode fc = ts_node_child(node, i);
                if (!ts_node_is_named(fc) && strcmp(ts_node_type(fc), "->") == 0) {
                    is_arrow = true;
                    break;
                }
            }

            TSNode arg = ts_node_child_by_field_name(node, "argument", 8);
            if (!ts_node_is_null(arg)) {
                ts_walk_cst_ex(
                    arg,
                    ir,
                    file_id,
                    new_entity_id,
                    source_code,
                    is_arrow ? IR_ROLE_DEREF_BASE : IR_ROLE_MEMBER_BASE,
                    true
                );
            }
            return;
        }

        if (strcmp(type, "subscript_expression") == 0) {
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_INDEX_EXPR,
                NULL,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            uint32_t named_idx = 0;
            uint32_t count = ts_node_child_count(node);
            for (uint32_t i = 0; i < count; i++) {
                TSNode child = ts_node_child(node, i);
                if (ts_node_is_named(child)) {
                    IRChildRole crole = (named_idx == 0) ? IR_ROLE_LHS : IR_ROLE_RHS;
                    ts_walk_cst_ex(child, ir, file_id, new_entity_id, source_code, crole, true);
                    named_idx++;
                }
            }
            return;
        }

        if (strcmp(type, "cast_expression") == 0) {
            new_entity_id = ir_add_entity(
                ir,
                IR_TYPE_CAST_EXPR,
                NULL,
                current_parent_id,
                range,
                IR_PROV_TREE_SITTER,
                IR_STATUS_VALID
            );
            ts_set_non_object_semantics(ir, new_entity_id, IR_STORAGE_NONE, assigned_role);
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(val)) {
                ts_walk_cst_ex(val, ir, file_id, new_entity_id, source_code, IR_ROLE_OPERAND, true);
            }
            return;
        }
    }

    /*
     * 12. Error Node Recovery (role remains IR_ROLE_UNKNOWN)
     */
    if (strcmp(type, "ERROR") == 0) {
        ir_add_entity(
            ir,
            IR_TYPE_UNKNOWN,
            NULL,
            current_parent_id,
            range,
            IR_PROV_TREE_SITTER,
            IR_STATUS_ERROR_NODE
        );
        return;
    }

    /* Default: Recurse into children preserving current parent */
    uint32_t child_count = ts_node_child_count(node);
    for (uint32_t i = 0; i < child_count; i++) {
        ts_walk_cst_ex(
            ts_node_child(node, i),
            ir,
            file_id,
            current_parent_id,
            source_code,
            assigned_role,
            emit_stmt_expr
        );
    }
}

/*
 * ============================================================================
 * Public Interface: parse_c_treesitter
 * ============================================================================
 */

int parse_c_treesitter(IR* ir, FileID file_id, const char* source_code, size_t length) {
    if (ir == NULL || source_code == NULL || length > UINT32_MAX) {
        return -1;
    }

    /* 1. Create and configure Tree-sitter Parser */
    TSParser* parser = ts_parser_new();
    if (parser == NULL) {
        return -1;
    }

    if (!ts_parser_set_language(parser, tree_sitter_c())) {
        ts_parser_delete(parser);
        return -1; /* Incompatible grammar version */
    }

    char* prepared_source = ts_prepare_c_source(source_code, length);
    if (prepared_source == NULL) {
        ts_parser_delete(parser);
        return -1;
    }

    /* 2. Parse C-active source while retaining byte offsets for original text */
    TSTree* tree = ts_parser_parse_string(parser, NULL, prepared_source, (uint32_t)length);
    free(prepared_source);
    if (tree == NULL) {
        ts_parser_delete(parser);
        return -1;
    }

    TSNode root_node = ts_tree_root_node(tree);
    SourceRange tu_range = ts_node_to_range(root_node, file_id);

    /* Check if the parse tree contains any syntax errors */
    IRStatus overall_status = ts_node_has_error(root_node) ? IR_STATUS_PARTIAL : IR_STATUS_VALID;

    /* 3. Create the root TranslationUnit entity */
    const char* file_path = ir_get_file_path(ir, file_id);
    EntityID tu_id = ir_add_entity(
        ir,
        IR_TYPE_TRANSLATION_UNIT,
        file_path,
        IR_INVALID_ID,
        tu_range,
        IR_PROV_TREE_SITTER,
        overall_status
    );
    ts_set_non_object_semantics(ir, tu_id, IR_STORAGE_NONE, IR_ROLE_NONE);

    /* 4. Mark file scanned for #include tracking and walk CST with active macro table */
    if (file_id != IR_INVALID_FILE_ID) {
        file_include_table_mark_scanned(ir_get_include_table(ir), file_id);
    }
    TSMacroTable file_macros = {0};
    TSMacroTable* prev_macros = g_active_ts_macros;
    g_active_ts_macros = &file_macros;

    uint32_t child_count = ts_node_child_count(root_node);
    for (uint32_t i = 0; i < child_count; i++) {
        ts_walk_cst(ts_node_child(root_node, i), ir, file_id, tu_id, source_code);
    }

    g_active_ts_macros = prev_macros;
    ts_macro_table_destroy(&file_macros);

    file_include_table_resolve(ir_get_include_table(ir), ir, NULL, NULL, 0);

    /* 5. Clean up Tree-sitter allocations */
    ts_tree_delete(tree);
    ts_parser_delete(parser);

    return 0; /* Success */
}

int parse_c_treesitter_file(IR* ir, FileID file_id, const char* file_path) {
    if (ir == NULL || file_path == NULL) {
        return -1;
    }

    FILE* fp = fopen(file_path, "rb");
    if (fp == NULL) {
        return -1; /* Cannot open file */
    }

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (sz < 0) {
        fclose(fp);
        return -1;
    }

    char* buffer = (char*)malloc((size_t)sz + 1);
    if (buffer == NULL) {
        fclose(fp);
        return -1;
    }

    size_t read_bytes = fread(buffer, 1, (size_t)sz, fp);
    buffer[read_bytes] = '\0';
    fclose(fp);

    int result = parse_c_treesitter(ir, file_id, buffer, read_bytes);
    free(buffer);

    return result;
}
