when comparing clang and Tree-sitter as C-parsers, particularly how they understand C code and error handling, both seem to have different strengths.

Clang-> able to parse C code, build semantic AST and perform typechecking as well as report semantic diagnostics
for example when we gave clang a file with different functions (experiments/002-benchmarking/test0.c) it was able to identify errors and report them

The first function add(int a ) is a malformed one, the second, add2 is a valid fully defined function, add3 on the other hand is just a function declaration 
but no implementation which according to clang is valid, add4, we tried adding two characters which clang identified as an error. 

Tree->parses C sytnax and builds a concrete syntax tree(CST), doesnt perform C type checking, so unlike clang it didnt add4 as having an error and considered
the function syntactically valid.

Few important conclusions include:

1. An empty function body isnt an error.
2. A sytnax error and a semantic error are two different things.
3. Tree-sitter accepts sytactically valid code that clang may reject semantically.
4. Both parsers can perserve surrounding structure when encountering erros.
5. AST/CST representations arent directly comparable by raw node count.

after the tests and experiments, we decided to changed the original BenchmarkMetrics struct to PerformanceMetrics struct and all keep elapsed time, cpu time and peak_rss.
The PerformanceMetrics struct will be the generic struct that can be reused regardless of the parser being deployed. We then need to figure out Structural extraction metrics for both clang and
tree-sitter. we wanna extract information from different parsers using a common model.
Potential measurements  include:
    - Function definitions
    - Variable declarations
    - Parameters
    - Function calls
    -Expresses
    -Source locations

PS- we still need to figure out what each metrics really is, how do we define them, and can each parser reliably provide them.


Once we are done with the Structural extraction model, we also need to figure out error handling metrics. A dedicated structure to capture how parsers handle problematic source code.
Potential metrics include:
    -Errors detected
    -Error locations
    -Recovery nodes
    -Valid constructs preserved
    -Parsing conttinuation

PS- we need to distinguish syntax erros from semantic diagnostics as Tree-sitter does not perform semantic validation so those capabilities cant be treated as equivalent.

Eventually we would wanna have :
```typedef struct{
        PerformanceMetrics performance;
        StructuralMetrics structure;
        ErrorHandlingMetrics errors;
    } BenchmarkMetrics;
```
