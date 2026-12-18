# Type Integration: Current Coverage and Gaps

This document records the current TypeTable integration in the IR and the remaining work for broader C type coverage. It is scoped to type representation and frontend extraction.

## Current implementation

- Each `IR` owns one `TypeTable`; an entity stores its declared type as a `TypeID`.
- Clang and Tree-sitter assign type IDs to the function, parameter, variable, field, typedef, record, enum, and enum-member entities they extract.
- Implemented type forms include the common C scalar types, pointers, `const`, arrays, records, typedefs, and function signatures.
- Typedefs retain a distinct `TYPE_TYPEDEF` node and symbol ID. Canonical lookup can reach the underlying type without replacing the entity's declared typedef ID.
- The builtin enum was extended by appending unsigned variants and `long double`, preserving existing enum values.
- Tree-sitter declarator lowering handles pointer/array precedence, including arrays of pointers versus pointers to arrays.
- Frontend tests cover both backends, including builtin/function types, typedef and record identity, anonymous record typedefs, and pointer/array declarators.

## Remaining coverage gaps

### C scalar and qualified types

The current builtin mapping does not cover several C and compiler-extension types, including `wchar_t`, `char16_t`, `char32_t`, `__int128`, complex types, and vector types. `volatile`, `restrict`, and `_Atomic` qualifiers are not represented. `const` is supported, but qualifier handling should be tested across base types, pointers, and nested declarators.

### Array bounds

`TypeNode` stores an integer array size or `-1` for an unspecified size. Clang extracts fixed and incomplete/variable arrays, but the model does not retain a variable-length bound expression. Tree-sitter recognizes a numeric literal bound; other expressions currently become `-1`. Thus, an unknown bound and an incomplete array are not distinguishable in the current representation.

### Function type metadata

Function nodes retain a return type and parameter type IDs, but do not record whether a declaration is variadic or distinguish a prototype from an old-style no-prototype declaration. Tree-sitter also does not currently preserve an ellipsis parameter. Parameter adjustment rules (such as array parameters becoming pointers) should have explicit cross-frontend tests.

`TYPE_FUNCTION` nodes now compute whole-function canonical IDs (`type_table_intern_function` in `src/ir/type_node.c`, per ADR-001) by canonicalizing return and parameter `TypeID`s across typedef chains while preserving the declared `TypeID` on each entity. Variadic ellipsis metadata and prototype-vs-non-prototype distinctions remain unmodeled.

### Type identity across files

Record and typedef nodes use IR entity IDs as their symbol IDs. Type declarations in separate files are not yet unified, and lookup for a referenced typedef or record can depend on whether its declaration has already been ingested. Clang falls back to the underlying type when it cannot identify a typedef entity; Tree-sitter resolves a same-file match or a unique project-wide name match. Ambiguous or not-yet-seen declarations can therefore lose declared type identity.

### Frontend and entity boundaries

The frontends only assign TypeIDs to entities they currently extract. Expression entities—such as call, cast, member, and index expressions—do not yet receive types. Some C declarator and compiler-extension forms also lack dedicated coverage. Unsupported or unresolved forms may retain `TYPE_INVALID_ID`; they must not be silently mapped to a different type.

## Suggested completion criteria

1. Define the intended V1 C type subset and explicitly list unsupported forms.
2. Add focused tests for every supported qualifier, scalar, array, and function-signature case in both frontends.
3. Preserve array-bound distinctions and function prototype/variadic metadata if those are required by downstream analyses.
4. Ensure typedef and record identities remain stable when declarations are encountered in different file orders.
5. Verify unsupported forms remain explicitly unknown rather than receiving an incorrect TypeID.

The recent frontend integration and core TypeTable tests pass with `make test_all` in the Alpine Lima environment. The criteria above are remaining work, not claims about existing behavior.
