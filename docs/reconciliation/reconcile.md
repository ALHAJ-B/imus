The reconciliation subsystem is something we lan to develop and develop to handle sysmbol reconciliation, the IR core shouldnt know how reconiliation works, the reconciliation subsystems owns its own implementation and internal data structures.

### 1\. Symbol reconciliation as an independent subsystem


```text
src/
├── ir/
│   ├── ir.c
│   ├── ir_entity.c
│   └── ...
│
├── reconciliation/
│   ├── symbol_reconcile.c
│   ├── symbol_registry.c
│   ├── symbol_match.c
│   ├── symbol_identity.c
│   └── ...
```

And corresponding headers:

```text
include/
├── ir/
└── reconciliation/
    ├── symbol_reconcile.h
    ├── symbol_registry.h
    ├── symbol_match.h
    └── symbol_identity.h
```

These are proposed boundaries, not necessarily files we need to create immediately.

### 2\. Define the boundary between IR and reconciliation

This is probably the most important design decision.

| ---------------- | -------------------------------------------------------------- |
| IR               | Stores entities, types, relationships and source information.  |
| Reconciliation   | Discovers and establishes logical symbol identities.           |
| Core integration | Makes reconciliation results available to downstream analysis. |


Reconciliation is an independent system that examines what's in the warehouse(IR), determines which entities belong together, and produces its own results.

It shouldn't need to rearrange the warehouse to do its job.

IR

Entities / TypeTable / Source information

### Reconciliation subsystem

Candidate discovery

Matching and validation

Symbol registry

Reconciliation results

Core analysis

Call graph / CFG / DFG / PDG



### 3\. Give the subsystem a stable interface

This is a concept, we will need to work on implementation.

```c
SymbolReconciler *symbol_reconciler_create(void);

int symbol_reconciler_run(
    SymbolReconciler *reconciler,
    const IR *ir
);

int symbol_reconciler_lookup(
    const SymbolReconciler *reconciler,
    EntityID entity_id,
    SymbolID *out_symbol_id
);

void symbol_reconciler_destroy(
    SymbolReconciler *reconciler
);
```

This is an initial API sketch, not a finalized header.

Notice what the core needs to know:

* A reconciler exists.

* It can run against an IR.

* It can retrieve a symbol identity for an entity.

It doesn't need to know whether matching uses names, linkage, types, USRs, or something else.

That implementation detail belongs to reconciliation.

One important consideration: I'd make the reconciliation result read-only to consumers. The subsystem owns its registry, and downstream components query it through the public interface.

### 4\. Design the pipeline in stages

For the first version, I'd use a relatively simple pipeline.

### Reconciliation pipeline — V1

* Input collection

    Read relevant entities from the IR.

* Candidate grouping

    Group entities by name to find possible matches.

* Candidate validation

    Check entity kind, linkage and translation-unit boundaries.

* Identity assignment

    Assign SymbolIDs to confirmed logical symbols.

* Result generation

    Record entity-to-symbol associations and unresolved cases.

Later, we can introduce more sophisticated matching strategies without changing the pipeline's public interface.

For example:

| Pipeline stage     | V1                 | Future                              |
| ------------------ | ------------------ | ----------------------------------- |
| Candidate grouping | Name               | Indexed semantic keys               |
| Validation         | Kind + linkage     | Type compatibility + language rules |
| Identity           | Internal SymbolID  | Compiler identity / USR             |
| Results            | Match / unresolved | Confidence, provenance, diagnostics |

One thing I'd preserve from the beginning: matching strategies should not silently force uncertain candidates into the same symbol.

### 5\. Protect the core from implementation changes

This is where your idea really pays off.

Imagine six months from now you replace name-based matching with a much more sophisticated algorithm.

If the public API remains stable:

```c
symbol_reconciler_run(reconciler, ir);
```

The core doesn't care.

It still asks:

```c
symbol_reconciler_lookup(
    reconciler,
    entity_id,
    &symbol_id
);
```

The implementation changes, but the integration contract doesn't.

There is one caveat: if we eventually need information the IR doesn't expose, we might need to extend the IR's read interface or add an adapter. Architectural isolation reduces coupling; it cannot eliminate genuine data dependencies.

