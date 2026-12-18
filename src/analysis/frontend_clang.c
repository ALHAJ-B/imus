#include "frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <clang-c/Index.h>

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

static EntityID clang_find_type_entity(
    const IR* ir,
    CXCursor declaration,
    FileID current_file_id
) {
    IRType wanted_type = clang_type_entity_kind(declaration);
    if (wanted_type == IR_TYPE_UNKNOWN) {
        return IR_INVALID_ID;
    }

    CXString name_cx = clang_getCursorSpelling(declaration);
    const char* name = clang_getCString(name_cx);
    bool has_name = name != NULL && name[0] != '\0';
    CXSourceLocation decl_loc = clang_getCursorLocation(declaration);
    bool is_from_main_file = clang_Location_isFromMainFile(decl_loc);

    CXFile decl_file = NULL;
    unsigned start_line = 0, start_col = 0, start_offset = 0;
    clang_getSpellingLocation(decl_loc, &decl_file, &start_line, &start_col, &start_offset);

    FileID target_file_id = is_from_main_file
        ? current_file_id
        : clang_match_registered_file(ir, decl_file);

    if (!has_name && target_file_id == IR_INVALID_FILE_ID) {
        clang_disposeString(name_cx);
        return IR_INVALID_ID;
    }

    EntityID unique_match = IR_INVALID_ID;
    size_t matches = 0;
    size_t entity_count = ir_entity_count(ir);
    for (EntityID id = 1; id <= entity_count; id++) {
        const IREntity* entity = ir_get_entity_const(ir, id);
        if (entity == NULL || entity->type != wanted_type ||
            (has_name && (entity->name == NULL || strcmp(entity->name, name) != 0))) {
            continue;
        }
        if (target_file_id != IR_INVALID_FILE_ID &&
            entity->source_range.file_id == target_file_id &&
            entity->source_range.start_byte == (uint64_t)start_offset) {
            clang_disposeString(name_cx);
            return id;
        }
        unique_match = id;
        matches++;
    }

    clang_disposeString(name_cx);
    return has_name && matches == 1 ? unique_match : IR_INVALID_ID;
}

static TypeID clang_type_to_id(IR* ir, CXType type, FileID file_id) {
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
                clang_type_to_id(ir, clang_getPointeeType(type), file_id)
            );
            break;

        case CXType_ConstantArray:
        case CXType_IncompleteArray:
        case CXType_VariableArray: {
            int64_t size = type.kind == CXType_ConstantArray ? clang_getArraySize(type) : -1;
            result = type_table_intern_array(
                types,
                clang_type_to_id(ir, clang_getArrayElementType(type), file_id),
                size
            );
            break;
        }

        case CXType_Record:
        case CXType_Enum: {
            EntityID symbol_id = clang_find_type_entity(
                ir,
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
            EntityID symbol_id = clang_find_type_entity(ir, declaration, file_id);
            if (symbol_id != IR_INVALID_ID) {
                const IREntity* entity = ir_get_entity_const(ir, symbol_id);
                result = entity != NULL ? entity->type_id : TYPE_INVALID_ID;
                if (result == TYPE_INVALID_ID) {
                    TypeID underlying = clang_type_to_id(
                        ir,
                        clang_getTypedefDeclUnderlyingType(declaration),
                        file_id
                    );
                    result = type_table_intern_typedef(types, symbol_id, underlying);
                }
            } else {
                result = clang_type_to_id(
                    ir,
                    clang_getTypedefDeclUnderlyingType(declaration),
                    file_id
                );
            }
            break;
        }

        case CXType_FunctionProto:
        case CXType_FunctionNoProto: {
            TypeID return_type = clang_type_to_id(ir, clang_getResultType(type), file_id);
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
                parameters[i] = clang_type_to_id(ir, clang_getArgType(type, (unsigned)i), file_id);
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
            result = clang_type_to_id(ir, clang_Type_getNamedType(type), file_id);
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
    IR* ir,
    CXCursor cursor,
    EntityID entity_id,
    FileID file_id,
    IRType entity_type
) {
    TypeTable* types = ir_get_type_table(ir);
    if (entity_type == IR_TYPE_TYPEDEF) {
        TypeID underlying = clang_type_to_id(
            ir,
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
    return clang_type_to_id(ir, clang_getCursorType(cursor), file_id);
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
    TypeID type_id = clang_entity_type_id(
        ctx->ir,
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
        .pending_role = role,
        .emit_stmt_expr = emit_stmt_expr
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

    /* Filter out nodes originating from system headers / external includes */
    CXSourceLocation loc = clang_getCursorLocation(cursor);
    if (!clang_Location_isFromMainFile(loc)) {
        return CXChildVisit_Continue;
    }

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
            .emit_stmt_expr = true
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
            .emit_stmt_expr = child_emit_stmt_expr
        };
        clang_visitChildren(cursor, clang_ast_visitor, &child_ctx);
        const IREntity* entity = ir_get_entity_const(ctx->ir, new_entity_id);
        if (entity != NULL && entity->type == IR_TYPE_TYPEDEF) {
            TypeID type_id = clang_entity_type_id(
                ctx->ir,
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

int parse_c_clang(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args
) {
    if (ir == NULL || file_path == NULL || num_args < 0 ||
        (num_args > 0 && clang_args == NULL)) {
        return -1;
    }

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
        return -1;
    }

    /* 2. Parse the Translation Unit */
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
        clang_disposeIndex(index);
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

    ClangVisitorCtx ctx = {
        .ir = ir,
        .tu = tu,
        .file_id = file_id,
        .current_parent_id = tu_id,
        .target_file_path = file_path,
        .source_buf = source_buf,
        .source_len = source_len,
        .pending_role = IR_ROLE_NONE,
        .emit_stmt_expr = false
    };

    clang_visitChildren(root_cursor, clang_ast_visitor, &ctx);
    free(source_buf);

    file_include_table_resolve(
        ir_get_include_table(ir),
        ir,
        NULL,
        clang_args,
        num_args
    );

    /* 7. Clean up Clang AST allocations */
    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);

    return 0; /* Success */
}
