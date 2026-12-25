---

name: audit
description: Audit IMUS implementation against architecture, status and design documentation.

---
IMUS Implementation Audit

Perform a focused implementation audit of IMUS.

1. Establish scope

First read:

- GEMINI.md
- .gemini/context/project.md
- .gemini/context/architecture.md
- .gemini/context/status.md
- .gemini/context/decisions.md

If the user specifies a subsystem, restrict the investigation to that subsystem and its necessary dependencies.

If no subsystem is specified, ask which area should be audited.

Do not automatically perform a repository-wide investigation.

2. Inspect implementation

For each relevant claim:

1. Locate the corresponding source files.
2. Inspect actual implementation.
3. Trace relevant callers and dependencies where necessary.
4. Inspect data structures and interfaces.
5. Run appropriate tests when practical.
6. Compare observed behavior with documented behavior.

Do not rely exclusively on comments, documentation or previous AI summaries.

3. Classify findings

Use these classifications:

- VERIFIED: Confirmed through source inspection and/or testing.
- PARTIAL: Some functionality exists, but implementation is incomplete.
- NOT IMPLEMENTED: Confirmed absent after an appropriate investigation.
- UNKNOWN: Insufficient evidence to establish implementation status.
- CONFLICT: Documentation contradicts the actual implementation.

Distinguish source-level existence from demonstrated runtime behavior.

4. Audit boundaries

- Do not make code changes unless explicitly requested.
- Do not rewrite documentation automatically.
- Do not redesign architecture during an audit.
- Do not expand the investigation into unrelated subsystems.
- Do not assume that benchmark performance proves semantic correctness.
- Preserve established architectural decisions unless evidence contradicts them.

5. Produce an audit report

Include:

Scope

What was investigated and why.

Verified implementation

What actually exists and how it works.

Discrepancies

Where implementation and documentation differ.

Missing functionality

What is demonstrably incomplete or absent.

Unknowns

What could not be established.

Evidence

Relevant source files, functions, interfaces and test results.

Recommendations

Specific corrections or next steps, ordered by importance.

6. Context maintenance

Do not update project context files automatically.

Present proposed documentation corrections separately and wait for the user's approval.

The purpose of this skill is to establish what is true, not to make the documentation look complete.
