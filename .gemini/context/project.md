IMUS — Project Overview

1. Project Identity

IMUS is a codebase analysis and understanding system designed to expose the structure, relationships, execution flow, dependencies and constraints hidden within unfamiliar software projects.

Its purpose is not merely to detect bugs or perform syntax analysis. It aims to build a structured representation of a codebase that can support deeper analysis and help developers understand how a system works.

The system uses an intermediate representation (IR) as a foundation for multiple analysis subsystems.

2. Core Objectives

IMUS aims to:

- Ingest and analyze existing software repositories.
- Understand relationships between files, modules, symbols and functions.
- Represent program structure independently of the source frontend.
- Analyze function calls and dependencies.
- Represent control flow and data flow.
- Expose program and repository relationships through graph representations.
- Provide an interface for exploring the resulting analysis.
- Support future analysis capabilities without requiring a redesign of the core representation.

3. Architectural Philosophy

Generic core, specialized subsystems

The IR provides a shared representation of program entities and relationships.

Specialized analysis systems operate on this representation rather than duplicating source parsing responsibilities.

Examples include:

- Symbol reconciliation.
- Call graph construction.
- Control Flow Graph (CFG).
- Data Flow Graph (DFG).
- Program Dependence Graph (PDG).

These are separate analytical representations with different responsibilities.

Separation of concerns

The following responsibilities should remain distinct:

1. Source ingestion and frontend processing.
2. Intermediate representation.
3. Symbol and translation-unit reconciliation.
4. Program analysis.
5. Graph construction and serialization.
6. Visualization and user interaction.

The visualization layer must not become the source of truth for program semantics.

4. V1 Product Scope

V1 prioritizes functional analysis and usability over advanced optimization and visual polish.

The intended experience is:

1. Select a local repository.
2. Ingest the relevant source files.
3. Analyze the repository.
4. Generate available graph representations.
5. Inspect repository-level relationships.
6. Navigate into modules, symbols and individual functions.
7. Switch between available graph types.

The interface should expose the analytical results rather than require users to understand the internal implementation.

V1 priorities

- Functional CLI.
- Reliable repository ingestion.
- Working analysis pipeline.
- Integration between CLI output and visualization.
- Repository-level overview.
- Navigation between graph types.
- Basic build and usage documentation.
- Correctness and stability.

Deferred concerns

The following should not unnecessarily delay V1:

- Advanced large-graph rendering optimization.
- Extensive UI accessibility work.
- Advanced graph interaction and visual customization.
- Future language frontend expansion.
- Advanced analysis capabilities not required for the initial release.

5. Intended Users

IMUS is intended for developers investigating unfamiliar codebases, understanding existing systems, exploring dependencies and examining how program components interact.

It should help answer questions such as:

- What does this project do?
- How are its files and modules connected?
- Which functions depend on other functions?
- How does data move through a function?
- What are the possible execution paths?
- Which components are important to a particular operation?
- Where are dependencies and structural constraints?

6. Current Development Focus

The current V1 effort has two parallel tracks:

Core engineering

- IR and analysis correctness.
- Performance improvements.
- Graph generation and analytical accuracy.

Product integration

- CLI completion.
- CLI-to-UI integration.
- Repository-level visualization.
- Graph selection and navigation.
- UI cleanup and stabilization.

These tracks should remain coordinated without unnecessarily overlapping implementation responsibilities.

7. Important Documentation Rule

This document describes project objectives and architectural intent.

It does not certify that every described feature has been implemented.

For actual implementation status, consult "status.md".

For implementation details, consult "architecture.md".

For current development activity, consult "session.md".
