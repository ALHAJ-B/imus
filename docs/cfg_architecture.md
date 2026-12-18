Control Flow Graph (CFG) — Architecture and Design

Project: AI Code Reviewer
Subsystem: Control Flow Analysis
Version: V1 Architecture
Status: V1 implemented in src/cfg/cfg.c (include/cfg/cfg.h)

---

1. Purpose

The Control Flow Graph (CFG) represents the possible execution paths through a function.

Its primary responsibility is to describe:

- Which instructions or statements can execute.
- Which execution points can follow other execution points.
- Where execution branches.
- Where alternative paths converge.
- How loops create cycles in execution.
- Where execution terminates or transfers to another location.

The CFG provides a structural representation of execution independent of the actual values being computed.

It is intended to support:

- Reachability analysis.
- Branch and loop analysis.
- Dead-code detection.
- Return-path analysis.
- Control-flow validation.
- Basic block decomposition.
- Data-flow analysis.
- Eventually, Program Dependence Graph (PDG) construction.

The CFG is not responsible for tracking variable definitions, values, or memory dependencies. Those responsibilities belong to the DFG.

1.1 Core distinction

Representation| Responsibility
Core IR| What the source program contains and how its entities are structured
CFG| How execution can proceed
DFG| How data moves through operations
PDG| How data and control dependencies influence operations

The CFG describes possible execution, not necessarily which path will execute for a particular input.

---

2. Architectural principles

The CFG follows these principles.

2.1 Separate from Core IR

The CFG is a separate representation derived from Core IR.

It must not modify or replace the source-level IR representation.

Core IR remains responsible for:

- Source entities.
- Statement and expression structure.
- Parent-child relationships.
- Source locations.
- Entity types.
- Frontend provenance.
- Relevant semantic information.

The CFG adds execution-oriented information:

- Basic blocks.
- Control-flow edges.
- Branch relationships.
- Loop relationships.
- Execution targets.
- Reachability information.

CFG structures should reference relevant IR entities through their IDs rather than owning or duplicating IR entities.

2.2 Function-level ownership

Each function owns its own intraprocedural CFG.

A function is the container for its CFG, rather than necessarily being represented as a basic block or CFG node.

2.3 Preserve execution semantics

The CFG must represent the actual possible execution paths, not merely the lexical ordering of source statements.

This distinction is especially important for:

- Conditional statements.
- Loops.
- "break".
- "continue".
- "return".
- "switch".
- Nested control structures.

2.4 Keep control and data flow separate

The CFG describes execution relationships.

It must not become a container for DFG definitions or memory dependencies.

The two representations can reference compatible IR entities and cooperate during analysis without becoming one graph.

2.5 Preserve uncertainty and incompleteness

The CFG should not invent execution relationships when the underlying information is insufficient.

It should distinguish between:

- A confirmed control-flow edge.
- A possible control-flow edge.
- An unresolved transfer.
- An analysis that has not yet been completed.

The graph should represent what can be established from the available information.

---

3. Graph ownership and organization

3.1 Function-level CFG

Each function has its own CFG.

Conceptually:

Repository
 ├── File A
 │    ├── Function A
 │    │    └── CFG A
 │    └── Function B
 │         └── CFG B
 │
 └── File B
      └── Function C
           └── CFG C

A function's CFG describes execution inside that function.

Function calls do not cause the caller's and callee's CFGs to be merged.

The call graph describes which functions call other functions.

The CFG describes the caller's execution around the call site.

The callee retains its own CFG.

3.2 Graph identity

Each CFG should have its own identity.

Conceptually:

CfgID
BasicBlockID
CFGEdgeID

The invalid identity convention should remain consistent with the project's existing ID conventions:

0 = INVALID_ID

The exact C types and structures are implementation decisions.

3.3 Graph ownership rules

A CFG:

- Identifies its owning function through an IR "EntityID".
- Owns its basic blocks and CFG edges.
- References relevant IR entities through IDs.
- Does not own the function's IR entities.
- Does not duplicate source-level information unnecessarily.

---

4. Basic blocks

4.1 What is a basic block?

A basic block is a sequence of instructions or statements with one entry point and one normal exit point.

Within a basic block:

- Execution proceeds sequentially.
- There are no internal control-flow branches.
- Control does not enter the middle of the block through an ordinary CFG edge.
- Control does not leave the middle of the block through an ordinary branch.

A basic block is therefore a unit of sequential execution.

The CFG connects basic blocks rather than representing every individual source statement as an independent control-flow vertex.

4.2 Example

Consider:

int calculate(int x) {
    int a = x + 1;
    int b = a * 2;
    return b;
}

This function can be represented by one basic block:

BB1:
    a = x + 1
    b = a * 2
    return b

There is no branch or alternative execution path.

The block contains several IR entities, but they execute sequentially.

4.3 Basic block contents

A basic block should reference the IR entities representing the instructions or statements it contains.

The initial design should use IR entity identities rather than copied source strings.

For example:

BasicBlock
 ├── EntityID: declaration of a
 ├── EntityID: initialization of a
 ├── EntityID: declaration of b
 ├── EntityID: initialization of b
 └── EntityID: return statement

The exact grouping depends on the IR's representation of declarations and initializations.

The CFG should preserve source ordering where that ordering determines execution.

It should not reconstruct source semantics from printed source text.

4.4 Basic block boundaries

A new basic block is generally required at:

- The entry of a function.
- A conditional branch.
- A branch target.
- The entry of a loop body.
- A loop exit.
- A statement following a terminating transfer.
- A point where control-flow paths converge, when required by the decomposition.

The final decomposition should produce blocks that satisfy the basic-block properties.

4.5 Empty blocks

The architecture should not require every block to contain an ordinary source statement.

An empty block may be useful when representing structural control-flow targets or connecting paths.

However, unnecessary empty blocks should be avoided.

Their use should be justified by control-flow structure rather than introduced automatically.

---

5. CFG edges

5.1 General concept

A CFG edge represents a possible transfer of execution from one basic block to another.

Conceptually:

Source BasicBlock
       |
       | CFG Edge
       v
Destination BasicBlock

Edges are directed.

They should have independent identities rather than being represented only as untyped references between blocks.

5.2 Conceptual edge fields

The edge model should support:

Field| Responsibility
"id"| Unique edge identity
"source_id"| Source basic block
"target_id"| Destination basic block
"type"| Kind of control transfer
"metadata"| Optional additional information

The exact C structure is deferred.

5.3 Edge categories

The initial design includes the following conceptual edge types.

Edge type| Meaning
"UNDEFINED"| Invalid or uninitialized edge classification
"TRUE"| Conditional branch taken when its condition is true
"FALSE"| Conditional branch taken when its condition is false
"UNCONDITIONAL"| Ordinary unconditional transfer
"SWITCH_CASE"| Transfer associated with a switch case
"SWITCH_DEFAULT"| Transfer associated with the default case
"BACK_EDGE"| Edge returning to an earlier point in loop execution
"EXCEPTION"| Exceptional control transfer
"INDIRECT_BRANCH"| Transfer through an indirect branch mechanism
"CALL"| Function-call-related transfer, if required by the chosen CFG granularity
"RETURN"| Function return-related transfer

The existing prototype header includes these conceptual categories.

Their final semantics and necessity should be reviewed before implementation.

In particular, some transfers may be represented through ordinary edges with additional metadata rather than requiring separate edge types.

5.4 Edge types must describe execution

An edge type should describe why execution can move from one block to another.

It should not describe the values being transferred.

For example:

if (x > 10) {
    y = 1;
} else {
    y = 2;
}

The CFG represents the true and false branches.

The DFG represents the values of "x" and the definitions of "y".

---

6. Conditional control flow

6.1 If statements

Consider:

if (condition) {
    a = 10;
} else {
    a = 20;
}

b = a;

The CFG represents the alternative execution paths.

Conceptually:

             BB1
          condition
           /    \
        TRUE    FALSE
         /        \
       BB2        BB3
      a = 10     a = 20
         \        /
          \      /
            BB4
            b = a

The condition determines which path is taken.

Both paths eventually reach the merge point.

The CFG must preserve:

- The condition's location.
- The true successor.
- The false successor.
- The convergence of the two paths.

6.2 If without else

Example:

if (condition) {
    x = 10;
}

use(x);

The false path skips the body and proceeds to the statement following the conditional.

The CFG must represent both possibilities.

The absence of an "else" branch does not mean the false path disappears.

6.3 Nested conditionals

Example:

if (a) {
    if (b) {
        x = 1;
    } else {
        x = 2;
    }
} else {
    x = 3;
}

Each conditional introduces its own branching structure.

The CFG must preserve the nesting and actual execution paths.

The graph must not confuse the inner merge with the outer merge.

---

7. Loop control flow

Loops require more than ordinary sequential edges because execution can return to an earlier point.

The CFG must represent:

- Loop entry.
- Condition evaluation.
- Loop body execution.
- Loop continuation.
- Loop exit.
- Back edges.

7.1 While loop

Example:

while (condition) {
    work();
}

Conceptually:

       BB1
    condition
      /   \
   TRUE   FALSE
    /       \
   BB2       BB3
  work()     exit
    |
    |
  BACK_EDGE
    |
    v
   BB1

The condition is evaluated before each body execution.

The true branch enters the body.

The false branch exits the loop.

The back edge returns execution to the condition.

7.2 Do-while loop

Example:

do {
    work();
} while (condition);

The body executes before the condition is evaluated.

Conceptually:

       BB1
      work()
        |
        v
       BB2
    condition
      /   \
   TRUE   FALSE
    |       |
    |       v
    |      BB3
    |
  BACK_EDGE
    |
    v
   BB1

The CFG must preserve this ordering.

A do-while loop cannot be represented as though its condition were evaluated before the first body execution.

7.3 For loop

Example:

for (int i = 0; i < 10; i++) {
    work(i);
}

The CFG must distinguish:

1. Initialization.
2. Condition evaluation.
3. Body execution.
4. Increment or iteration expression.
5. Return to condition evaluation.
6. Exit.

Conceptually:

        BB1
    initialization
        |
        v
        BB2
      condition
       /   \
    TRUE   FALSE
     /       \
    BB3       BB5
    body      exit
     |
     v
    BB4
   increment
     |
     v
  BACK_EDGE
     |
     v
    BB2

The increment is not simply another statement at the end of the body.

It is a distinct part of the loop's execution structure.

7.4 Nested loops

Each loop must maintain its own control-flow structure and targets.

An inner loop's exit must not accidentally become the outer loop's exit.

The same applies to loop back edges and transfers caused by "break" and "continue".

---

8. Non-local control transfers

A major responsibility of the CFG is representing statements that transfer control beyond their immediate lexical successor.

These statements cannot be handled by simply connecting source statements in order.

8.1 Break

Example:

while (condition) {
    if (stop) {
        break;
    }

    work();
}

The "break" transfers execution to the exit of the nearest enclosing breakable construct.

For this example, it exits the while loop.

The CFG must connect the block containing "break" to the loop's exit target.

It must not connect it to the next statement inside the loop.

Nested loops

Example:

while (outer) {
    while (inner) {
        if (stop) {
            break;
        }
    }

    continue_work();
}

The "break" exits the inner loop, not the outer loop.

The CFG builder must identify the correct enclosing target.

8.2 Continue

Example:

while (condition) {
    if (skip) {
        continue;
    }

    work();
}

The "continue" transfers execution to the continuation point of the nearest enclosing loop.

The target depends on the loop type.

Loop| Continue target
"while"| Condition evaluation
"do-while"| Condition evaluation after the body
"for"| Iteration expression, then condition

This distinction is important.

A "continue" inside a for loop must not skip the increment expression.

The CFG must preserve the actual language semantics.

8.3 Return

Example:

int calculate(int x) {
    if (x < 0) {
        return -1;
    }

    return x * 2;
}

A return statement terminates the current function's execution path.

It does not transfer control to the next lexical statement.

The CFG must represent the return as a terminating transfer.

A function may contain multiple return statements.

Each return path must be represented independently.

The CFG should support identifying whether paths can reach a function exit and whether any paths terminate without returning a value.

8.4 Break, continue and return are not ordinary branches

These constructs require explicit target or termination semantics.

The CFG builder must not infer their destinations from simple source ordering.

Their targets must be resolved from the enclosing control-flow structure.

---

9. Switch statements

Example:

switch (value) {
    case 1:
        work_a();
        break;

    case 2:
        work_b();

    case 3:
        work_c();
        break;

    default:
        work_default();
}

A switch introduces multiple possible control-flow successors.

The CFG must preserve:

- The switch condition.
- Individual case targets.
- The default target, when present.
- Fallthrough between cases.
- Break transfers to the switch exit.

A case does not necessarily terminate its own execution path.

In C, execution may fall through into the next case when no terminating transfer occurs.

The CFG must represent that behavior accurately.

A switch without a default case must also preserve the possibility that no case matches and execution proceeds beyond the switch.

---

10. Function calls and returns

10.1 Function calls

A function call normally does not require merging the caller's and callee's CFGs.

Example:

int y = calculate(x);

The caller's CFG contains the call as part of its sequential execution.

The Call Graph identifies the callee.

The callee has its own CFG.

Interprocedural control-flow analysis may eventually connect caller and callee execution through call and return relationships, but this is not required for the foundational intraprocedural CFG.

10.2 Return statements

A return statement terminates the current function's execution path.

A conceptual function exit may be used to represent convergence of return paths.

However, the exact exit-block representation remains an architectural detail to settle during CFG implementation design.

The important requirement is that every return path is represented as terminating execution within its function.

---

11. Core IR requirements

The CFG depends on Core IR preserving sufficient structural and semantic information.

It should not need to reconstruct execution semantics by reparsing source text.

11.1 Structural ordering

Core IR must preserve the ordering of statements and relevant child expressions.

For example:

while (condition) {
    work();
}

The IR must make it possible to identify that the condition is evaluated before the body.

For:

do {
    work();
} while (condition);

The IR must preserve that the body executes before the condition.

The same principle applies to for-loop initialization, condition and iteration expressions.

11.2 Child roles

A generic ordered child list may not be sufficient to interpret every control-flow construct.

The IR should expose semantic child roles where required.

Examples:

Construct| Relevant roles
If| Condition, then branch, else branch
While| Condition, body
Do-while| Body, condition
For| Initialization, condition, iteration, body
Switch| Condition, body
Case| Case value, body
Return| Return expression
Break| Transfer statement
Continue| Transfer statement

These roles should supplement structural ordering rather than replace it.

The exact representation of child roles belongs to the Core IR design.

11.3 Control-transfer targets

The CFG needs enough information to resolve:

- Which loop a "break" exits.
- Which loop a "continue" targets.
- Where a return terminates execution.
- Which switch or loop owns a particular control transfer.

These targets may be derived during CFG construction from a stack of enclosing control-flow contexts.

The Core IR does not necessarily need to store precomputed CFG block IDs.

The architectural requirement is that the IR preserves enough information to resolve the correct target.

11.4 Frontend consistency

Both Tree-sitter and Clang frontends should provide compatible Core IR information.

The CFG must not depend on Tree-sitter-specific node names or Clang-specific AST structures.

Frontend-specific differences should be normalized before CFG construction.

If required information is missing, the CFG builder should report incomplete or unsupported construction rather than silently generating incorrect edges.

---

12. CFG construction model

The CFG is derived from the function's IR.

The builder interprets structural and semantic information and constructs basic blocks and control-flow edges.

Conceptually:

Function IR
    |
    v
Inspect statements and expressions
    |
    v
Identify control-flow constructs
    |
    v
Determine basic block boundaries
    |
    v
Resolve branch and transfer targets
    |
    v
Create basic blocks
    |
    v
Create CFG edges
    |
    v
Validate graph structure

12.1 Basic block decomposition

The builder identifies where sequential execution begins and ends.

It must split blocks around branching and terminating statements.

It must ensure that each block has a valid entry and exit structure.

12.2 Target resolution

The builder must maintain sufficient context to resolve nested control-flow targets.

For example, when entering a loop, the builder knows:

- Its condition block.
- Its body entry.
- Its continuation target.
- Its exit target.

When encountering "break", it uses the nearest enclosing breakable construct.

When encountering "continue", it uses the nearest enclosing loop.

A switch is breakable but is not a valid continue target.

This distinction must be preserved.

12.3 Graph validation

After construction, the CFG should be checked for structural consistency.

Examples:

- Every edge references valid blocks.
- Every block belongs to the correct CFG.
- Basic block instruction ordering is valid.
- Branch successors are represented correctly.
- Terminating statements do not have ordinary sequential successors.
- Loop back edges point to valid loop continuation points.
- Break and continue transfers target the correct enclosing constructs.
- Return paths terminate within the correct function.

Validation should distinguish genuine graph errors from incomplete source information.

---

13. Relationship with DFG

The CFG and DFG are separate representations derived from the same Core IR.

Neither graph owns the other.

13.1 Different responsibilities

The CFG answers:

- What can execute next?
- Which branches are possible?
- Where can a loop repeat?
- Where does a transfer go?
- Which blocks can reach other blocks?

The DFG answers:

- Which definition supplies this value?
- Which operation consumes this value?
- Where is a new definition established?
- Which memory write may affect this read?

13.2 Phi-node integration

The DFG may require CFG predecessor information when merging alternative definitions.

Example:

int x;

if (condition) {
    x = 10;
} else {
    x = 20;
}

int y = x;

The CFG provides the two predecessor paths.

The DFG represents the alternative definitions and their merge through a phi node.

The phi node must be able to associate each input with the corresponding predecessor relationship.

This is one of the primary integration points between the two graphs.

13.3 PDG integration

The CFG also provides information needed to establish control dependencies.

The eventual PDG combines:

- Data dependencies from the DFG.
- Control dependencies derived from CFG structure.

Control dependencies should not be added to the foundational DFG edge model merely to avoid building the PDG later.

---

14. V1 scope

V1 should establish a functional intraprocedural CFG.

It does not need to implement every advanced control-flow analysis.

14.1 V1 architectural requirements

- One CFG per function.
- Independent CFG, basic block and edge identities.
- Basic block decomposition.
- Ordered IR entity references within blocks.
- Sequential control-flow edges.
- Conditional true and false edges.
- If/else convergence.
- While loops.
- Do-while loops.
- For loops.
- Loop back edges.
- Switch cases and default paths.
- Switch fallthrough.
- Break target resolution.
- Continue target resolution.
- Return termination.
- Correct handling of nested control-flow constructs.
- Basic graph validation.
- Core IR references through IDs.
- A defined integration contract with DFG.

14.2 Deferred refinements

The following are not prerequisites for the foundational CFG:

- Interprocedural CFG construction.
- Whole-program execution graphs.
- Exception-aware control-flow analysis beyond basic representation requirements.
- Advanced indirect branch resolution.
- Path-sensitive execution analysis.
- Symbolic execution.
- Constant propagation.
- Loop optimization.
- Machine-level control-flow reconstruction.
- Detailed concurrency and asynchronous execution modeling.

The architecture should permit these capabilities later without requiring them in V1.

---

15. Design decisions register

The following records the current architectural direction.

Decision| Current status
CFG is separate from Core IR| Confirmed
One intraprocedural CFG per function| Confirmed
Basic blocks are the primary CFG vertices| Confirmed
Basic blocks reference IR entities by ID| Confirmed
CFG edges have independent identities| Confirmed
CFG describes execution, not data dependencies| Confirmed
Source execution ordering must be preserved| Confirmed
While and do-while ordering must differ| Confirmed
For-loop initialization, condition and iteration are distinct| Confirmed
Break, continue and return require correct transfer semantics| Confirmed
Nested control-flow targets must be resolved correctly| Confirmed
Core IR must expose sufficient child structure and semantic roles| Confirmed as a requirement
Both frontends must provide compatible IR information| Confirmed
CFG and DFG remain separate| Confirmed
CFG predecessor information supports DFG phi nodes| Confirmed
Exact BasicBlock structure| Provisional
Exact CFG edge taxonomy| Provisional
Explicit entry and exit block representation| Provisional
Exact construction algorithm| Deferred to implementation design
Exceptional control-flow details| Deferred
Interprocedural CFG| Deferred
Advanced path analysis| Deferred

---

16. Implementation philosophy

Implementation should follow the architectural requirements rather than force the architecture to match an early implementation.

The intended sequence is:

1. Confirm Core IR has the structural information required by CFG construction.
2. Establish CFG ownership and identity management.
3. Implement basic block management.
4. Implement CFG edge management.
5. Implement sequential block construction.
6. Implement conditional branching.
7. Implement loops.
8. Implement break and continue target resolution.
9. Implement return termination.
10. Implement switch and fallthrough.
11. Validate the graph against increasingly complex control-flow examples.
12. Establish the CFG–DFG integration contract.

Each stage should have independent tests.

The CFG should be tested against small, controlled C examples before being tested against the complete repository.

The graph should be inspectable and its edges understandable during development.

---

17. Final architectural principle

The CFG is an independent execution-flow representation derived from Core IR.

Its purpose is to represent the possible paths through a function using basic blocks and directed control-flow edges.

It must preserve actual language execution semantics, including branching, loops, nested control structures, and non-local transfers such as break, continue and return.

The CFG must not confuse source ordering with execution flow, nor should it absorb data dependencies that belong to the DFG.

V1 should establish a coherent and functional intraprocedural graph that can later support more advanced control-flow analysis and integration with other program representations.
