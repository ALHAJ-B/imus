Data Flow Graph (DFG) — Architecture and Design

Project: AI Code Reviewer
Subsystem: Data Flow Analysis
Version: V1 Architecture
Status: V1 implemented in src/dfg/dfg.c (include/dfg/dfg.h)

---

1. Purpose

The Data Flow Graph (DFG) represents how data moves through a program.

Its primary responsibility is to identify:

- Where values originate.
- Which operations consume those values.
- Where new definitions are established.
- How definitions propagate through expressions and assignments.
- How memory reads and writes depend on previous memory operations.
- How data crosses function-call boundaries.
- Which relationships are known, possible, or unresolved.

The DFG is intended to support higher-level program understanding, including:

- Data dependency analysis.
- Definition-use relationships.
- Function-level data-flow analysis.
- Memory dependency analysis.
- Program slicing.
- Data-oriented explanations of unfamiliar code.
- Eventually, Program Dependence Graph (PDG) construction.

The DFG is not intended to represent execution order or control flow. Those responsibilities belong to the Control Flow Graph (CFG).

1.1 Core distinction

The three graph representations have different responsibilities:

Representation| Primary question
Call Graph| Which functions call which other functions?
CFG| Which execution paths are possible?
DFG| Where does data come from, and where does it go?
PDG| What data and control dependencies affect an operation?

These representations should cooperate without being collapsed into one graph.

---

2. Architectural principles

The DFG architecture follows these principles.

2.1 Core IR remains authoritative

The DFG is a separate representation derived from Core IR.

Core IR remains responsible for source-level entities, structural relationships, source locations, types, and frontend provenance.

The DFG must not duplicate or independently own Core IR entities.

DFG nodes reference relevant IR entities through their IDs.

For example:

- A declaration references its corresponding IR entity.
- An operation references its originating expression.
- A function-call boundary references the call expression.
- A memory operation references the source expression responsible for the access.

An IR entity and a DFG node are not necessarily one-to-one.

One source expression may generate several DFG nodes. A composite operation may also reference multiple IR entities.

2.2 Separate graph-specific information

The DFG owns its own:

- Node identities.
- Edge identities.
- Dependency relationships.
- Definition information.
- Memory-location information.
- Analysis metadata.
- Graph-specific state.

It should not modify Core IR to accommodate DFG-specific concepts.

2.3 Preserve uncertainty

The DFG must not manufacture certainty when analysis cannot establish a relationship.

It should distinguish:

- Confirmed dependencies.
- Possible dependencies.
- Unknown or unresolved relationships.
- Information that has not yet been analysed.

An incomplete analysis is preferable to an incorrect assertion.

2.4 Keep abstraction levels separate

The DFG initially operates at the source/IR analysis level.

Machine-level register allocation and physical memory layout are outside its V1 responsibilities.

Abstract memory locations are analysis constructs, not actual hardware addresses.

---

3. Graph ownership and organization

3.1 Function-level ownership

Each function owns its own intraprocedural DFG.

A function is the container for its internal data-flow representation, not necessarily a DFG node.

Conceptually:

Repository
 ├── File A
 │    ├── Function A
 │    │    └── DFG A
 │    └── Function B
 │         └── DFG B
 │
 └── File B
      └── Function C
           └── DFG C

Each DFG describes the data-flow events occurring inside its owning function.

3.2 Graph ownership rules

A DFG should:

- Identify its owning function through an IR "EntityID".
- Own its DFG nodes and edges.
- Maintain references to relevant IR entities.
- Maintain its own memory-location analysis information.
- Avoid owning or duplicating the function's IR entities.

A function's DFG may reference entities outside the function, including global variables and functions called by the function.

Referencing an external entity does not transfer ownership of that entity.

3.3 Function calls do not merge graphs

A call site belongs to the caller's DFG.

The callee retains its own DFG.

The two graphs remain separate, even when the call connects their data-flow boundaries.

Interprocedural propagation is a later analysis capability.

---

4. DFG node model

4.1 General concept

A DFG node represents a meaningful program event or operation that participates in data flow.

V1 does not introduce a separate node for every individual value.

Instead, an operation node can represent both:

- The computation being performed.
- The resulting definition or intermediate result.

This is a deliberate simplification.

For example:

int x = 10;
int y = x + 5;

The initialization of "x" establishes a definition.

The addition consumes that definition and produces a result associated with "y".

The DFG does not need an additional standalone value node between the addition and the definition of "y".

4.2 Node identity

Every DFG node has its own identity.

This identity is distinct from:

- The identity of the source variable.
- The identity of its IR entity.
- The identity of a definition.
- The identity of a memory location.

These identities must not be conflated.

A single variable may have multiple definitions, and a single IR entity may contribute to multiple DFG nodes.

4.3 Conceptual node categories

The following categories establish the intended semantics. They are architectural classifications, not a finalized enum or C structure.

A. Initialization

Represents the introduction of a variable together with its initial value.

Example:

int x = 10;

This introduces "x" and establishes its first definition.

Initialization is distinguished from assignment because the source-level event introduces a variable rather than updating an already declared variable.

An uninitialized declaration:

int x;

does not automatically establish an ordinary initialized value definition.

The declaration remains represented in Core IR.

B. Assignment

Represents an assignment that establishes a new definition for an existing variable.

Example:

int x = 10;
x = 20;

The second statement creates a new definition of "x".

Assignments must remain visible even when they contain no arithmetic or other computation.

A pure value transfer is still a meaningful data-flow event.

Reassignment is treated as a form of assignment rather than a fundamentally separate operation category.

C. Operation

Represents a computation that consumes one or more inputs and produces a result.

Examples:

int y = x + 5;
int z = y * 2;

Operations include arithmetic and other value-producing computations.

The operation node represents its result, rather than requiring a separate value node.

D. Phi node

A phi node represents the merging of alternative definitions originating from different control-flow paths.

Example:

int x;

if (condition) {
    x = 10;
} else {
    x = 20;
}

int y = x;

Conceptually:

x_definition_1 = 10
x_definition_2 = 20

x_merged = PHI(x_definition_1, x_definition_2)

y = x_merged

A phi node:

- Has its own DFG identity.
- Represents a merge, not an arithmetic operation.
- Receives alternative incoming definitions.
- Requires CFG predecessor information to associate inputs with their corresponding paths.

Phi nodes are independent graph nodes, not metadata attached to another operation.

Their full construction and placement rules depend on CFG integration and are not finalized here.

E. Memory read

Represents reading data from an abstract memory location.

Example:

int y = *p;

The read is an explicit DFG node.

It consumes the memory state associated with the location or locations that "p" may reference.

F. Memory write

Represents writing data to an abstract memory location.

Example:

*p = 20;

The write is an explicit DFG node.

It establishes a new memory definition for the affected location or locations.

Memory writes must not be hidden exclusively inside edge metadata.

G. Function-call boundary

A function call is a specialized DFG node representing data interactions across a function boundary.

Example:

int y = calculate(x);

The call boundary represents:

- Argument inputs.
- An optional ordinary return output.
- Potential memory side effects.

The call site remains one identifiable node with multiple typed boundary interactions.

It is not expanded into the callee's internal operations within the caller's DFG.

H. Function used as a value

A function used as a value is not automatically a function call.

Example:

int (*cb)(int) = &handler;

Here, "handler" is being referenced as a value.

The assignment is represented through the ordinary data-flow model.

The function reference is not a call boundary because no execution is occurring.

A later invocation:

int result = cb(10);

is a function-call boundary, even if the eventual target cannot be resolved statically.

---

5. Expression decomposition

5.1 Individual operations

Expressions should be decomposed into meaningful operations rather than flattened into a single node.

Example:

int y = (x + 5) * 2;

Conceptually:

N1: x + 5
    |
    v
N2: intermediate_result * 2
    |
    v
Definition of y

The addition produces an intermediate result.

The multiplication consumes that result and produces the result associated with "y".

This preserves the structure of the computation and allows individual operations to be analysed.

5.2 No unnecessary value nodes

V1 should not introduce separate value nodes solely to represent every intermediate result.

An operation node can represent its produced result.

A future design may introduce explicit value nodes if more advanced analysis requires them.

5.3 Operand identity and position

Edges must preserve operand position.

Example:

int y = x * x;

Both inputs originate from the same definition of "x".

However, they occupy different operand positions.

The DFG must preserve that distinction rather than collapsing the two relationships into one indistinguishable dependency.

---

6. Definitions and variable identity

Variable identity and definition identity are separate concepts.

Consider:

int x = 10;
int y = x + 5;
x = 30;
int z = x;

The variable "x" has one source-level identity but multiple definitions.

Conceptually:

x_definition_1 = 10

y_definition_1 = x_definition_1 + 5

x_definition_2 = 30

z_definition_1 = x_definition_2

The DFG must preserve the distinction between:

- A variable.
- A particular definition of that variable.
- A DFG node representing the event that established that definition.

A definition should be traceable to its originating DFG node and relevant IR entity.

V1 does not require full SSA conversion as a prerequisite.

However, the architecture should permit SSA-like definition tracking and future SSA integration.

---

7. Function-call boundaries

7.1 General model

A call boundary represents data entering and leaving a function invocation.

Example:

int calculate(int a, int b) {
    int result = a + b;
    return result;
}

int main(void) {
    int x = 10;
    int y = 20;
    int z = calculate(x, y);
}

There are two separate DFGs:

- "main" owns the caller DFG.
- "calculate" owns the callee DFG.

The call site belongs to "main".

7.2 Boundary interactions

A call boundary supports three conceptual interaction categories.

Inputs

Argument values flow into the call.

For example:

calculate(x, y);

The definitions of "x" and "y" provide the call's argument inputs.

Outputs

A non-void function may produce an ordinary return value.

Example:

int z = calculate(x, y);

The returned value establishes a definition associated with "z".

A void function has no ordinary return-value output, but its call can still have other effects.

Memory effects

A called function may modify memory accessible to the caller.

Example:

void update(int *p) {
    *p = 50;
}

int main(void) {
    int x = 10;
    update(&x);
}

The call boundary must be capable of representing the possibility that the call modifies memory.

The conceptual architecture includes memory effects even though detailed side-effect analysis is deferred.

7.3 Direct and indirect calls

A direct call has a statically identifiable target.

An indirect call may use a function pointer:

callback();

The call boundary still exists even when the target cannot be determined.

The DFG should preserve the call event and uncertainty about its target.

7.4 Relationship with the Call Graph

The Call Graph and DFG have separate responsibilities.

- The Call Graph represents caller-to-callee relationships.
- The DFG represents argument, return-value and memory data interactions.

The DFG must not replace the Call Graph.

Interprocedural propagation is deferred beyond the initial intraprocedural foundation.

---

8. Memory model

8.1 Why memory needs separate identities

Variables and memory locations are not equivalent.

A source-level variable may correspond to an abstract memory location, but not every variable needs to be modelled that way.

Different pointer variables may refer to the same location.

A memory location may also be accessed through multiple different source expressions.

Therefore, memory locations need identities independent of source-level variable identities.

8.2 Two tracking paths

The DFG subsystem distinguishes ordinary variable tracking from abstract memory tracking.

A. Direct variable tracking

Ordinary non-address-taken locals and eligible parameters can be tracked directly through their IR "EntityID".

Example:

int x = 10;
int y = x + 5;
x = 30;

The DFG tracks definitions of "x" directly.

This avoids creating unnecessary abstract memory objects for ordinary variables.

B. Abstract memory tracking

Variables and objects requiring address-based or indirect access tracking use abstract memory locations.

Example:

int x = 10;
int *p = &x;
*p = 20;

Because the address of "x" is taken, the DFG uses an abstract memory location associated with "x".

The variable's tracking classification is established at function scope.

A variable must not alternate between two competing representations during analysis.

This classification is an analysis decision, not a permanent modification to Core IR.

8.3 MemoryLocationID

Memory locations have their own identities.

Conceptually:

MemoryLocationID
    0 = MEM_LOC_INVALID_ID

A memory location is not the same thing as:

- A source-level variable.
- A pointer variable.
- A source expression.
- A DFG node.
- A particular memory definition.

The location identity describes where data may reside.

Memory definitions describe the changing contents of that location.

8.4 Memory-location categories

The initial location model includes:

Category| Meaning
"MEM_LOC_STACK"| Address-taken local or stack-backed object
"MEM_LOC_GLOBAL"| Global variables and static locals
"MEM_LOC_HEAP"| Abstract heap allocation site
"MEM_LOC_FIELD"| Field within an aggregate object
"MEM_LOC_ELEMENT"| Array element or abstract element
"MEM_LOC_UNKNOWN"| Unknown or insufficiently resolved memory

These are conceptual categories for the memory model.

They do not imply that every category requires a separate graph or separate analysis subsystem.

STACK

An address-taken local can be represented by a memory location associated with its originating IR entity.

GLOBAL

Global variables and static locals have memory identities that may be observed or modified across function calls.

HEAP

Heap locations can initially be associated with allocation-site IR entities, such as "malloc" call expressions.

An allocation site is an abstraction. It does not necessarily identify one unique runtime allocation.

FIELD

A field location is derived from a base memory location and a field identity.

For example:

struct Person {
    int age;
};

struct Person person;

person.age = 25;

Conceptually:

ML1: person
ML2: FIELD(base=ML1, field=age)

ELEMENT

Array elements can be represented using a base location and an element abstraction.

Known indices may allow more precise locations.

Unknown or dynamic indices may require a summarized element location.

UNKNOWN

An unknown memory location represents memory that cannot be resolved precisely.

It is a legitimate analysis result, not an analysis failure.

8.5 Memory location versus memory state

These concepts must remain separate.

Memory location identity describes where data may reside.

Memory state or definition describes the contents established by writes.

Example:

*p = 10;
*p = 20;

The location remains the same.

The second write establishes a newer memory definition.

The DFG must preserve the sequence and dependency relationships between these writes.

---

9. Aliasing and uncertainty

9.1 Aliasing

Aliasing occurs when multiple references may identify the same memory location.

Example:

int x = 10;
int *p = &x;
int *q = p;

*p = 20;
int y = *q;

Although "p" and "q" are distinct variables, both refer to the same abstract location.

A write through one pointer can affect a read through another.

9.2 Alias relationship categories

The analysis should distinguish:

- Must-alias: two references are known to identify the same location.
- May-alias: two references might identify the same location.
- No-alias: two references are known to identify different locations.
- Unknown: the relationship cannot currently be established.

These distinctions should be preserved in the DFG's dependency information.

9.3 Conservative analysis

When a precise target cannot be determined, the DFG must preserve possible dependencies.

Example:

void update(int *p, int *q) {
    *p = 10;
    *q = 20;
    int x = *p;
}

Without sufficient information, the analysis cannot assume that "p" and "q" are distinct.

The read through "p" may be affected by the write through "q".

The graph should represent that possibility rather than inventing a definite relationship.

---

10. Memory reads, writes and dependencies

Memory operations are explicit DFG nodes.

A memory write must not exist only as metadata attached to an ordinary variable node.

Likewise, a memory read must be visible as a data-consuming event.

Example:

*p = 10;
int x = *p;
*p = 20;
int y = *p;

Conceptually:

W1: write 10 to location L
        |
        v
R1: read location L for x

W2: write 20 to location L
        |
        v
R2: read location L for y

The graph must preserve memory dependencies between operations.

A memory write may:

- Establish a new memory definition.
- Affect subsequent reads.
- Affect subsequent writes.
- Potentially affect accesses through aliases.

A memory read consumes the relevant memory state.

Memory-location identity remains separate from memory-definition history.

10.1 Memory history

The DFG should be capable of representing the history of memory operations through its ordinary node and edge model.

It should not require a second independent graph solely to represent memory dependencies.

More advanced memory-state construction and MemorySSA-style refinement are future analysis concerns.

---

11. Edge model

11.1 General edge responsibilities

Edges represent relationships between DFG nodes.

Every edge has its own identity and references its source and target nodes.

An edge should describe the relationship, not duplicate the value being transferred.

11.2 Conceptual edge fields

The initial edge model should support:

Field| Responsibility
"id"| Unique edge identity
"source_id"| Source DFG node
"target_id"| Destination DFG node
"kind"| Dependency relationship
"operand_index"| Input operand position, when applicable
"certainty"| Definite or possible relationship
"metadata"| Optional additional relationship information

The exact C representation is deferred.

11.3 Dependency categories

The initial architecture distinguishes:

DATA_FLOW

Represents a value dependency between operations.

Example:

int x = 10;
int y = x + 5;

The definition of "x" supplies an input to the addition.

MEMORY_DEP

Represents a memory dependency between memory operations.

Example:

*p = 10;
int x = *p;

The write may supply the memory state consumed by the read.

Control dependencies

Control dependencies are not ordinary DFG edges.

They belong to the PDG, which combines data dependencies with control-flow information.

11.4 Operand positions

Operand positions must be preserved.

For:

int y = x * x;

The same definition supplies two separate inputs.

The corresponding edges must preserve the distinction between operand zero and operand one.

11.5 Edge identity and storage

Edges should have centralized ownership and unique identities.

Nodes may maintain incoming and outgoing edge references.

This avoids duplicating edge information and provides a consistent way to navigate the graph.

The exact adjacency-storage strategy remains an implementation decision.

---

12. Relationship with CFG

The CFG and DFG are separate graph representations.

The CFG describes possible execution paths.

The DFG describes data dependencies.

Both derive information from Core IR and reference its entities through IDs.

12.1 CFG responsibilities

The CFG provides:

- Basic blocks.
- Control-flow edges.
- Branch information.
- Loop structure.
- Predecessor and successor relationships.
- Control-flow targets for constructs such as "break", "continue" and "return".

12.2 DFG responsibilities

The DFG provides:

- Definitions and uses.
- Operations.
- Data dependencies.
- Memory reads and writes.
- Phi nodes.
- Function-call data boundaries.

12.3 Integration

The DFG requires CFG information when data definitions from alternative execution paths must be merged.

Example:

int x;

if (condition) {
    x = 10;
} else {
    x = 20;
}

int y = x;

The CFG identifies the alternative paths.

The DFG represents the definitions and their merge.

The phi node connects the data-flow representation to the CFG's predecessor information.

The two graphs must therefore share compatible references to their underlying IR entities and function ownership.

They must not be collapsed into one representation.

---

13. Relationship with Core IR

Core IR remains the common source of structural and semantic information.

The DFG consumes information from IR, including:

- Variable and parameter entities.
- Declaration and initialization information.
- Assignment expressions.
- Arithmetic and other operation expressions.
- Function-call expressions.
- Return statements.
- Pointer and dereference expressions.
- Field and array access expressions.
- Type information.
- Source locations.
- Entity relationships.

The DFG adds information that Core IR does not need to own:

- Definition identities.
- DFG node identities.
- Dependency edges.
- Memory-location identities.
- Memory read/write relationships.
- Alias uncertainty.
- Graph-specific analysis status.

The frontend's job is to extract source information into Core IR.

The DFG's job is to interpret that information as data-flow relationships.

The DFG must not depend on one specific frontend's internal representation.

Both Tree-sitter and Clang frontends should be capable of feeding the same DFG architecture through Core IR.

---

14. Analysis completeness and uncertainty

The DFG must distinguish between different reasons a dependency may be absent or unresolved.

In particular:

- A dependency is known not to exist.
- A dependency has not been discovered.
- A dependency cannot be resolved precisely.
- The relevant analysis has not yet been performed.

These are not interchangeable states.

The graph should not interpret an incomplete analysis as proof that no dependency exists.

Analysis status and certainty should be preserved where they materially affect interpretation.

This is important for downstream consumers, particularly an AI system that may otherwise mistake incomplete information for a definitive program property.

---

15. V1 scope

V1 should establish a functional foundational DFG.

It does not need to implement every advanced data-flow analysis technique.

15.1 V1 architectural requirements

- Function-level DFG ownership.
- Independent DFG node and edge identities.
- IR entity references through IDs.
- Initialization and assignment distinctions.
- Multiple definitions for the same variable.
- Operation nodes with produced definitions.
- Expression decomposition.
- Explicit phi-node representation.
- Specialized function-call boundaries.
- Function references represented separately from function calls.
- Direct variable tracking.
- Abstract memory-location identities.
- Explicit memory read and write nodes.
- Typed dependency edges.
- Operand-position preservation.
- Conservative representation of uncertainty.
- Basic CFG integration contracts.

15.2 Deferred refinements

The following are not prerequisites for establishing the foundational DFG:

- Full SSA construction and optimization.
- Complete MemorySSA implementation.
- Advanced alias analysis.
- Precise pointer arithmetic.
- Path-sensitive memory analysis.
- Advanced heap modeling.
- Detailed field-sensitive and element-sensitive analysis.
- Full interprocedural data-flow propagation.
- Context-sensitive call analysis.
- Concurrency-aware memory analysis.
- Machine-level register and memory analysis.
- Advanced loop-carried dependency analysis.

The architecture should leave room for these capabilities without requiring them in V1.

---

16. Design decisions register

The following records the decisions established during architecture discussions.

Decision| Current status
One DFG per function| Confirmed
DFG separate from Core IR| Confirmed
IR references use IDs| Confirmed
Nodes represent meaningful events and operations| Confirmed
Separate value nodes unnecessary for V1| Confirmed
Initialization distinguished from assignment| Confirmed
Each new assignment definition has a distinct representation| Confirmed
Expressions decomposed into individual operations| Confirmed
Phi nodes are independent nodes| Confirmed
Function calls use composite boundaries| Confirmed
Call boundaries support inputs, return outputs and memory effects| Confirmed
Function used as a value is not a call boundary| Confirmed
Variables and memory locations have separate identities| Confirmed
Address-taken locals use memory tracking for the entire function| Confirmed
Memory locations have independent identities| Confirmed
Memory reads and writes are explicit nodes| Confirmed
Aliasing uncertainty is preserved| Confirmed
Memory dependencies use the DFG edge model| Confirmed
Edges have independent identities| Confirmed
Operand positions are preserved| Confirmed
Control dependencies are reserved for PDG| Confirmed
Exact node taxonomy and C structures| Provisional
Exact edge taxonomy and C structures| Provisional
Exact adjacency-storage strategy| Provisional
Detailed memory-state construction| Deferred
Full alias-analysis algorithms| Deferred
Interprocedural propagation| Deferred
Advanced CFG-dependent data-flow analysis| Deferred

---

17. Implementation philosophy

Implementation should follow the architecture rather than dictate it prematurely.

The intended sequence is:

1. Establish the foundational DFG representation.
2. Implement node and edge management.
3. Connect DFG nodes to Core IR entities.
4. Implement basic definition and use relationships.
5. Implement expression decomposition.
6. Implement function-call boundaries.
7. Establish the foundational memory-location model.
8. Implement basic memory reads and writes.
9. Integrate with CFG information.
10. Test the graph against increasingly complex programs.

Each subsystem should be testable independently before the complete repository is analysed.

The architecture should remain extensible without turning V1 into an attempt to implement every possible analysis technique.

---

18. Final architectural principle

The DFG is an independent analysis representation built on top of Core IR.

It represents how values and memory dependencies propagate through a function, while the CFG represents how execution can proceed.

It should preserve source identity, distinguish variables from definitions, distinguish variables from memory locations, and preserve uncertainty whenever analysis cannot establish an exact relationship.

The goal of V1 is not perfect analysis.

The goal is a coherent, functional foundation that can be extended into more precise and sophisticated analysis without requiring the architecture to be rebuilt.
