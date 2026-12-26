IMUS — Architectural Decisions

This document records important architectural decisions, their rationale and their current status.

It is not an implementation specification. Actual implementation status belongs in "status.md".

1. Core Architecture

ADR-001: Shared Intermediate Representation

Status: Established

IMUS uses a shared Intermediate Representation (IR) as the foundation for its analysis subsystems.

Rationale:

- Frontends should not dictate the architecture of downstream analysis.
- Multiple analytical representations should consume a common foundation.
- The system should support additional frontends without redesigning every subsystem.

ADR-002: Separation of Analysis Subsystems

Status: Established

CFG, DFG, PDG, call graph and symbol reconciliation have distinct responsibilities.

They should not be unnecessarily merged into one universal graph representation.

Rationale:
Each representation describes different program properties and has different construction requirements.

ADR-003: Visualization Is Not the Source of Truth

Status: Established

The UI consumes serialized analysis results.

It must not independently recreate program semantics or become responsible for analytical correctness.

Rationale:
Analysis and presentation must remain independently maintainable.

2. IR Design

ADR-004: Identifier-Based Entity Relationships

Status: Established

IR entities use identifiers for structural and relational references rather than relying on direct entity pointers throughout the representation.

Rationale:

- Stable references within the IR.
- Centralized entity ownership.
- Easier serialization and lookup management.

ADR-005: Optional Entity Extensions

Status: Established

Optional entity-associated information is managed through an extension mechanism rather than continuously expanding the core entity structure.

Rationale:
Keep the core representation manageable while permitting specialized subsystems to attach additional information.

The exact extension registration and lifecycle implementation should be verified against the current source.

ADR-006: TypeTable Integration

Status: Implemented according to benchmark evidence

The TypeTable is integrated into the current analysis pipeline and populated during benchmarked analysis.

Its exact frontend coverage and internal representation should be verified against source code.

3. Symbol and Translation Unit Architecture

ADR-007: Reconciliation Is a Separate Subsystem

Status: Established

Symbol reconciliation is independent of basic IR entity creation.

Rationale:
Declaration and definition matching requires cross-file and linkage-aware reasoning that should not be embedded indiscriminately into frontend extraction.

ADR-008: Name-Only Symbol Matching Is Insufficient

Status: Established

Symbol resolution must account for scope and linkage.

Identical names do not necessarily represent identical symbols.

Rationale:
C permits different entities to share names across scopes and translation units.

ADR-009: Explicit Translation Unit Relationships

Status: Established design principle; current implementation requires verification

Translation-unit membership should be represented explicitly rather than inferred solely from filenames or entity names.

4. Analysis Architecture

ADR-010: Separate CFG, DFG and PDG Representations

Status: Established

These representations retain their own semantics and responsibilities.

The PDG consumes relevant control-flow and data-flow information rather than replacing those representations.

ADR-011: Preserve Source Provenance

Status: Established design principle

Analysis results should retain sufficient source-location information to connect graph elements back to their originating code.

Rationale:
Graph exploration is significantly more useful when users can inspect the corresponding source.

5. Export and Visualization

ADR-012: Two-Tier JSON Export

Status: Implemented according to benchmark evidence

The current export architecture separates:

- Project-wide index and repository information.
- Per-function analysis data loaded when needed.

Rationale:
Avoid loading every function graph into memory before the user requests it.

ADR-013: Independent Graph Selection

Status: Established product requirement

Users should be able to select the analytical graph they want to inspect.

The UI should not force users into one graph representation.

ADR-014: Hierarchical Repository Exploration

Status: Established product requirement

The intended navigation hierarchy is:

1. Repository.
2. Modules and files.
3. Symbol relationships.
4. Function-level analysis.

Rationale:
Users should be able to understand the larger system before diving into individual functions.

6. Development and Scope Decisions

ADR-015: V1 Prioritizes Functionality

Status: Established

V1 prioritizes a working analysis pipeline, CLI, serialization and usable visualization over advanced visual polish.

ADR-016: Core Optimization and Product Integration Are Parallel Workstreams

Status: Current development decision

Core engineering and performance optimization are handled independently from UI and CLI integration where practical.

The goal is to minimize overlapping changes and integration conflicts.

7. Proposed Changes — Not Yet Accepted as Implemented

The following proposals belong to Topic #1: Translation Units and Preprocessing.

They must remain proposals until implemented and verified.

- Parse ".c" translation units rather than treating every header as an independent TU.
- Introduce project-scoped header extraction with configuration-aware semantics.
- Parallelize independent translation-unit parsing with deterministic IR merging.
- Introduce read-once source buffers and precomputed line offsets.
- Gate legacy per-function exports behind an explicit option.
- Introduce explicit resolution states for internal, external and unchecked references.
- Develop indexed symbol and type lookup structures.
- Improve Tree-sitter preprocessing awareness and conditional-branch representation.

Do not implement these proposals simply because they appear in this document.

8. Decision Management Rules

When making an architectural change:

1. Identify the existing decision affected.
2. Explain why the change is necessary.
3. Record supporting evidence.
4. Update the decision status.
5. Record implementation status separately.
6. Preserve the historical rationale when superseding a decision.

Never silently change an established architectural decision.
