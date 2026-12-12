#include "frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <clang-c/Index.h>

/*
 * ============================================================================
 * Clang AST Visitor Context
 * ============================================================================
 * State passed to clang_visitChildren during recursive AST traversal.
 */
typedef struct {
    IR* ir;
    FileID file_id;
    EntityID current_parent_id;
    const char* target_file_path;
} ClangVisitorCtx;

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

static void clang_enrich_entity_semantics(
    IR* ir,
    EntityID entity_id,
    CXCursor cursor,
    IRType entity_type
) {
    if (ir == NULL || entity_id == IR_INVALID_ID) {
        return;
    }

    /* Non-declaration structural/statement/expression nodes have known absence */
    if (entity_type == IR_TYPE_TRANSLATION_UNIT ||
        entity_type == IR_TYPE_LOOP_STMT ||
        entity_type == IR_TYPE_IF_STMT ||
        entity_type == IR_TYPE_SWITCH_STMT ||
        entity_type == IR_TYPE_CALL_EXPR) {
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

/*
 * Visitor callback invoked for each AST cursor node.
 */
static enum CXChildVisitResult clang_ast_visitor(
    CXCursor cursor,
    CXCursor parent,
    CXClientData client_data
) {
    (void)parent;
    ClangVisitorCtx* ctx = (ClangVisitorCtx*)client_data;

    /* Filter out nodes originating from system headers / external includes */
    CXSourceLocation loc = clang_getCursorLocation(cursor);
    if (!clang_Location_isFromMainFile(loc)) {
        return CXChildVisit_Continue;
    }

    enum CXCursorKind kind = clang_getCursorKind(cursor);
    SourceRange range = clang_loc_to_range(cursor, ctx->file_id);

    CXString name_cx = clang_getCursorSpelling(cursor);
    const char* raw_name = clang_getCString(name_cx);
    const char* name = (raw_name != NULL && strlen(raw_name) > 0) ? raw_name : NULL;

    EntityID new_entity_id = IR_INVALID_ID;

    switch (kind) {
        /*
         * Functions: distinguish definition (with body) from declaration (prototype)
         */
        case CXCursor_FunctionDecl: {
            int is_def = clang_isCursorDefinition(cursor);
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
            break;
        }

        /*
         * Variables: global if parent is TU, local if enclosed in a function/block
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
         * High-level Control Flow Constructs
         */
        case CXCursor_ForStmt:
        case CXCursor_WhileStmt:
        case CXCursor_DoStmt: {
            new_entity_id = ir_add_entity(
                ctx->ir,
                IR_TYPE_LOOP_STMT,
                NULL,
                ctx->current_parent_id,
                range,
                IR_PROV_CLANG,
                IR_STATUS_VALID
            );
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
            break;
        }

        /*
         * Call Expressions: preserve individual call occurrences and source ranges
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
                /* Non-function referenced cursors (ParmDecl, VarDecl, FieldDecl) are indirect calls -> NULL */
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
            break;
        }

        default:
            /* Other syntactic nodes: do not create top-level entity, but recurse */
            break;
    }

    clang_disposeString(name_cx);

    if (new_entity_id != IR_INVALID_ID) {
        const IREntity* entity = ir_get_entity_const(ctx->ir, new_entity_id);
        if (entity != NULL) {
            clang_enrich_entity_semantics(ctx->ir, new_entity_id, cursor, entity->type);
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
    }

    /*
     * If this cursor established a new entity, recurse into its children
     * using the new entity as their parent in the containment tree.
     */
    if (new_entity_id != IR_INVALID_ID) {
        ClangVisitorCtx child_ctx = {
            .ir = ctx->ir,
            .file_id = ctx->file_id,
            .current_parent_id = new_entity_id,
            .target_file_path = ctx->target_file_path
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

    /* If no entity was created for this cursor, continue recursing under existing parent */
    return CXChildVisit_Recurse;
}

/*
 * ============================================================================
 * Public Interface: parse_c_clang
 * ============================================================================
 */

int parse_c_clang(
    IR* ir,
    FileID file_id,
    const char* file_path,
    const char* const* clang_args,
    int num_args
) {
    if (ir == NULL || file_path == NULL) {
        return -1;
    }

    /* 1. Create Clang Index */
    CXIndex index = clang_createIndex(0, 0);
    if (index == NULL) {
        return -1;
    }

    /* 2. Parse the Translation Unit */
    unsigned options = CXTranslationUnit_DetailedPreprocessingRecord;
    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        file_path,
        clang_args,
        num_args,
        NULL,
        0,
        options
    );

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
    clang_enrich_entity_semantics(ir, tu_id, root_cursor, IR_TYPE_TRANSLATION_UNIT);

    /* 6. Recursively visit all child cursors */
    ClangVisitorCtx ctx = {
        .ir = ir,
        .file_id = file_id,
        .current_parent_id = tu_id,
        .target_file_path = file_path
    };

    clang_visitChildren(root_cursor, clang_ast_visitor, &ctx);

    /* 7. Clean up Clang AST allocations */
    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);

    return 0; /* Success */
}
