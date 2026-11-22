#include <stdio.h>
#include <stdlib.h>
#include <clang-c/Index.h>

// State passed through client_data during AST traversal
typedef struct {
    unsigned depth;
} VisitorContext;

// Helper to print indentation based on AST depth
static void print_indent(unsigned depth) {
    for (unsigned i = 0; i < depth; ++i) {
        printf("  ");
    }
}

// Visitor callback invoked for each AST node
enum CXChildVisitResult visitor(CXCursor cursor, CXCursor parent, CXClientData client_data) {
    (void)parent; // Unused in this example
    VisitorContext *ctx = (VisitorContext *)client_data;

    // 1. Filter out nodes coming from #included system/external headers
    CXSourceLocation loc = clang_getCursorLocation(cursor);
    if (!clang_Location_isFromMainFile(loc)) {
        return CXChildVisit_Continue;
    }

    // 2. Extract location (line & column)
    unsigned line = 0, column = 0;
    clang_getSpellingLocation(loc, NULL, &line, &column, NULL);

    // 3. Extract cursor kind, spelling (name), and type
    enum CXCursorKind kind = clang_getCursorKind(cursor);
    CXString kind_str = clang_getCursorKindSpelling(kind);
    CXString name_str = clang_getCursorSpelling(cursor);

    CXType type = clang_getCursorType(cursor);
    CXString type_str = clang_getTypeSpelling(type);

    // 4. Print formatted node info
    print_indent(ctx->depth);
    printf("[%s] '%s'", clang_getCString(kind_str), clang_getCString(name_str));

    // Only print type if the node actually has one (e.g., statements don't have types)
    if (type.kind != CXType_Invalid) {
        printf(" (type: %s)", clang_getCString(type_str));
    }
    printf(" @ %u:%u\n", line, column);

    // 5. Dispose all CXStrings immediately after reading
    clang_disposeString(kind_str);
    clang_disposeString(name_str);
    clang_disposeString(type_str);

    // 6. Recurse into children manually so we can track indentation depth
    VisitorContext child_ctx = { .depth = ctx->depth + 1 };
    clang_visitChildren(cursor, visitor, &child_ctx);

    // Return Continue because we already handled recursion manually above
    return CXChildVisit_Continue;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <source-file> [compiler-flags...]\n", argv[0]);
        return 1;
    }

    const char *source_file = argv[1];
    // Pass any remaining CLI arguments directly as compiler flags (e.g., -I..., -std=c++17)
    const char *const *compiler_args = (argc > 2) ? (const char *const *)&argv[2] : NULL;
    int num_compiler_args = (argc > 2) ? (argc - 2) : 0;

    // 1. Create Index (exclude PCH decls = 0, display diagnostics to stderr = 1)
    CXIndex index = clang_createIndex(0, 1);

    // 2. Parse Translation Unit
    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        source_file,
        compiler_args,
        num_compiler_args,
        NULL, 0,
        CXTranslationUnit_None
    );

    if (tu == NULL) {
        fprintf(stderr, "Error: Failed to parse translation unit '%s'.\n", source_file);
        clang_disposeIndex(index);
        return 1;
    }

    // 3. Optional: Check diagnostic count programmatically
    unsigned num_diags = clang_getNumDiagnostics(tu);
    if (num_diags > 0) {
        printf("Parsed with %u diagnostic(s).\n\n", num_diags);
    }

    // 4. Get root cursor and begin AST traversal
    CXCursor root_cursor = clang_getTranslationUnitCursor(tu);
    VisitorContext root_ctx = { .depth = 0 };
    clang_visitChildren(root_cursor, visitor, &root_ctx);

    // 5. Clean up in reverse order of creation
    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);

    return 0;
}
