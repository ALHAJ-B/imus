LInkage, symbols, ELF and resolution handling, from C source to ELF

long story short, gcc -c filename.c comiples and assembles the file.o but it doesnt link them, using the readelf tool, `readelf -Ws filename.o` we can take a look at the symbols table and see the different symbols.
Normally when compiling as usually, using readelf to see the symbol table, everything is already resolved, the symbols, linages, bindings and so, but using gcc -c or clang -c, the compiler just compiles and assembles but doesnt link, so we can see that the comipler will add balnk placeholders and undefined when it encounters symbols that arent defined in that specific file/translation unit.
Using gcc/ clang filebinaries.o -o final_output on the comipled files, the compiler will try to resolve everything and thats where we encounter the 3 rules of linking.

1. Ignore every LOCAL symbol during matching.
2. Match every UND(undefined declaration) to a GLOBAL definition.
3. Enfore the Strongest Definitions only, so if 0 GLOBAL definitions found, thats a linkage error:`undefined reference`, if 2 or more definitions found, thats another error:` multiple definitions` unless only one definition is strong, ie the other definitions' binding is WEAK.

Source level ->redeclarations chains and canonical declarations
Object file level ->ELF symbol tables (.symtab, LOCAL vs GLOBAL, UND vs defined sections)
Linker level ->Cross-file symbol resolution (matching UND to GLOBAL and isolating LOCAL)
