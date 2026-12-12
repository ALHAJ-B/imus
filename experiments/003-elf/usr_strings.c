#include <clang-c/Index.h>
#include <stdio.h>

static enum CXChildVisitResult
visit(CXCursor cursor, CXCursor parent, CXClientData data)
{
    CXString name = clang_getCursorSpelling(cursor);
    CXString usr = clang_getCursorUSR(cursor);

    const char *symbol = clang_getCString(name);
    const char *identifier = clang_getCString(usr);

    if (identifier && identifier[0] != 0) {
        printf("Name: %s\n", symbol);
        printf("USR:  %s\n\n", identifier);
    }

    clang_disposeString(name);
    clang_disposeString(usr);

    return CXChildVisit_Recurse;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 1;

    CXIndex index = clang_createIndex(0, 0);

    CXTranslationUnit tu = clang_parseTranslationUnit(
        index,
        argv[1],
        NULL,
        0,
        NULL,
        0,
        CXTranslationUnit_None
    );

    if (!tu) {
        fprintf(stderr, "Failed to parse translation unit");
        clang_disposeIndex(index);
        return 1;
    }

    CXCursor root = clang_getTranslationUnitCursor(tu);

    clang_visitChildren(root, visit, NULL);

    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);

    return 0;
}
